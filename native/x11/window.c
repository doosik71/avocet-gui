#include "backend.h"
#include <X11/Xatom.h>
#include <X11/XKBlib.h>
#include <X11/Xlib.h>
#include <X11/Xresource.h>
#include <X11/Xutil.h>
#include <X11/cursorfont.h>
#include <X11/extensions/Xrandr.h>
#include <errno.h>
#include <limits.h>
#include <locale.h>
#include <math.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

struct x_window {
    struct ag_window *owner;
    struct x_window *next;
    Window handle;
    GC gc;
    XImage *image;
    XIC input;
    XIMStyle input_style;
    XFontSet font_set;
    Cursor cursor;
    char *preedit;
    size_t preedit_len;
    int preedit_caret;
    bool composing;
    Window dnd_source;
    bool dnd_has_uri;
    float dnd_x, dnd_y;
    int x, y;
    bool pressed[256];
};

static Display *display;
static XIM input_method;
static int screen;
static Atom protocols, delete_window, net_name, utf8, net_state, net_fullscreen, net_modal, net_workarea, net_active_window, motif_hints;
static bool has_randr;
static int randr_event_base;
static Atom atom_clipboard, atom_targets, atom_text_utf8, atom_png, atom_clipboard_prop, atom_incr;
static Atom atom_xdnd_aware, atom_xdnd_enter, atom_xdnd_position, atom_xdnd_status, atom_xdnd_leave;
static Atom atom_xdnd_drop, atom_xdnd_finished, atom_xdnd_selection, atom_xdnd_type_list;
static Atom atom_xdnd_action_copy, atom_uri_list, atom_dnd_prop;
static Window clipboard_window;
static uint8_t *owned_clipboard;
static size_t owned_clipboard_size;
static bool owned_clipboard_png;
static struct x_window *windows;
static bool detectable_repeat;

static struct x_window *state(struct ag_window *w) { return w->platform; }

static bool connect_x11(void)
{
    display = XOpenDisplay(NULL);
    if (!display) return false;
    screen = DefaultScreen(display);
    protocols = XInternAtom(display, "WM_PROTOCOLS", False);
    delete_window = XInternAtom(display, "WM_DELETE_WINDOW", False);
    net_name = XInternAtom(display, "_NET_WM_NAME", False);
    utf8 = XInternAtom(display, "UTF8_STRING", False);
    net_state = XInternAtom(display, "_NET_WM_STATE", False);
    net_fullscreen = XInternAtom(display, "_NET_WM_STATE_FULLSCREEN", False);
    net_modal = XInternAtom(display, "_NET_WM_STATE_MODAL", False);
    net_workarea = XInternAtom(display, "_NET_WORKAREA", False);
    net_active_window = XInternAtom(display, "_NET_ACTIVE_WINDOW", False);
    motif_hints = XInternAtom(display, "_MOTIF_WM_HINTS", False);
    int rr_err = 0;
    has_randr = XRRQueryExtension(display, &randr_event_base, &rr_err) != 0;
    if (has_randr) {
        XRRSelectInput(display, RootWindow(display, screen), RRScreenChangeNotifyMask);
    }
    atom_clipboard = XInternAtom(display, "CLIPBOARD", False);
    atom_targets = XInternAtom(display, "TARGETS", False);
    atom_text_utf8 = XInternAtom(display, "text/plain;charset=utf-8", False);
    atom_png = XInternAtom(display, "image/png", False);
    atom_clipboard_prop = XInternAtom(display, "AVOGUI_CLIPBOARD", False);
    atom_incr = XInternAtom(display, "INCR", False);
    atom_xdnd_aware = XInternAtom(display, "XdndAware", False);
    atom_xdnd_enter = XInternAtom(display, "XdndEnter", False);
    atom_xdnd_position = XInternAtom(display, "XdndPosition", False);
    atom_xdnd_status = XInternAtom(display, "XdndStatus", False);
    atom_xdnd_leave = XInternAtom(display, "XdndLeave", False);
    atom_xdnd_drop = XInternAtom(display, "XdndDrop", False);
    atom_xdnd_finished = XInternAtom(display, "XdndFinished", False);
    atom_xdnd_selection = XInternAtom(display, "XdndSelection", False);
    atom_xdnd_type_list = XInternAtom(display, "XdndTypeList", False);
    atom_xdnd_action_copy = XInternAtom(display, "XdndActionCopy", False);
    atom_uri_list = XInternAtom(display, "text/uri-list", False);
    atom_dnd_prop = XInternAtom(display, "AVOGUI_DND", False);
    clipboard_window = XCreateSimpleWindow(display, RootWindow(display, screen), 0, 0, 1, 1, 0, 0, 0);
    XSelectInput(display, clipboard_window, PropertyChangeMask);
    Bool supported = False;
    XkbSetDetectableAutoRepeat(display, True, &supported);
    detectable_repeat = supported;
    setlocale(LC_CTYPE, "");
    XSetLocaleModifiers("");
    input_method = XOpenIM(display, NULL, NULL, NULL);
    if (!input_method) {
        XSetLocaleModifiers("@im=none");
        input_method = XOpenIM(display, NULL, NULL, NULL);
    }
    return true;
}

static size_t utf8_byte_offset(const char *text, size_t length, int char_index)
{
    if (!text || char_index <= 0) return 0;
    size_t pos = 0;
    int chars = 0;
    while (pos < length && chars < char_index) {
        unsigned char c = (unsigned char)text[pos];
        size_t step = c < 0x80 ? 1 : (c < 0xE0 ? 2 : (c < 0xF0 ? 3 : 4));
        if (pos + step > length) step = length - pos;
        pos += step;
        ++chars;
    }
    return pos;
}

static int utf8_char_count(const char *text, size_t length)
{
    int chars = 0;
    size_t pos = 0;
    while (pos < length) {
        unsigned char c = (unsigned char)text[pos];
        size_t step = c < 0x80 ? 1 : (c < 0xE0 ? 2 : (c < 0xF0 ? 3 : 4));
        if (pos + step > length) step = length - pos;
        pos += step;
        ++chars;
    }
    return chars;
}

static void emit_x11_preedit(struct x_window *x)
{
    size_t caret_byte = utf8_byte_offset(x->preedit, x->preedit_len, x->preedit_caret);
    int32_t offset = caret_byte > (size_t)INT32_MAX ? INT32_MAX : (int32_t)caret_byte;
    ag_payload((struct ag_event){ .window = x->owner->id, .kind = AG_IME_UPDATE,
        .action = offset, .code = offset }, x->preedit ? x->preedit : "", x->preedit_len);
}

