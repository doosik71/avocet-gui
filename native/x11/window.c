#include "backend.h"
#include <X11/Xatom.h>
#include <X11/XKBlib.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>

struct x_window {
    struct ag_window *owner;
    struct x_window *next;
    Window handle;
    GC gc;
    XImage *image;
    int x, y;
    bool pressed[256];
};

static Display *display;
static int screen;
static Atom protocols, delete_window, net_name, utf8, net_state, net_fullscreen, motif_hints;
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
    motif_hints = XInternAtom(display, "_MOTIF_WM_HINTS", False);
    Bool supported = False;
    XkbSetDetectableAutoRepeat(display, True, &supported);
    detectable_repeat = supported;
    return true;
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
            hints.min_width = ag_pixels(w->min_width, 1);
            hints.min_height = ag_pixels(w->min_height, 1);
        }
        if (w->max_width) {
            hints.flags |= PMaxSize;
            hints.max_width = ag_pixels(w->max_width, 1);
            hints.max_height = ag_pixels(w->max_height, 1);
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
    int width = ag_pixels(w->width, 1), height = ag_pixels(w->height, 1);
    w->width = (float)width;
    w->height = (float)height;
    x->handle = XCreateSimpleWindow(display, RootWindow(display, screen), 0, 0, width, height, 0, 0,
                                    BlackPixel(display, screen));
    x->gc = XCreateGC(display, x->handle, 0, NULL);
    if (!x->gc || title_x11(w, title) < 0) {
        if (x->gc) XFreeGC(display, x->gc);
        XDestroyWindow(display, x->handle);
        free(x);
        return AG_UNAVAILABLE;
    }
    XSelectInput(display, x->handle, ExposureMask | StructureNotifyMask | FocusChangeMask |
                 EnterWindowMask | LeaveWindowMask | PointerMotionMask | ButtonPressMask |
                 ButtonReleaseMask | KeyPressMask | KeyReleaseMask);
    XSetWMProtocols(display, x->handle, &delete_window, 1);
    size_hints(w, width, height);
    if (!w->decorations) {
        unsigned long hints[] = { 2, 0, 0, 0, 0 }; /* MWM_HINTS_DECORATIONS */
        XChangeProperty(display, x->handle, motif_hints, motif_hints, 32, PropModeReplace,
                        (const unsigned char *)hints, 5);
    }
    if (w->fullscreen) {
        XChangeProperty(display, x->handle, net_state, XA_ATOM, 32, PropModeReplace,
                        (const unsigned char *)&net_fullscreen, 1);
    }
    x->next = windows;
    windows = x;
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
    XFreeGC(display, x->gc);
    if (x->handle) XDestroyWindow(display, x->handle);
    XFlush(display);
    free(x);
    return 0;
}

static int size_x11(struct ag_window *w, float width, float height)
{
    if (!state(w)->handle) return AG_CLOSED;
    int wp = ag_pixels(width, 1), hp = ag_pixels(height, 1);
    size_hints(w, wp, hp);
    XResizeWindow(display, state(w)->handle, wp, hp);
    XFlush(display);
    return 0;
}

static int position_x11(struct ag_window *w, float x, float y)
{
    if (!state(w)->handle) return AG_CLOSED;
    XMoveWindow(display, state(w)->handle, (int)x, (int)y);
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
        ag_emit(w, AG_REDRAW, 0, 0);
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

static void dispatch(XEvent *event)
{
    struct x_window *x = windows;
    while (x && x->handle != event->xany.window) x = x->next;
    if (!x) return;
    struct ag_window *w = x->owner;
    switch (event->type) {
    case ClientMessage:
        if (event->xclient.message_type == protocols && event->xclient.format == 32 &&
            (Atom)event->xclient.data.l[0] == delete_window) ag_emit(w, AG_CLOSE_REQUESTED, 0, 0);
        break;
    case DestroyNotify:
        x->handle = None;
        ag_emit(w, AG_CLOSE_REQUESTED, 0, 0);
        break;
    case ConfigureNotify: {
        float width = (float)event->xconfigure.width, height = (float)event->xconfigure.height;
        ag_resize(w, width, height);
        Window child;
        int px, py;
        if (XTranslateCoordinates(display, x->handle, RootWindow(display, screen), 0, 0, &px, &py, &child) &&
            (px != x->x || py != x->y)) {
            x->x = px;
            x->y = py;
            ag_emit(w, AG_MOVED, (float)px, (float)py);
        }
        break;
    }
    case Expose:
        if (event->xexpose.count == 0) {
            if (w->pixels) present_x11(w);
            else ag_emit(w, AG_REDRAW, 0, 0);
        }
        break;
    case FocusIn:
    case FocusOut:
        if (event->xfocus.mode == NotifyGrab || event->xfocus.mode == NotifyUngrab) break;
        if (event->type == FocusOut) memset(x->pressed, 0, sizeof x->pressed);
        ag_focus(w, event->type == FocusIn);
        break;
    case EnterNotify:
    case LeaveNotify:
        ag_input(w, AG_POINTER, event->type == EnterNotify ? AG_POINTER_ENTER : AG_POINTER_LEAVE,
                 0, mods(event->xcrossing.state), 0, (float)event->xcrossing.x, (float)event->xcrossing.y, 0, 0);
        break;
    case MotionNotify:
        ag_input(w, AG_POINTER, AG_POINTER_MOVE, 0, mods(event->xmotion.state), 0,
                 (float)event->xmotion.x, (float)event->xmotion.y, 0, 0);
        break;
    case ButtonPress:
    case ButtonRelease: {
        XButtonEvent *button = &event->xbutton;
        if (button->button >= 4 && button->button <= 7) {
            if (event->type == ButtonPress) {
                float dx = button->button == 6 ? -40 : button->button == 7 ? 40 : 0;
                float dy = button->button == 4 ? -40 : button->button == 5 ? 40 : 0;
                ag_input(w, AG_SCROLL, 0, 0, mods(button->state), 0, (float)button->x, (float)button->y, dx, dy);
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
                 code, mods(button->state), 0, (float)button->x, (float)button->y, 0, 0);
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
        x->pressed[raw] = down;
        break;
    }
    }
}

static int pump_x11(int64_t timeout)
{
    int64_t start = ag_linux_ms();
    for (;;) {
        while (XPending(display)) {
            XEvent event;
            XNextEvent(display, &event);
            dispatch(&event);
            if (ag_events_pending()) return 0;
        }
        int64_t remaining = timeout < 0 ? -1 : timeout - (ag_linux_ms() - start);
        if (timeout > 0 && remaining <= 0) return 0;
        struct pollfd fd = { .fd = ConnectionNumber(display), .events = POLLIN };
        int rc = poll(&fd, 1, remaining > INT_MAX ? INT_MAX : (int)remaining);
        if (rc < 0 && errno == EINTR) continue;
        if (rc < 0 || (fd.revents & (POLLERR | POLLHUP | POLLNVAL))) return AG_IO;
        if (rc == 0 && (timeout == 0 || remaining <= INT_MAX)) return 0;
    }
}

const struct ag_backend ag_x11 = {
    connect_x11, open_x11, close_x11, title_x11, size_x11, position_x11,
    fullscreen_x11, minimize_x11, show_x11, pump_x11, present_x11
};