static int xim_preedit_start(XIC ic, XPointer client_data, XPointer call_data)
{
    (void)ic; (void)call_data;
    struct x_window *x = (struct x_window *)client_data;
    free(x->preedit);
    x->preedit = NULL;
    x->preedit_len = 0;
    x->preedit_caret = 0;
    x->composing = true;
    ag_emit(x->owner, AG_IME_START, 0, 0);
    return -1;
}

static void xim_preedit_done(XIC ic, XPointer client_data, XPointer call_data)
{
    (void)ic; (void)call_data;
    struct x_window *x = (struct x_window *)client_data;
    free(x->preedit);
    x->preedit = NULL;
    x->preedit_len = 0;
    x->preedit_caret = 0;
    if (x->composing) ag_emit(x->owner, AG_IME_CANCEL, 0, 0);
    x->composing = false;
}

static void xim_preedit_draw(XIC ic, XPointer client_data, XPointer call_data)
{
    (void)ic;
    struct x_window *x = (struct x_window *)client_data;
    XIMPreeditDrawCallbackStruct *draw = (XIMPreeditDrawCallbackStruct *)call_data;
    if (!draw) return;
    if (!x->composing) {
        x->composing = true;
        ag_emit(x->owner, AG_IME_START, 0, 0);
    }
    char *insert = NULL;
    size_t insert_len = 0;
    if (draw->text && draw->text->length > 0) {
        if (draw->text->encoding_is_wchar && draw->text->string.wide_char) {
            size_t cap = (size_t)draw->text->length * MB_CUR_MAX + 1;
            insert = malloc(cap);
            if (insert) {
                mbstate_t st;
                memset(&st, 0, sizeof st);
                for (unsigned short i = 0; i < draw->text->length; ++i) {
                    char tmp[16];
                    size_t n = wcrtomb(tmp, draw->text->string.wide_char[i], &st);
                    if (n == (size_t)-1) continue;
                    if (insert_len + n < cap) {
                        memcpy(insert + insert_len, tmp, n);
                        insert_len += n;
                    }
                }
                insert[insert_len] = '\0';
            }
        } else if (!draw->text->encoding_is_wchar && draw->text->string.multi_byte) {
            insert_len = strlen(draw->text->string.multi_byte);
            insert = malloc(insert_len + 1);
            if (insert) memcpy(insert, draw->text->string.multi_byte, insert_len + 1);
        }
    }
    size_t first = utf8_byte_offset(x->preedit, x->preedit_len, draw->chg_first);
    size_t last = utf8_byte_offset(x->preedit, x->preedit_len, draw->chg_first + draw->chg_length);
    size_t tail_len = x->preedit_len > last ? x->preedit_len - last : 0;
    size_t next_len = first + insert_len + tail_len;
    char *next = malloc(next_len + 1);
    if (next) {
        if (first && x->preedit) memcpy(next, x->preedit, first);
        if (insert_len && insert) memcpy(next + first, insert, insert_len);
        if (tail_len && x->preedit) memcpy(next + first + insert_len, x->preedit + last, tail_len);
        next[next_len] = '\0';
        free(x->preedit);
        x->preedit = next;
        x->preedit_len = next_len;
    }
    free(insert);
    x->preedit_caret = draw->caret;
    emit_x11_preedit(x);
}

static void xim_preedit_caret(XIC ic, XPointer client_data, XPointer call_data)
{
    (void)ic;
    struct x_window *x = (struct x_window *)client_data;
    XIMPreeditCaretCallbackStruct *caret = (XIMPreeditCaretCallbackStruct *)call_data;
    if (!caret) return;
    int count = utf8_char_count(x->preedit, x->preedit_len);
    switch (caret->direction) {
    case XIMAbsolutePosition: x->preedit_caret = caret->position; break;
    case XIMForwardChar: x->preedit_caret += 1; break;
    case XIMBackwardChar: x->preedit_caret -= 1; break;
    case XIMLineStart: x->preedit_caret = 0; break;
    case XIMLineEnd: x->preedit_caret = count; break;
    default: break;
    }
    if (x->preedit_caret < 0) x->preedit_caret = 0;
    if (x->preedit_caret > count) x->preedit_caret = count;
    caret->position = x->preedit_caret;
    if (x->composing) emit_x11_preedit(x);
}

static long open_input(struct x_window *x)
{
    if (!input_method) return 0;
    XIMStyles *styles = NULL;
    if (XGetIMValues(input_method, XNQueryInputStyle, &styles, NULL) || !styles) return 0;
    bool callbacks = false, positioned = false;
    for (unsigned i = 0; i < styles->count_styles; ++i) {
        if (styles->supported_styles[i] == (XIMPreeditCallbacks | XIMStatusNothing)) callbacks = true;
        if (styles->supported_styles[i] == (XIMPreeditPosition | XIMStatusNothing)) positioned = true;
    }
    XFree(styles);
    if (callbacks) {
        XIMCallback start = { (XPointer)x, (XIMProc)xim_preedit_start };
        XIMCallback done = { (XPointer)x, (XIMProc)xim_preedit_done };
        XIMCallback draw = { (XPointer)x, (XIMProc)xim_preedit_draw };
        XIMCallback caret = { (XPointer)x, (XIMProc)xim_preedit_caret };
        XVaNestedList attr = XVaCreateNestedList(0, XNPreeditStartCallback, &start,
            XNPreeditDoneCallback, &done, XNPreeditDrawCallback, &draw,
            XNPreeditCaretCallback, &caret, NULL);
        if (attr) {
            x->input_style = XIMPreeditCallbacks | XIMStatusNothing;
            x->input = XCreateIC(input_method, XNInputStyle, x->input_style, XNClientWindow, x->handle,
                                 XNFocusWindow, x->handle, XNPreeditAttributes, attr, NULL);
            XFree(attr);
        }
    }
    if (!x->input && positioned) {
        char **missing = NULL;
        int missing_count = 0;
        char *def_str = NULL;
        x->font_set = XCreateFontSet(display, "-*-*-medium-r-normal--14-*-*-*-*-*-*-*,*",
                                     &missing, &missing_count, &def_str);
        if (missing) XFreeStringList(missing);
        if (x->font_set) {
            XPoint spot = { 0, 0 };
            XVaNestedList attr = XVaCreateNestedList(0, XNSpotLocation, &spot, XNFontSet, x->font_set, NULL);
            if (attr) {
                x->input_style = XIMPreeditPosition | XIMStatusNothing;
                x->input = XCreateIC(input_method, XNInputStyle, x->input_style, XNClientWindow, x->handle,
                                     XNFocusWindow, x->handle, XNPreeditAttributes, attr, NULL);
                XFree(attr);
            }
        }
    }
    if (!x->input) {
        x->input_style = XIMPreeditNothing | XIMStatusNothing;
        x->input = XCreateIC(input_method, XNInputStyle, x->input_style, XNClientWindow, x->handle,
                             XNFocusWindow, x->handle, NULL);
    }
    long filter = 0;
    if (x->input) XGetICValues(x->input, XNFilterEvents, &filter, NULL);
    return filter;
}

static int title_x11(struct ag_window *w, const char *title)
{
    Window xid = state(w)->handle;
    if (!xid) return AG_CLOSED;
    size_t length = strlen(title);
    if (length > INT_MAX) return AG_INVALID;
    XChangeProperty(display, xid, net_name, utf8, 8, PropModeReplace,
                    (const unsigned char *)title, (int)length);
    XStoreName(display, xid, title);
    XFlush(display);
    return 0;
}

static float x11_global_scale(void)
{
    const char *env = getenv("AVOCET_GUI_SCALE");
    if (!env || !*env) env = getenv("GDK_SCALE");
    if (!env || !*env) env = getenv("QT_SCALE_FACTOR");
    if (env && *env) {
        char *end = NULL;
        float parsed = strtof(env, &end);
        if (end && end != env && isfinite(parsed) && parsed >= 0.5f && parsed <= 8.0f) return parsed;
    }
    char *rms = XResourceManagerString(display);
    if (rms) {
        XrmInitialize();
        XrmDatabase db = XrmGetStringDatabase(rms);
        if (db) {
            char *type = NULL;
            XrmValue val;
            if (XrmGetResource(db, "Xft.dpi", "Xft.Dpi", &type, &val) && val.addr) {
                char *end = NULL;
                float dpi = strtof(val.addr, &end);
                XrmDestroyDatabase(db);
                if (end && end != val.addr && isfinite(dpi) && dpi >= 48.0f && dpi <= 768.0f) {
                    return dpi / 96.0f;
                }
            } else {
                XrmDestroyDatabase(db);
            }
        }
    }
    return 1.0f;
}

static bool x11_workarea(int *wx, int *wy, int *ww, int *wh)
{
    Atom actual_type = None;
    int actual_format = 0;
    unsigned long nitems = 0, bytes_after = 0;
    unsigned char *prop = NULL;
    if (XGetWindowProperty(display, RootWindow(display, screen), net_workarea, 0, 4, False,
                           XA_CARDINAL, &actual_type, &actual_format, &nitems, &bytes_after, &prop) == Success &&
        prop && actual_format == 32 && nitems >= 4) {
        const long *vals = (const long *)prop;
        *wx = (int)vals[0];
        *wy = (int)vals[1];
        *ww = (int)vals[2];
        *wh = (int)vals[3];
        XFree(prop);
        return true;
    }
    if (prop) XFree(prop);
    return false;
}

static int monitors_x11(struct ag_monitor **out, int32_t *count_out)
{
    if (!display) return AG_UNAVAILABLE;
    float base_scale = x11_global_scale();
    int work_x = 0, work_y = 0, work_w = 0, work_h = 0;
    bool has_work = x11_workarea(&work_x, &work_y, &work_w, &work_h);

    if (has_randr) {
        int count = 0;
        XRRMonitorInfo *infos = XRRGetMonitors(display, RootWindow(display, screen), True, &count);
        if (infos && count > 0) {
            struct ag_monitor *list = calloc((size_t)count, sizeof *list);
            if (!list) {
                XRRFreeMonitors(infos);
                return AG_UNAVAILABLE;
            }
            for (int i = 0; i < count; ++i) {
                struct ag_monitor *m = &list[i];
                char *atom_name = infos[i].name ? XGetAtomName(display, infos[i].name) : NULL;
                if (atom_name) {
                    m->name = strdup(atom_name);
                    XFree(atom_name);
                } else {
                    char fallback[64];
                    snprintf(fallback, sizeof fallback, "X11 Monitor %d", i + 1);
                    m->name = strdup(fallback);
                }
                float scale = base_scale;
                m->bx = (float)infos[i].x / scale;
                m->by = (float)infos[i].y / scale;
                m->bw = (float)infos[i].width / scale;
                m->bh = (float)infos[i].height / scale;
                if (has_work) {
                    int ix0 = infos[i].x > work_x ? infos[i].x : work_x;
                    int iy0 = infos[i].y > work_y ? infos[i].y : work_y;
                    int ix1 = (infos[i].x + infos[i].width) < (work_x + work_w) ? (infos[i].x + infos[i].width) : (work_x + work_w);
                    int iy1 = (infos[i].y + infos[i].height) < (work_y + work_h) ? (infos[i].y + infos[i].height) : (work_y + work_h);
                    if (ix1 > ix0 && iy1 > iy0) {
                        m->wx = (float)ix0 / scale;
                        m->wy = (float)iy0 / scale;
                        m->ww = (float)(ix1 - ix0) / scale;
                        m->wh = (float)(iy1 - iy0) / scale;
                    } else {
                        m->wx = m->bx; m->wy = m->by; m->ww = m->bw; m->wh = m->bh;
                    }
                } else {
                    m->wx = m->bx; m->wy = m->by; m->ww = m->bw; m->wh = m->bh;
                }
                m->scale = scale;
                m->primary = infos[i].primary != 0;
            }
            XRRFreeMonitors(infos);
            bool any_primary = false;
            for (int i = 0; i < count; ++i) if (list[i].primary) any_primary = true;
            if (!any_primary) list[0].primary = true;
            *out = list;
            *count_out = (int32_t)count;
            return 0;
        }
        if (infos) XRRFreeMonitors(infos);
    }

    struct ag_monitor *single = calloc(1, sizeof *single);
    if (!single) return AG_UNAVAILABLE;
    single->name = strdup("X11 Default");
    single->scale = base_scale;
    single->bx = 0.0f;
    single->by = 0.0f;
    single->bw = (float)DisplayWidth(display, screen) / base_scale;
    single->bh = (float)DisplayHeight(display, screen) / base_scale;
    if (has_work) {
        single->wx = (float)work_x / base_scale;
        single->wy = (float)work_y / base_scale;
        single->ww = (float)work_w / base_scale;
        single->wh = (float)work_h / base_scale;
    } else {
        single->wx = single->bx; single->wy = single->by;
        single->ww = single->bw; single->wh = single->bh;
    }
    single->primary = true;
    *out = single;
    *count_out = 1;
    return 0;
}

static void update_x11_window_scale(struct ag_window *w)
{
    float next = x11_global_scale();
    if (next != w->scale) {
        ag_scale(w, next);
    }
}

static void size_hints(struct ag_window *w, int width, int height)
{
    XSizeHints hints = { 0 };
    if (!w->resizable) {
        hints.flags = PMinSize | PMaxSize;
        hints.min_width = hints.max_width = width;
        hints.min_height = hints.max_height = height;
    } else {
        if (w->min_width) {
            hints.flags |= PMinSize;
            hints.min_width = ag_pixels(w->min_width, w->scale);
            hints.min_height = ag_pixels(w->min_height, w->scale);
        }
        if (w->max_width) {
            hints.flags |= PMaxSize;
            hints.max_width = ag_pixels(w->max_width, w->scale);
            hints.max_height = ag_pixels(w->max_height, w->scale);
        }
    }
    XSetWMNormalHints(display, state(w)->handle, &hints);
}

static int open_x11(struct ag_window *w, const char *title)
{
    struct x_window *x = calloc(1, sizeof *x);
    if (!x) return AG_UNAVAILABLE;
    w->platform = x;
    x->owner = w;
    w->scale = x11_global_scale();
    int width = ag_pixels(w->width, w->scale), height = ag_pixels(w->height, w->scale);
    w->width = (float)width / w->scale;
    w->height = (float)height / w->scale;
    XSetWindowAttributes attrs = { 0 };
    attrs.background_pixmap = None;
    attrs.bit_gravity = NorthWestGravity;
    x->handle = XCreateWindow(display, RootWindow(display, screen), 0, 0,
                              (unsigned int)width, (unsigned int)height, 0,
                              CopyFromParent, InputOutput, CopyFromParent,
                              CWBackPixmap | CWBitGravity, &attrs);
    x->gc = XCreateGC(display, x->handle, 0, NULL);
    if (!x->gc || title_x11(w, title) < 0) {
        if (x->gc) XFreeGC(display, x->gc);
        XDestroyWindow(display, x->handle);
        free(x);
        return AG_UNAVAILABLE;
    }
    long filter = open_input(x);
    XSelectInput(display, x->handle, filter | ExposureMask | StructureNotifyMask | FocusChangeMask |
                 EnterWindowMask | LeaveWindowMask | PointerMotionMask | ButtonPressMask |
                 ButtonReleaseMask | KeyPressMask | KeyReleaseMask);
    XSetWMProtocols(display, x->handle, &delete_window, 1);
    Atom xdnd_version = 5;
    XChangeProperty(display, x->handle, atom_xdnd_aware, XA_ATOM, 32, PropModeReplace,
                    (const unsigned char *)&xdnd_version, 1);
    size_hints(w, width, height);
    if (!w->decorations) {
        unsigned long hints[] = { 2, 0, 0, 0, 0 }; /* MWM_HINTS_DECORATIONS */
        XChangeProperty(display, x->handle, motif_hints, motif_hints, 32, PropModeReplace,
                        (const unsigned char *)hints, 5);
    }
    if (w->parent_id > 0) {
        struct ag_window *parent = ag_find_window(w->parent_id);
        if (parent && parent->platform) {
            Window parent_xid = state(parent)->handle;
            if (parent_xid) XSetTransientForHint(display, x->handle, parent_xid);
        }
    }
    Atom states[2];
    int state_count = 0;
    if (w->fullscreen) states[state_count++] = net_fullscreen;
    if (w->modal) states[state_count++] = net_modal;
    if (state_count > 0) {
        XChangeProperty(display, x->handle, net_state, XA_ATOM, 32, PropModeReplace,
                        (const unsigned char *)states, state_count);
    }
    x->next = windows;
    windows = x;
    w->native_display = display;
    w->native_handle = (uintptr_t)x->handle;
    w->surface_kind = 3;
    if (w->visible) XMapWindow(display, x->handle);
    XFlush(display);
    return 0;
}

static int close_x11(struct ag_window *w)
{
    struct x_window *x = state(w);
    struct x_window **link = &windows;
    while (*link != x) link = &(*link)->next;
    *link = x->next;
    if (x->image) XDestroyImage(x->image);
    if (x->input) XDestroyIC(x->input);
    if (x->font_set) XFreeFontSet(display, x->font_set);
    if (x->cursor) XFreeCursor(display, x->cursor);
    free(x->preedit);
    XFreeGC(display, x->gc);
    if (x->handle) XDestroyWindow(display, x->handle);
    XFlush(display);
    free(x);
    return 0;
}

static int size_x11(struct ag_window *w, float width, float height)
{
    if (!state(w)->handle) return AG_CLOSED;
    w->bypass_pacing = true;
    int wp = ag_pixels(width, w->scale), hp = ag_pixels(height, w->scale);
    size_hints(w, wp, hp);
    XResizeWindow(display, state(w)->handle, wp, hp);
    XFlush(display);
    return 0;
}

static int position_x11(struct ag_window *w, float x, float y)
{
    if (!state(w)->handle) return AG_CLOSED;
    XMoveWindow(display, state(w)->handle, (int)(x * w->scale), (int)(y * w->scale));
    XFlush(display);
    return 0;
}

static int fullscreen_x11(struct ag_window *w, bool enabled)
{
    if (!state(w)->handle) return AG_CLOSED;
    Window xid = state(w)->handle;
    if (!w->visible) {
        if (enabled) XChangeProperty(display, xid, net_state, XA_ATOM, 32, PropModeReplace,
                                     (const unsigned char *)&net_fullscreen, 1);
        else XDeleteProperty(display, xid, net_state);
    } else {
        XEvent event = { 0 };
        event.xclient = (XClientMessageEvent){ .type = ClientMessage, .display = display, .window = xid,
            .message_type = net_state, .format = 32, .data.l = { enabled, (long)net_fullscreen, 0, 1, 0 } };
        if (!XSendEvent(display, RootWindow(display, screen), False,
                        SubstructureNotifyMask | SubstructureRedirectMask, &event)) return AG_IO;
    }
    w->fullscreen = enabled;
    XFlush(display);
    return 0;
}

static int minimize_x11(struct ag_window *w, bool enabled)
{
    Window xid = state(w)->handle;
    if (!xid) return AG_CLOSED;
    if (!w->visible) return AG_UNSUPPORTED;
    if (enabled) {
        if (!XIconifyWindow(display, xid, screen)) return AG_IO;
    } else {
        XMapWindow(display, xid);
    }
    XFlush(display);
    return 0;
}

static int show_x11(struct ag_window *w, bool visible)
{
    Window xid = state(w)->handle;
    if (!xid) return AG_CLOSED;
    if (w->visible == visible) return 0;
    if (visible) {
        XMapWindow(display, xid);
        ag_window_damage_all(w);
    } else {
        XWithdrawWindow(display, xid, screen);
    }
    w->visible = visible;
    XFlush(display);
    return 0;
}

static unsigned long component(unsigned channel, unsigned long mask)
{
    if (!mask) return 0;
    unsigned shift = 0;
    while (!(mask & 1)) { mask >>= 1; ++shift; }
    return ((channel * mask + 127) / 255) << shift;
}

static int present_x11(struct ag_window *w)
{
    struct x_window *x = state(w);
    if (!x->handle) return AG_CLOSED;
    Visual *visual = DefaultVisual(display, screen);
    if (visual->class != TrueColor && visual->class != DirectColor) return AG_RENDER;
    int width = w->pixel_width, height = w->pixel_height;
    if (!x->image || width != x->image->width || height != x->image->height) {
        if (x->image) XDestroyImage(x->image);
        XImage *image = XCreateImage(display, visual, DefaultDepth(display, screen), ZPixmap,
                                     0, NULL, width, height, 32, 0);
        x->image = image;
        if (!image) return AG_RENDER;
        image->data = malloc((size_t)image->bytes_per_line * height);
        if (!image->data) {
            XDestroyImage(image);
            x->image = NULL;
            return AG_RENDER;
        }
    }
    XImage *image = x->image;
    if (image->bits_per_pixel == 32 && image->byte_order == LSBFirst && image->bytes_per_line == width * 4 &&
        image->red_mask == 0xff0000 && image->green_mask == 0xff00 && image->blue_mask == 0xff) {
        memcpy(image->data, w->pixels, (size_t)width * height * 4);
    } else {
        for (int row = 0; row < height; ++row) {
            for (int col = 0; col < width; ++col) {
                uint32_t pixel = w->pixels[(size_t)row * width + col];
                XPutPixel(image, col, row, component((pixel >> 16) & 255, image->red_mask) |
                    component((pixel >> 8) & 255, image->green_mask) | component(pixel & 255, image->blue_mask));
            }
        }
    }
    XPutImage(display, x->handle, x->gc, image, 0, 0, 0, 0, width, height);
    XFlush(display);
    return 0;
}

static int mods(unsigned state)
{
    return ((state & ShiftMask) ? AG_SHIFT : 0) | ((state & ControlMask) ? AG_CONTROL : 0) |
           ((state & Mod1Mask) ? AG_ALT : 0) | ((state & Mod4Mask) ? AG_SUPER : 0);
}

static void emit_key(struct x_window *x, XKeyEvent *key, int action)
{
    unsigned raw = key->keycode;
    int code = ag_linux_keysym((uint32_t)XkbKeycodeToKeysym(display, (KeyCode)raw,
                                                         XkbGroupForCoreState(key->state), 0));
    int modifier = code == AG_KEY_SHIFT ? AG_SHIFT : code == AG_KEY_CONTROL ? AG_CONTROL :
                   code == AG_KEY_ALT ? AG_ALT : code == AG_KEY_SUPER ? AG_SUPER : 0;
    int state = mods(key->state);
    ag_input(x->owner, AG_KEY, action, code, action == AG_KEY_UP ? state & ~modifier : state | modifier,
             (int)raw, 0, 0, 0, 0);
}

static void emit_text(struct x_window *x, XKeyEvent *key)
{
    char buffer[64], *text = buffer;
    Status status = XLookupChars;
    int length = x->input ? Xutf8LookupString(x->input, key, buffer, sizeof buffer, NULL, &status)
                          : XLookupString(key, buffer, sizeof buffer, NULL, NULL);
    if (x->input && status == XBufferOverflow && length > 0) {
        text = malloc((size_t)length);
        if (!text) return;
        length = Xutf8LookupString(x->input, key, text, length, NULL, &status);
    }
    if (length > 0 && (status == XLookupChars || status == XLookupBoth) &&
        (unsigned char)text[0] >= 32 && (unsigned char)text[0] != 127 &&
        (x->input || (unsigned char)text[0] < 128) && !(mods(key->state) & AG_SUPER)) {
        int kind = x->composing ? AG_IME_COMMIT : AG_TEXT_INPUT;
        if (x->composing) {
            x->composing = false;
            free(x->preedit);
            x->preedit = NULL;
            x->preedit_len = 0;
            x->preedit_caret = 0;
        }
        ag_payload((struct ag_event){ .window = x->owner->id, .kind = kind }, text, (size_t)length);
    }
    if (text != buffer) free(text);
}

static void handle_selection_request(XSelectionRequestEvent *req)
{
    XEvent reply = { 0 };
    reply.xselection.type = SelectionNotify;
    reply.xselection.display = req->display;
    reply.xselection.requestor = req->requestor;
    reply.xselection.selection = req->selection;
    reply.xselection.target = req->target;
    reply.xselection.time = req->time;
    reply.xselection.property = None;
    Atom prop = req->property == None ? req->target : req->property;
    if (req->selection == atom_clipboard && owned_clipboard) {
        if (req->target == atom_targets) {
            Atom targets[4];
            int count = 0;
            targets[count++] = atom_targets;
            if (owned_clipboard_png) {
                targets[count++] = atom_png;
            } else {
                targets[count++] = utf8;
                targets[count++] = atom_text_utf8;
                targets[count++] = XA_STRING;
            }
            XChangeProperty(display, req->requestor, prop, XA_ATOM, 32, PropModeReplace,
                            (const unsigned char *)targets, count);
            reply.xselection.property = prop;
        } else if (owned_clipboard_png && req->target == atom_png) {
            XChangeProperty(display, req->requestor, prop, atom_png, 8, PropModeReplace,
                            owned_clipboard, (int)owned_clipboard_size);
            reply.xselection.property = prop;
        } else if (!owned_clipboard_png &&
                   (req->target == utf8 || req->target == atom_text_utf8 || req->target == XA_STRING)) {
            XChangeProperty(display, req->requestor, prop, req->target, 8, PropModeReplace,
                            owned_clipboard, (int)owned_clipboard_size);
            reply.xselection.property = prop;
        }
    }
    XSendEvent(display, req->requestor, False, 0, &reply);
    XFlush(display);
}

static bool window_has_uri_type(Window source, const long *data)
{
    for (int i = 2; i < 5; ++i) {
        if ((Atom)data[i] == atom_uri_list) return true;
    }
    if (!(data[1] & 1)) return false;
    Atom actual_type = None;
    int actual_format = 0;
    unsigned long count = 0, remaining = 0;
    unsigned char *bytes = NULL;
    if (XGetWindowProperty(display, source, atom_xdnd_type_list, 0, 1024, False, XA_ATOM,
                           &actual_type, &actual_format, &count, &remaining, &bytes) != Success || !bytes)
        return false;
    bool found = false;
    if (actual_format == 32) {
        const Atom *atoms = (const Atom *)bytes;
        for (unsigned long i = 0; i < count; ++i) {
            if (atoms[i] == atom_uri_list) { found = true; break; }
        }
    }
    XFree(bytes);
    return found;
}

static void send_xdnd_status(struct x_window *x)
{
    if (!x->dnd_source) return;
    XEvent reply = { 0 };
    reply.xclient.type = ClientMessage;
    reply.xclient.display = display;
    reply.xclient.window = x->dnd_source;
    reply.xclient.message_type = atom_xdnd_status;
    reply.xclient.format = 32;
    reply.xclient.data.l[0] = (long)x->handle;
    reply.xclient.data.l[1] = x->dnd_has_uri ? 1 : 0;
    reply.xclient.data.l[4] = x->dnd_has_uri ? (long)atom_xdnd_action_copy : None;
    XSendEvent(display, x->dnd_source, False, NoEventMask, &reply);
    XFlush(display);
}

static void send_xdnd_finished(struct x_window *x, bool accepted)
{
    if (!x->dnd_source) return;
    XEvent reply = { 0 };
    reply.xclient.type = ClientMessage;
    reply.xclient.display = display;
    reply.xclient.window = x->dnd_source;
    reply.xclient.message_type = atom_xdnd_finished;
    reply.xclient.format = 32;
    reply.xclient.data.l[0] = (long)x->handle;
    reply.xclient.data.l[1] = accepted ? 1 : 0;
    reply.xclient.data.l[2] = accepted ? (long)atom_xdnd_action_copy : None;
    XSendEvent(display, x->dnd_source, False, NoEventMask, &reply);
    XFlush(display);
    x->dnd_source = None;
    x->dnd_has_uri = false;
}

static int read_window_property(Window win, Atom property, uint8_t **out_data, size_t *out_size)
{
    *out_data = NULL;
    *out_size = 0;
    Atom actual_type = None;
    int actual_format = 0;
    unsigned long count = 0, remaining = 0;
    unsigned char *bytes = NULL;
    if (XGetWindowProperty(display, win, property, 0, 16 * 1024 * 1024, True, AnyPropertyType,
                           &actual_type, &actual_format, &count, &remaining, &bytes) != Success)
        return AG_IO;
    if (actual_type == atom_incr) {
        if (bytes) XFree(bytes);
        return AG_UNSUPPORTED;
    }
    if (!bytes || actual_format != 8) {
        if (bytes) XFree(bytes);
        return 0;
    }
    uint8_t *copy = malloc(count + 1);
    if (!copy) {
        XFree(bytes);
        return AG_IO;
    }
    memcpy(copy, bytes, count);
    copy[count] = '\0';
    XFree(bytes);
    *out_data = copy;
    *out_size = (size_t)count;
    return 1;
}

static void raise_modal_child_x11(struct ag_window *w)
{
    struct ag_window *modal = ag_window_modal_child(w->id);
    if (!modal || !modal->platform) return;
    Window mh = state(modal)->handle;
    if (!mh) return;
    XRaiseWindow(display, mh);
    XEvent ev = { 0 };
    ev.xclient = (XClientMessageEvent){
        .type = ClientMessage, .display = display, .window = mh,
        .message_type = net_active_window, .format = 32,
        .data.l = { 1, CurrentTime, (long)state(w)->handle, 0, 0 }
    };
    XSendEvent(display, RootWindow(display, screen), False,
               SubstructureNotifyMask | SubstructureRedirectMask, &ev);
    XSetInputFocus(display, mh, RevertToParent, CurrentTime);
    XFlush(display);
    ag_request_modal_attention(modal);
}

static void dispatch(XEvent *event)
{
    if (event->type == SelectionRequest) {
        handle_selection_request(&event->xselectionrequest);
        return;
    }
    if (event->type == SelectionClear && event->xselectionclear.selection == atom_clipboard) {
        free(owned_clipboard);
        owned_clipboard = NULL;
        owned_clipboard_size = 0;
        owned_clipboard_png = false;
        return;
    }
    if (has_randr && event->type == randr_event_base + RRScreenChangeNotify) {
        XRRUpdateConfiguration(event);
        for (struct x_window *item = windows; item; item = item->next) {
            update_x11_window_scale(item->owner);
        }
        return;
    }
    struct x_window *x = windows;
    while (x && x->handle != event->xany.window) x = x->next;
    if (!x) return;
    struct ag_window *w = x->owner;
    switch (event->type) {
    case ClientMessage:
        if (event->xclient.message_type == protocols && event->xclient.format == 32 &&
            (Atom)event->xclient.data.l[0] == delete_window) {
            ag_emit(w, AG_CLOSE_REQUESTED, 0, 0);
        } else if (event->xclient.message_type == atom_xdnd_enter && event->xclient.format == 32) {
            x->dnd_source = (Window)event->xclient.data.l[0];
            x->dnd_has_uri = window_has_uri_type(x->dnd_source, event->xclient.data.l);
        } else if (event->xclient.message_type == atom_xdnd_position && event->xclient.format == 32) {
            x->dnd_source = (Window)event->xclient.data.l[0];
            long packed = event->xclient.data.l[2];
            int rx = (int)(packed >> 16), ry = (int)(packed & 0xFFFF);
            int lx = 0, ly = 0;
            Window child;
            if (XTranslateCoordinates(display, RootWindow(display, screen), x->handle, rx, ry, &lx, &ly, &child)) {
                x->dnd_x = (float)lx;
                x->dnd_y = (float)ly;
            }
            send_xdnd_status(x);
        } else if (event->xclient.message_type == atom_xdnd_leave) {
            x->dnd_source = None;
            x->dnd_has_uri = false;
        } else if (event->xclient.message_type == atom_xdnd_drop && event->xclient.format == 32) {
            x->dnd_source = (Window)event->xclient.data.l[0];
            if (x->dnd_has_uri) {
                Time stamp = (Time)event->xclient.data.l[2];
                XConvertSelection(display, atom_xdnd_selection, atom_uri_list, atom_dnd_prop, x->handle,
                                  stamp ? stamp : CurrentTime);
                XFlush(display);
            } else {
                send_xdnd_finished(x, false);
            }
        }
        break;
    case SelectionNotify:
        if (event->xselection.selection == atom_xdnd_selection) {
            bool accepted = false;
            if (event->xselection.property == atom_dnd_prop) {
                uint8_t *bytes = NULL;
                size_t len = 0;
                if (read_window_property(x->handle, atom_dnd_prop, &bytes, &len) > 0 && bytes) {
                    ag_linux_emit_uri_list(w, x->dnd_x, x->dnd_y, (const char *)bytes, len);
                    free(bytes);
                    accepted = true;
                }
            }
            send_xdnd_finished(x, accepted);
        }
        break;
    case DestroyNotify:
        x->handle = None;
        ag_emit(w, AG_CLOSE_REQUESTED, 0, 0);
        break;
    case ConfigureNotify: {
        update_x11_window_scale(w);
        float width = (float)event->xconfigure.width / w->scale;
        float height = (float)event->xconfigure.height / w->scale;
        ag_resize(w, width, height);
        Window child;
        int px, py;
        if (XTranslateCoordinates(display, x->handle, RootWindow(display, screen), 0, 0, &px, &py, &child) &&
            (px != x->x || py != x->y)) {
            x->x = px;
            x->y = py;
            ag_emit(w, AG_MOVED, (float)px / w->scale, (float)py / w->scale);
        }
        break;
    }
    case Expose:
        ag_window_add_damage(w, event->xexpose.x, event->xexpose.y,
                             event->xexpose.width, event->xexpose.height);
        break;
    case FocusIn:
    case FocusOut:
        if (event->xfocus.mode == NotifyGrab || event->xfocus.mode == NotifyUngrab) break;
        if (event->type == FocusIn && ag_window_has_modal_child(w->id)) {
            raise_modal_child_x11(w);
            break;
        }
        if (x->input) {
            if (event->type == FocusIn) XSetICFocus(x->input);
            else XUnsetICFocus(x->input);
        }
        if (event->type == FocusOut) memset(x->pressed, 0, sizeof x->pressed);
        ag_focus(w, event->type == FocusIn);
        break;
    case EnterNotify:
    case LeaveNotify:
        ag_input(w, AG_POINTER, event->type == EnterNotify ? AG_POINTER_ENTER : AG_POINTER_LEAVE,
                 0, mods(event->xcrossing.state), 0, (float)event->xcrossing.x / w->scale,
                 (float)event->xcrossing.y / w->scale, 0, 0);
        break;
    case MotionNotify:
        ag_input(w, AG_POINTER, AG_POINTER_MOVE, 0, mods(event->xmotion.state), 0,
                 (float)event->xmotion.x / w->scale, (float)event->xmotion.y / w->scale, 0, 0);
        break;
    case ButtonPress:
    case ButtonRelease: {
        if (event->type == ButtonPress && ag_window_has_modal_child(w->id)) {
            raise_modal_child_x11(w);
            break;
        }
        XButtonEvent *button = &event->xbutton;
        if (button->button >= 4 && button->button <= 7) {
            if (event->type == ButtonPress) {
                float dx = button->button == 6 ? -40 : button->button == 7 ? 40 : 0;
                float dy = button->button == 4 ? -40 : button->button == 5 ? 40 : 0;
                ag_input(w, AG_SCROLL, 0, 0, mods(button->state), 0, (float)button->x / w->scale,
                         (float)button->y / w->scale, dx, dy);
            }
            break;
        }
        int code = 0;
        switch (button->button) {
        case 1: code = AG_PRIMARY; break;
        case 2: code = AG_MIDDLE; break;
        case 3: code = AG_SECONDARY; break;
        case 8: code = AG_BACK; break;
        case 9: code = AG_FORWARD; break;
        default: code = (int)button->button; break;
        }
        ag_input(w, AG_POINTER, event->type == ButtonPress ? AG_POINTER_DOWN : AG_POINTER_UP,
                 code, mods(button->state), 0, (float)button->x / w->scale,
                 (float)button->y / w->scale, 0, 0);
        break;
    }
    case KeyPress:
    case KeyRelease: {
        unsigned raw = event->xkey.keycode;
        if (raw >= sizeof x->pressed / sizeof x->pressed[0]) break;
        bool down = event->type == KeyPress;
        if (!down && !detectable_repeat && XPending(display)) {
            XEvent next;
            XPeekEvent(display, &next);
            if (next.type == KeyPress && next.xkey.window == x->handle &&
                next.xkey.keycode == raw && next.xkey.time == event->xkey.time) break;
        }
        emit_key(x, &event->xkey, down ? (x->pressed[raw] ? AG_KEY_REPEAT : AG_KEY_DOWN) : AG_KEY_UP);
        if (down) emit_text(x, &event->xkey);
        x->pressed[raw] = down;
        break;
    }
    }
}

static int64_t redraw_wait_us_x11(struct ag_window *w, int64_t now_us)
{
    if (!w || !w->presented_once || w->bypass_pacing) return 0;
    int64_t elapsed = now_us - w->last_present_us;
    if (elapsed < 0 || elapsed >= AG_FRAME_INTERVAL_US) return 0;
    return AG_FRAME_INTERVAL_US - elapsed;
}

static int pump_x11(int64_t timeout)
{
    int64_t start = ag_linux_ms();
    for (;;) {
        while (XPending(display)) {
            XEvent event;
            XNextEvent(display, &event);
            if (!XFilterEvent(&event, None)) dispatch(&event);
        }
        int64_t pace = ag_next_pace_wait_ms();
        if (pace == 0) return 0;
        int64_t remaining = timeout < 0 ? -1 : timeout - (ag_linux_ms() - start);
        if (timeout > 0 && remaining <= 0) return 0;
        if (pace > 0 && (remaining < 0 || pace < remaining)) remaining = pace;
        struct pollfd fd = { .fd = ConnectionNumber(display), .events = POLLIN };
        int rc = poll(&fd, 1, remaining > INT_MAX ? INT_MAX : (int)remaining);
        if (rc < 0 && errno == EINTR) continue;
        if (rc < 0 || (fd.revents & (POLLERR | POLLHUP | POLLNVAL))) return AG_IO;
        if (rc == 0) {
            if (ag_next_pace_wait_ms() == 0) return 0;
            if (timeout == 0 || (timeout > 0 && ag_linux_ms() - start >= timeout)) return 0;
        }
    }
}

static int cursor_x11(struct ag_window *w, int32_t shape)
{
    static const unsigned shapes[] = {
        XC_left_ptr, XC_hand2, XC_xterm, XC_crosshair, XC_fleur, XC_sb_h_double_arrow,
        XC_sb_v_double_arrow, XC_bottom_right_corner, XC_bottom_left_corner, XC_pirate, XC_watch
    };
    struct x_window *x = state(w);
    if (!x->handle) return AG_CLOSED;
    Cursor cursor;
    if (shape == AG_CURSOR_HIDDEN) {
        Pixmap pixel = XCreateBitmapFromData(display, x->handle, "\0", 1, 1);
        if (!pixel) return AG_UNAVAILABLE;
        XColor color = { 0 };
        cursor = XCreatePixmapCursor(display, pixel, pixel, &color, &color, 0, 0);
        XFreePixmap(display, pixel);
    } else {
        cursor = XCreateFontCursor(display, shapes[shape]);
    }
    if (!cursor) return AG_UNAVAILABLE;
    XDefineCursor(display, x->handle, cursor);
    if (x->cursor) XFreeCursor(display, x->cursor);
    x->cursor = cursor;
    XFlush(display);
    return 0;
}

static int ime_area_x11(struct ag_window *w, float x, float y, float width, float height)
{
    struct x_window *window = state(w);
    if (!window->input) return AG_UNSUPPORTED;
    if (width == 0 && height == 0) {
        char *discarded = Xutf8ResetIC(window->input);
        if (discarded) XFree(discarded);
        free(window->preedit);
        window->preedit = NULL;
        window->preedit_len = 0;
        window->preedit_caret = 0;
        window->composing = false;
        return 0;
    }
    if (window->input_style & XIMPreeditCallbacks) return 0;
    if (!(window->input_style & XIMPreeditPosition)) return AG_UNSUPPORTED;
    float bottom = (y + height) * w->scale;
    XPoint spot = { (short)(x * w->scale), (short)(bottom > SHRT_MAX ? SHRT_MAX : bottom) };
    XVaNestedList attr = XVaCreateNestedList(0, XNSpotLocation, &spot, NULL);
    if (!attr) return AG_UNAVAILABLE;
    char *failure = XSetICValues(window->input, XNPreeditAttributes, attr, NULL);
    XFree(attr);
    return failure ? AG_IO : 0;
}

static int read_x11_selection(Atom target, uint8_t **out_data, size_t *out_size)
{
    if (!clipboard_window) return AG_UNAVAILABLE;
    XDeleteProperty(display, clipboard_window, atom_clipboard_prop);
    XConvertSelection(display, atom_clipboard, target, atom_clipboard_prop, clipboard_window, CurrentTime);
    XFlush(display);
    int64_t deadline = ag_linux_ms() + 1000;
    for (;;) {
        XEvent ev;
        if (XCheckTypedWindowEvent(display, clipboard_window, SelectionNotify, &ev)) {
            if (ev.xselection.property == None) return 0;
            return read_window_property(clipboard_window, ev.xselection.property, out_data, out_size);
        }
        if (XCheckTypedEvent(display, SelectionRequest, &ev)) {
            handle_selection_request(&ev.xselectionrequest);
            continue;
        }
        int64_t remaining = deadline - ag_linux_ms();
        if (remaining <= 0) return AG_IO;
        struct pollfd fd = { .fd = ConnectionNumber(display), .events = POLLIN };
        int rc = poll(&fd, 1, (int)remaining);
        if (rc < 0 && errno == EINTR) continue;
        if (rc <= 0) return AG_IO;
        XEventsQueued(display, QueuedAfterReading);
    }
}

static int clipboard_read_text_x11(char **text_out)
{
    if (XGetSelectionOwner(display, atom_clipboard) == clipboard_window) {
        if (!owned_clipboard || owned_clipboard_png) return 0;
        char *copy = malloc(owned_clipboard_size + 1);
        if (!copy) return AG_IO;
        memcpy(copy, owned_clipboard, owned_clipboard_size);
        copy[owned_clipboard_size] = '\0';
        *text_out = copy;
        return 1;
    }
    Atom targets[3] = { utf8, atom_text_utf8, XA_STRING };
    for (int i = 0; i < 3; ++i) {
        uint8_t *bytes = NULL;
        size_t size = 0;
        int rc = read_x11_selection(targets[i], &bytes, &size);
        if (rc < 0) return rc;
        if (rc > 0) {
            *text_out = (char *)bytes;
            return 1;
        }
    }
    return 0;
}

static int clipboard_write_text_x11(const char *text)
{
    if (!clipboard_window) return AG_UNAVAILABLE;
    size_t length = strlen(text);
    uint8_t *copy = malloc(length + 1);
    if (!copy) return AG_IO;
    memcpy(copy, text, length + 1);
    free(owned_clipboard);
    owned_clipboard = copy;
    owned_clipboard_size = length;
    owned_clipboard_png = false;
    XSetSelectionOwner(display, atom_clipboard, clipboard_window, CurrentTime);
    XFlush(display);
    return XGetSelectionOwner(display, atom_clipboard) == clipboard_window ? 0 : AG_IO;
}

static int clipboard_read_png_x11(uint8_t **png_out, size_t *size_out)
{
    if (XGetSelectionOwner(display, atom_clipboard) == clipboard_window) {
        if (!owned_clipboard || !owned_clipboard_png) return 0;
        uint8_t *copy = malloc(owned_clipboard_size);
        if (!copy) return AG_IO;
        memcpy(copy, owned_clipboard, owned_clipboard_size);
        *png_out = copy;
        *size_out = owned_clipboard_size;
        return 1;
    }
    return read_x11_selection(atom_png, png_out, size_out);
}

static int clipboard_write_png_x11(const uint8_t *png, size_t size)
{
    if (!clipboard_window) return AG_UNAVAILABLE;
    uint8_t *copy = malloc(size);
    if (!copy) return AG_IO;
    memcpy(copy, png, size);
    free(owned_clipboard);
    owned_clipboard = copy;
    owned_clipboard_size = size;
    owned_clipboard_png = true;
    XSetSelectionOwner(display, atom_clipboard, clipboard_window, CurrentTime);
    XFlush(display);
    return XGetSelectionOwner(display, atom_clipboard) == clipboard_window ? 0 : AG_IO;
}

static int export_handle_x11(struct ag_window *w, char *buf, size_t cap)
{
    if (!w || !buf || cap == 0 || !w->platform) return AG_UNSUPPORTED;
    Window xid = state(w)->handle;
    if (!xid) return AG_CLOSED;
    int n = snprintf(buf, cap, "x11:%lx", (unsigned long)xid);
    return (n > 0 && (size_t)n < cap) ? 0 : AG_INVALID;
}

const struct ag_backend ag_x11 = {
    connect_x11, open_x11, close_x11, title_x11, size_x11, position_x11,
    fullscreen_x11, minimize_x11, show_x11, pump_x11, present_x11,
    .cursor = cursor_x11, .ime_area = ime_area_x11,
    .clipboard_read_text = clipboard_read_text_x11,
    .clipboard_write_text = clipboard_write_text_x11,
    .clipboard_read_png = clipboard_read_png_x11,
    .clipboard_write_png = clipboard_write_png_x11,
    .monitors = monitors_x11,
    .export_handle = export_handle_x11,
    .redraw_wait_us = redraw_wait_us_x11
};
