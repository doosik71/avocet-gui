#include "backend.h"
#include "render/renderer.h"
#include "fractional-scale-client-protocol.h"
#include "pointer-gestures-client-protocol.h"
#include "text-input-v3-client-protocol.h"
#include "viewporter-client-protocol.h"
#include "xdg-decoration-client-protocol.h"
#include "xdg-foreign-unstable-v2-client-protocol.h"
#include "xdg-output-unstable-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"
#ifdef AVOGUI_HAS_XDG_ACTIVATION
#include "xdg-activation-v1-client-protocol.h"
#endif
#ifdef AVOGUI_HAS_XDG_DIALOG
#include "xdg-dialog-v1-client-protocol.h"
#endif
#include <wayland-client.h>
#include <wayland-cursor.h>
#include <xkbcommon/xkbcommon.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

struct wayland_window;
struct shm_frame {
    struct shm_frame *next;
    struct wayland_window *window;
    struct wl_buffer *buffer;
};

struct wayland_window {
    struct ag_window *owner;
    struct wl_surface *surface;
    struct xdg_surface *shell_surface;
    struct xdg_toplevel *toplevel;
    struct zxdg_toplevel_decoration_v1 *decoration;
    struct wp_viewport *viewport;
    struct wp_fractional_scale_v1 *fractional;
    struct zxdg_exported_v2 *exported;
    char *exported_handle;
#ifdef AVOGUI_HAS_XDG_DIALOG
    struct xdg_dialog_v1 *dialog;
#endif
    struct shm_frame *frames;
    struct wl_callback *frame_cb;
    char *title;
    bool configured, fullscreen_active, maximized, activated, resizing, newly_activated, finished_resizing;
    bool pending_frame, has_pending_serial, frame_pending;
    uint32_t pending_serial;
    int pending_width, pending_height, committed_width, committed_height, frame_count;
    float preferred_width, preferred_height, committed_scale;
    int64_t frame_requested_us;
    unsigned fractional_scale;
    int32_t cursor, ime_x, ime_y, ime_width, ime_height;
};

struct output {
    struct output *next;
    struct wl_output *object;
    struct zxdg_output_v1 *xdg_output;
    uint32_t name;
    int scale;
    int32_t x, y, mode_w, mode_h, logical_x, logical_y, logical_w, logical_h, transform;
    bool has_logical_pos, has_logical_size;
    char *label;
    char *make;
    char *model;
};

struct surface_output {
    struct surface_output *next;
    struct wayland_window *window;
    struct output *output;
};

struct touch_point {
    struct touch_point *next;
    struct wayland_window *window;
    int32_t id;
    float x, y;
};

struct data_offer {
    struct data_offer *next;
    struct wl_data_offer *offer;
    bool has_utf8, has_utf8_string, has_text_plain, has_png, has_uri_list;
};

static struct wl_display *display;
static struct wl_registry *registry;
static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct xdg_wm_base *shell;
static struct zxdg_decoration_manager_v1 *decoration_manager;
static struct wp_fractional_scale_manager_v1 *scale_manager;
static struct wp_viewporter *viewporter;
static struct zxdg_output_manager_v1 *xdg_output_manager;
static uint32_t xdg_output_manager_name;
static struct zxdg_exporter_v2 *xdg_exporter;
static uint32_t xdg_exporter_name;
#ifdef AVOGUI_HAS_XDG_ACTIVATION
static struct xdg_activation_v1 *activation_manager;
static uint32_t activation_manager_name;
#endif
#ifdef AVOGUI_HAS_XDG_DIALOG
static struct xdg_wm_dialog_v1 *dialog_manager;
static uint32_t dialog_manager_name;
#endif
static struct wl_data_device_manager *data_device_manager;
static uint32_t data_device_manager_name;
static struct wl_data_device *data_device;
static struct data_offer *offers;
static struct data_offer *clipboard_offer;
static struct data_offer *dnd_offer;
static struct wayland_window *dnd_window;
static float dnd_x, dnd_y;
static struct wl_data_source *clipboard_source;
static uint8_t *owned_clipboard;
static size_t owned_clipboard_size;
static bool owned_clipboard_png;
static uint32_t last_serial;
static struct wl_seat *seat;
static uint32_t seat_name;
static struct wl_pointer *pointer;
static uint32_t pointer_serial;
static struct wl_cursor_theme *cursor_theme;
static struct wl_surface *cursor_surface;
static struct wl_keyboard *keyboard;
static struct wl_touch *touch;
static struct touch_point *touches;
static struct zwp_pointer_gestures_v1 *gesture_manager;
static uint32_t gesture_manager_name;
static struct zwp_pointer_gesture_pinch_v1 *pinch;
static struct wayland_window *pinch_window;
static float pinch_x, pinch_y, pinch_scale;
static struct zwp_text_input_manager_v3 *text_manager;
static uint32_t text_manager_name;
static struct zwp_text_input_v3 *text_input;
static struct wayland_window *ime_window;
static bool ime_enabled, ime_composing;
static char *pending_preedit, *pending_commit;
static int32_t preedit_start, preedit_end;
static bool ime_pending;
static struct xkb_context *xkb;
static struct xkb_state *key_state;
static struct wayland_window *mouse_window, *key_window;
static struct output *outputs;
static struct surface_output *memberships;
static float mouse_x, mouse_y, scroll[2];
static int steps[2], value120[2];
static int repeat_rate, repeat_delay;
static uint32_t repeat_key;
static int64_t repeat_at;
static int asynchronous_error;

static void before_present_wayland(struct ag_window *w);
static int present_wayland(struct ag_window *w);
static void cancel_touches(struct wayland_window *win);
static struct wayland_window *state(struct ag_window *w) { return w->platform; }

#ifdef AVOGUI_HAS_XDG_ACTIVATION
struct activation_req {
    int64_t target_id;
};

static void activation_token_done(void *data, struct xdg_activation_token_v1 *tok, const char *token)
{
    struct activation_req *req = data;
    if (activation_manager && token && *token) {
        struct ag_window *target = ag_find_window(req->target_id);
        if (target && target->platform && state(target)->surface) {
            xdg_activation_v1_activate(activation_manager, token, state(target)->surface);
            wl_display_flush(display);
        }
    }
    xdg_activation_token_v1_destroy(tok);
    free(req);
}

static const struct xdg_activation_token_v1_listener activation_token_listener = {
    .done = activation_token_done
};
#endif

static void raise_modal_child(struct wayland_window *parent_win, uint32_t serial)
{
    if (!parent_win || !parent_win->owner) return;
    struct ag_window *modal = ag_window_modal_child(parent_win->owner->id);
    if (!modal || !modal->platform) return;
    struct wayland_window *mwin = state(modal);
    if (!mwin->surface || !mwin->toplevel) return;
    if (parent_win->toplevel) {
        xdg_toplevel_set_parent(mwin->toplevel, parent_win->toplevel);
    }
#ifdef AVOGUI_HAS_XDG_ACTIVATION
    if (activation_manager && parent_win->surface) {
        struct xdg_activation_token_v1 *tok = xdg_activation_v1_get_activation_token(activation_manager);
        if (tok) {
            struct activation_req *req = calloc(1, sizeof *req);
            if (req) {
                req->target_id = modal->id;
                if (seat && serial) xdg_activation_token_v1_set_serial(tok, serial, seat);
                xdg_activation_token_v1_set_surface(tok, parent_win->surface);
                xdg_activation_token_v1_add_listener(tok, &activation_token_listener, req);
                xdg_activation_token_v1_commit(tok);
            } else {
                xdg_activation_token_v1_destroy(tok);
            }
        }
    }
#else
    (void)serial;
#endif
    wl_surface_damage_buffer(mwin->surface, 0, 0, INT32_MAX, INT32_MAX);
    wl_surface_commit(mwin->surface);
    wl_display_flush(display);
    ag_request_modal_attention(modal);
}

static void clear_ime_events(void)
{
    free(pending_preedit);
    free(pending_commit);
    pending_preedit = pending_commit = NULL;
    preedit_start = preedit_end = -1;
    ime_pending = false;
}

static void clear_ime(void)
{
    if (ime_composing && ime_window) ag_emit(ime_window->owner, AG_IME_CANCEL, 0, 0);
    ime_composing = false;
    clear_ime_events();
}

static void update_ime_area(void)
{
    if (!text_input || !ime_window) return;
    if (!ime_window->ime_width || !ime_window->ime_height) {
        if (ime_enabled) {
            zwp_text_input_v3_disable(text_input);
            zwp_text_input_v3_commit(text_input);
            clear_ime();
            ime_enabled = false;
        }
        return;
    }
    if (!ime_enabled) zwp_text_input_v3_enable(text_input);
    zwp_text_input_v3_set_cursor_rectangle(text_input, ime_window->ime_x, ime_window->ime_y,
                                          ime_window->ime_width, ime_window->ime_height);
    zwp_text_input_v3_commit(text_input);
    ime_enabled = true;
}

static int ime_area_wayland(struct ag_window *w, float x, float y, float width, float height)
{
    if (!text_input) return AG_UNSUPPORTED;
    struct wayland_window *win = state(w);
    int32_t iw = width > 0 ? ag_pixels(width, 1) : 0;
    int32_t ih = height > 0 ? ag_pixels(height, 1) : 0;
    if (win->ime_x == (int32_t)x && win->ime_y == (int32_t)y && win->ime_width == iw && win->ime_height == ih)
        return 0;
    win->ime_x = (int32_t)x;
    win->ime_y = (int32_t)y;
    win->ime_width = iw;
    win->ime_height = ih;
    if (win == ime_window) update_ime_area();
    return 0;
}

static void ime_enter(void *data, struct zwp_text_input_v3 *input, struct wl_surface *surface)
{
    (void)data; (void)input;
    clear_ime();
    ime_enabled = false;
    ime_window = surface ? wl_surface_get_user_data(surface) : NULL;
    update_ime_area();
}

static void ime_leave(void *data, struct zwp_text_input_v3 *input, struct wl_surface *surface)
{
    (void)data; (void)input;
    if (!ime_window || ime_window->surface != surface) return;
    clear_ime();
    ime_window = NULL;
    ime_enabled = false;
}

static void ime_preedit(void *data, struct zwp_text_input_v3 *input, const char *text, int32_t begin, int32_t end)
{
    (void)data; (void)input;
    free(pending_preedit);
    pending_preedit = text && *text ? strdup(text) : NULL;
    preedit_start = begin;
    preedit_end = end;
    ime_pending = true;
}

static void ime_commit(void *data, struct zwp_text_input_v3 *input, const char *text)
{
    (void)data; (void)input;
    free(pending_commit);
    pending_commit = text && *text ? strdup(text) : NULL;
    ime_pending = true;
}

static void ime_delete(void *data, struct zwp_text_input_v3 *input, uint32_t before, uint32_t after)
{
    (void)data; (void)input; (void)before; (void)after;
    /* Surrounding text is not advertised by this client. */
}

static void ime_done(void *data, struct zwp_text_input_v3 *input, uint32_t serial)
{
    (void)data; (void)input; (void)serial;
    if (ime_enabled && ime_window && ime_pending) {
        struct ag_window *owner = ime_window->owner;
        if (pending_commit) {
            ag_payload((struct ag_event){ .window = owner->id, .kind = AG_IME_COMMIT }, pending_commit, strlen(pending_commit));
            ime_composing = false;
        }
        if (pending_preedit) {
            if (!ime_composing) ag_emit(owner, AG_IME_START, 0, 0);
            ag_payload((struct ag_event){ .window = owner->id, .kind = AG_IME_UPDATE, .action = preedit_start,
                         .code = preedit_end }, pending_preedit, strlen(pending_preedit));
            ime_composing = true;
        } else if (ime_composing) {
            ag_emit(owner, AG_IME_CANCEL, 0, 0);
            ime_composing = false;
        }
    }
    clear_ime_events();
}

static const struct zwp_text_input_v3_listener ime_listener = {
    .enter = ime_enter, .leave = ime_leave, .preedit_string = ime_preedit,
    .commit_string = ime_commit, .delete_surrounding_text = ime_delete, .done = ime_done
};

static void connect_ime(void)
{
    if (!text_manager || !seat || text_input) return;
    text_input = zwp_text_input_manager_v3_get_text_input(text_manager, seat);
    if (text_input) zwp_text_input_v3_add_listener(text_input, &ime_listener, NULL);
}

static void disconnect_ime(void)
{
    if (!text_input) return;
    clear_ime();
    zwp_text_input_v3_destroy(text_input);
    text_input = NULL;
    ime_window = NULL;
    ime_enabled = false;
}

static void destroy_offer(struct data_offer *item)
{
    if (!item) return;
    struct data_offer **link = &offers;
    while (*link) {
        if (*link == item) {
            *link = item->next;
            break;
        }
        link = &(*link)->next;
    }
    if (clipboard_offer == item) clipboard_offer = NULL;
    if (dnd_offer == item) dnd_offer = NULL;
    if (item->offer) wl_data_offer_destroy(item->offer);
    free(item);
}

static struct data_offer *find_offer(struct wl_data_offer *offer)
{
    for (struct data_offer *item = offers; item; item = item->next) {
        if (item->offer == offer) return item;
    }
    return NULL;
}

static void clear_owned_clipboard(void)
{
    if (clipboard_source) {
        wl_data_source_destroy(clipboard_source);
        clipboard_source = NULL;
    }
    free(owned_clipboard);
    owned_clipboard = NULL;
    owned_clipboard_size = 0;
    owned_clipboard_png = false;
}

static void offer_mime(void *data, struct wl_data_offer *offer, const char *mime_type)
{
    (void)offer;
    struct data_offer *item = data;
    if (!mime_type) return;
    if (strcmp(mime_type, "text/plain;charset=utf-8") == 0) item->has_utf8 = true;
    else if (strcmp(mime_type, "UTF8_STRING") == 0) item->has_utf8_string = true;
    else if (strcmp(mime_type, "text/plain") == 0) item->has_text_plain = true;
    else if (strcmp(mime_type, "image/png") == 0) item->has_png = true;
    else if (strcmp(mime_type, "text/uri-list") == 0) item->has_uri_list = true;
}

static void offer_source_actions(void *data, struct wl_data_offer *offer, uint32_t actions)
{ (void)data; (void)offer; (void)actions; }

static void offer_action(void *data, struct wl_data_offer *offer, uint32_t action)
{ (void)data; (void)offer; (void)action; }

static const struct wl_data_offer_listener data_offer_listener = {
    .offer = offer_mime, .source_actions = offer_source_actions, .action = offer_action
};

static int read_offer_data(struct wl_data_offer *offer, const char *mime, uint8_t **out_data, size_t *out_size)
{
    *out_data = NULL;
    *out_size = 0;
    int fds[2];
    if (pipe(fds) != 0) return AG_IO;
    fcntl(fds[0], F_SETFD, FD_CLOEXEC);
    fcntl(fds[1], F_SETFD, FD_CLOEXEC);
    int flags = fcntl(fds[0], F_GETFL, 0);
    if (flags >= 0) fcntl(fds[0], F_SETFL, flags | O_NONBLOCK);
    wl_data_offer_receive(offer, mime, fds[1]);
    close(fds[1]);
    if (wl_display_flush(display) < 0 && errno != EAGAIN) {
        close(fds[0]);
        return AG_IO;
    }
    uint8_t *buffer = NULL;
    size_t size = 0, capacity = 0;
    const size_t limit = 64u * 1024u * 1024u;
    int64_t deadline = ag_linux_ms() + 1000;
    int rc = 0;
    for (;;) {
        int64_t remaining = deadline - ag_linux_ms();
        if (remaining <= 0) { rc = AG_IO; break; }
        struct pollfd pfds[2] = {
            { .fd = fds[0], .events = POLLIN },
            { .fd = wl_display_get_fd(display), .events = POLLIN }
        };
        int ready = poll(pfds, 2, (int)remaining);
        if (ready < 0 && errno == EINTR) continue;
        if (ready <= 0) { rc = AG_IO; break; }
        if (pfds[1].revents & POLLIN) {
            if (wl_display_dispatch(display) < 0) { rc = AG_IO; break; }
        }
        if (pfds[0].revents & (POLLIN | POLLHUP)) {
            uint8_t chunk[4096];
            ssize_t got = read(fds[0], chunk, sizeof chunk);
            if (got > 0) {
                if ((size_t)got > limit - size) { rc = AG_IO; break; }
                if (size + (size_t)got + 1 > capacity) {
                    size_t next = capacity ? capacity * 2 : 4096;
                    while (next < size + (size_t)got + 1) next *= 2;
                    uint8_t *grown = realloc(buffer, next);
                    if (!grown) { rc = AG_IO; break; }
                    buffer = grown;
                    capacity = next;
                }
                memcpy(buffer + size, chunk, (size_t)got);
                size += (size_t)got;
            } else if (got == 0) {
                break;
            } else if (errno != EAGAIN && errno != EINTR) {
                rc = AG_IO;
                break;
            }
        } else if (pfds[0].revents & (POLLERR | POLLNVAL)) {
            rc = AG_IO;
            break;
        }
    }
    close(fds[0]);
    if (rc < 0) {
        free(buffer);
        return rc;
    }
    if (!buffer) {
        buffer = malloc(1);
        if (!buffer) return AG_IO;
    }
    buffer[size] = '\0';
    *out_data = buffer;
    *out_size = size;
    return 0;
}

static void data_device_offer(void *data, struct wl_data_device *device, struct wl_data_offer *id)
{
    (void)data; (void)device;
    if (!id) return;
    struct data_offer *item = calloc(1, sizeof *item);
    if (!item) {
        wl_data_offer_destroy(id);
        return;
    }
    item->offer = id;
    item->next = offers;
    offers = item;
    wl_data_offer_add_listener(id, &data_offer_listener, item);
}

static void data_device_enter(void *data, struct wl_data_device *device, uint32_t serial,
                              struct wl_surface *surface, wl_fixed_t x, wl_fixed_t y,
                              struct wl_data_offer *id)
{
    (void)data; (void)device;
    if (dnd_offer) destroy_offer(dnd_offer);
    dnd_window = surface ? wl_surface_get_user_data(surface) : NULL;
    dnd_x = (float)wl_fixed_to_double(x);
    dnd_y = (float)wl_fixed_to_double(y);
    dnd_offer = id ? find_offer(id) : NULL;
    if (!dnd_offer) return;
    if (dnd_window && dnd_offer->has_uri_list) {
        wl_data_offer_accept(id, serial, "text/uri-list");
        if (wl_data_offer_get_version(id) >= WL_DATA_OFFER_SET_ACTIONS_SINCE_VERSION) {
            wl_data_offer_set_actions(id, WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY,
                                      WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY);
        }
    } else {
        wl_data_offer_accept(id, serial, NULL);
    }
}

static void data_device_leave(void *data, struct wl_data_device *device)
{
    (void)data; (void)device;
    if (dnd_offer) destroy_offer(dnd_offer);
    dnd_window = NULL;
}

static void data_device_motion(void *data, struct wl_data_device *device, uint32_t time,
                               wl_fixed_t x, wl_fixed_t y)
{
    (void)data; (void)device; (void)time;
    dnd_x = (float)wl_fixed_to_double(x);
    dnd_y = (float)wl_fixed_to_double(y);
}

static void data_device_drop(void *data, struct wl_data_device *device)
{
    (void)data; (void)device;
    if (dnd_offer && dnd_window && dnd_offer->has_uri_list) {
        uint8_t *bytes = NULL;
        size_t length = 0;
        if (read_offer_data(dnd_offer->offer, "text/uri-list", &bytes, &length) == 0 && bytes) {
            ag_linux_emit_uri_list(dnd_window->owner, dnd_x, dnd_y, (const char *)bytes, length);
            free(bytes);
        }
        if (wl_data_offer_get_version(dnd_offer->offer) >= WL_DATA_OFFER_FINISH_SINCE_VERSION)
            wl_data_offer_finish(dnd_offer->offer);
    }
    if (dnd_offer) destroy_offer(dnd_offer);
    dnd_window = NULL;
}

static void data_device_selection(void *data, struct wl_data_device *device, struct wl_data_offer *id)
{
    (void)data; (void)device;
    if (clipboard_offer && clipboard_offer->offer != id) destroy_offer(clipboard_offer);
    clipboard_offer = id ? find_offer(id) : NULL;
}

static const struct wl_data_device_listener data_device_listener = {
    .data_offer = data_device_offer, .enter = data_device_enter, .leave = data_device_leave,
    .motion = data_device_motion, .drop = data_device_drop, .selection = data_device_selection
};

static void source_target(void *data, struct wl_data_source *source, const char *mime_type)
{ (void)data; (void)source; (void)mime_type; }

static void source_send(void *data, struct wl_data_source *source, const char *mime_type, int32_t fd)
{
    (void)data;
    if (source == clipboard_source && owned_clipboard && mime_type) {
        bool ok = owned_clipboard_png
            ? strcmp(mime_type, "image/png") == 0
            : (strcmp(mime_type, "text/plain;charset=utf-8") == 0 ||
               strcmp(mime_type, "UTF8_STRING") == 0 ||
               strcmp(mime_type, "text/plain") == 0);
        if (ok) {
            size_t written = 0;
            while (written < owned_clipboard_size) {
                struct pollfd pfd = { .fd = fd, .events = POLLOUT };
                int rc = poll(&pfd, 1, 1000);
                if (rc <= 0 || (pfd.revents & (POLLERR | POLLHUP | POLLNVAL))) break;
                ssize_t n = write(fd, owned_clipboard + written, owned_clipboard_size - written);
                if (n <= 0) {
                    if (n < 0 && errno == EINTR) continue;
                    break;
                }
                written += (size_t)n;
            }
        }
    }
    close(fd);
}

static void source_cancelled(void *data, struct wl_data_source *source)
{
    (void)data;
    if (source == clipboard_source) clear_owned_clipboard();
    else wl_data_source_destroy(source);
}

static void source_dnd_drop_performed(void *data, struct wl_data_source *source) { (void)data; (void)source; }
static void source_dnd_finished(void *data, struct wl_data_source *source) { (void)data; (void)source; }
static void source_action(void *data, struct wl_data_source *source, uint32_t action)
{ (void)data; (void)source; (void)action; }

static const struct wl_data_source_listener data_source_listener = {
    .target = source_target, .send = source_send, .cancelled = source_cancelled,
    .dnd_drop_performed = source_dnd_drop_performed, .dnd_finished = source_dnd_finished,
    .action = source_action
};

static void connect_data_device(void)
{
    if (!data_device_manager || !seat || data_device) return;
    data_device = wl_data_device_manager_get_data_device(data_device_manager, seat);
    if (data_device) wl_data_device_add_listener(data_device, &data_device_listener, NULL);
}

static void disconnect_data_device(void)
{
    clear_owned_clipboard();
    while (offers) destroy_offer(offers);
    dnd_window = NULL;
    if (!data_device) return;
    if (wl_data_device_get_version(data_device) >= WL_DATA_DEVICE_RELEASE_SINCE_VERSION)
        wl_data_device_release(data_device);
    else wl_data_device_destroy(data_device);
    data_device = NULL;
}

static int clipboard_read_text_wayland(char **text_out)
{
    if (!data_device) return AG_UNSUPPORTED;
    wl_display_roundtrip(display);
    if (clipboard_source && owned_clipboard) {
        if (owned_clipboard_png) return 0;
        char *copy = malloc(owned_clipboard_size + 1);
        if (!copy) return AG_IO;
        memcpy(copy, owned_clipboard, owned_clipboard_size);
        copy[owned_clipboard_size] = '\0';
        *text_out = copy;
        return 1;
    }
    if (!clipboard_offer) return 0;
    const char *mime = clipboard_offer->has_utf8 ? "text/plain;charset=utf-8"
                     : clipboard_offer->has_utf8_string ? "UTF8_STRING"
                     : clipboard_offer->has_text_plain ? "text/plain" : NULL;
    if (!mime) return 0;
    uint8_t *bytes = NULL;
    size_t length = 0;
    int rc = read_offer_data(clipboard_offer->offer, mime, &bytes, &length);
    if (rc < 0) return rc;
    *text_out = (char *)bytes;
    return 1;
}

static int clipboard_write_text_wayland(const char *text)
{
    if (!data_device || !data_device_manager) return AG_UNSUPPORTED;
    size_t length = strlen(text);
    uint8_t *copy = malloc(length + 1);
    if (!copy) return AG_IO;
    memcpy(copy, text, length + 1);
    struct wl_data_source *source = wl_data_device_manager_create_data_source(data_device_manager);
    if (!source) {
        free(copy);
        return AG_UNAVAILABLE;
    }
    clear_owned_clipboard();
    owned_clipboard = copy;
    owned_clipboard_size = length;
    owned_clipboard_png = false;
    clipboard_source = source;
    wl_data_source_add_listener(source, &data_source_listener, NULL);
    wl_data_source_offer(source, "text/plain;charset=utf-8");
    wl_data_source_offer(source, "UTF8_STRING");
    wl_data_source_offer(source, "text/plain");
    wl_data_device_set_selection(data_device, source, last_serial);
    return wl_display_flush(display) < 0 && errno != EAGAIN ? AG_IO : 0;
}

static int clipboard_read_png_wayland(uint8_t **png_out, size_t *size_out)
{
    if (!data_device) return AG_UNSUPPORTED;
    wl_display_roundtrip(display);
    if (clipboard_source && owned_clipboard) {
        if (!owned_clipboard_png) return 0;
        uint8_t *copy = malloc(owned_clipboard_size);
        if (!copy) return AG_IO;
        memcpy(copy, owned_clipboard, owned_clipboard_size);
        *png_out = copy;
        *size_out = owned_clipboard_size;
        return 1;
    }
    if (!clipboard_offer || !clipboard_offer->has_png) return 0;
    int rc = read_offer_data(clipboard_offer->offer, "image/png", png_out, size_out);
    return rc < 0 ? rc : 1;
}

static int clipboard_write_png_wayland(const uint8_t *png, size_t size)
{
    if (!data_device || !data_device_manager) return AG_UNSUPPORTED;
    uint8_t *copy = malloc(size);
    if (!copy) return AG_IO;
    memcpy(copy, png, size);
    struct wl_data_source *source = wl_data_device_manager_create_data_source(data_device_manager);
    if (!source) {
        free(copy);
        return AG_UNAVAILABLE;
    }
    clear_owned_clipboard();
    owned_clipboard = copy;
    owned_clipboard_size = size;
    owned_clipboard_png = true;
    clipboard_source = source;
    wl_data_source_add_listener(source, &data_source_listener, NULL);
    wl_data_source_offer(source, "image/png");
    wl_data_device_set_selection(data_device, source, last_serial);
    return wl_display_flush(display) < 0 && errno != EAGAIN ? AG_IO : 0;
}

static void release_frame(struct shm_frame *frame)
{
    struct wayland_window *win = frame->window;
    struct shm_frame **link = &win->frames;
    while (*link != frame) link = &(*link)->next;
    *link = frame->next;
    wl_buffer_destroy(frame->buffer);
    free(frame);
    --win->frame_count;
}

static void buffer_release(void *data, struct wl_buffer *buffer)
{
    (void)buffer;
    struct shm_frame *frame = data;
    struct wayland_window *win = frame->window;
    release_frame(frame);
    if (win->pending_frame) {
        int rc = present_wayland(win->owner);
        if (rc < 0) asynchronous_error = rc;
    }
}

static const struct wl_buffer_listener buffer_listener = { .release = buffer_release };

static int shm_file(size_t bytes)
{
    const char *runtime = getenv("XDG_RUNTIME_DIR");
    if (!runtime || !*runtime) runtime = "/tmp";
    char path[4096];
    int count = snprintf(path, sizeof path, "%s/avogui-shm-XXXXXX", runtime);
    if (count < 0 || (size_t)count >= sizeof path) return -1;
    int fd = mkstemp(path);
    if (fd < 0) return -1;
    unlink(path);
    if (fcntl(fd, F_SETFD, FD_CLOEXEC) < 0 || posix_fallocate(fd, 0, (off_t)bytes) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static void clear_frame_callback(struct wayland_window *win)
{
    if (!win) return;
    if (win->frame_cb) {
        wl_callback_destroy(win->frame_cb);
        win->frame_cb = NULL;
    }
    win->frame_pending = false;
    win->frame_requested_us = 0;
}

static void frame_done(void *data, struct wl_callback *cb, uint32_t time)
{
    (void)time;
    struct wayland_window *win = data;
    if (win->frame_cb == cb) win->frame_cb = NULL;
    wl_callback_destroy(cb);
    win->frame_pending = false;
    win->frame_requested_us = 0;
}

static const struct wl_callback_listener frame_callback_listener = { .done = frame_done };

static int64_t redraw_wait_us_wayland(struct ag_window *w, int64_t now_us)
{
    struct wayland_window *win = state(w);
    if (!win || !w->presented_once || w->gpu_presented || w->bypass_pacing || !win->frame_pending) return 0;
    /* Watchdog safeguard: if compositor pauses wl_surface.frame (minimized/occluded), recover cleanly. */
    const int64_t watchdog_us = 250000;
    int64_t waited = now_us - win->frame_requested_us;
    if (waited < 0 || waited >= watchdog_us) {
        clear_frame_callback(win);
        return 0;
    }
    return watchdog_us - waited;
}

static int present_wayland(struct ag_window *w)
{
    struct wayland_window *win = state(w);
    if (!win->configured || win->frame_count >= 3) {
        win->pending_frame = true;
        return 0;
    }
    int width = w->pixel_width, height = w->pixel_height;
    win->pending_frame = false;
    if (width != ag_pixels(w->width, w->scale) || height != ag_pixels(w->height, w->scale)) return 0;
    size_t bytes = (size_t)width * height * 4;
    if (bytes == 0 || bytes > INT32_MAX) return AG_RENDER;
    struct shm_frame *frame = calloc(1, sizeof *frame);
    if (!frame) return AG_RENDER;
    int fd = shm_file(bytes);
    if (fd < 0) {
        free(frame);
        return AG_RENDER;
    }
    void *range = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    struct wl_shm_pool *pool = NULL;
    if (range != MAP_FAILED) {
        memcpy(range, w->pixels, bytes);
        munmap(range, bytes);
        pool = wl_shm_create_pool(shm, fd, (int32_t)bytes);
    }
    close(fd);
    if (pool) {
        frame->buffer = wl_shm_pool_create_buffer(pool, 0, width, height, width * 4, WL_SHM_FORMAT_XRGB8888);
        wl_shm_pool_destroy(pool);
    }
    if (!frame->buffer) {
        free(frame);
        return AG_RENDER;
    }
    frame->next = win->frames;
    frame->window = win;
    win->frames = frame;
    ++win->frame_count;
    wl_buffer_add_listener(frame->buffer, &buffer_listener, frame);

    before_present_wayland(w);
    wl_surface_attach(win->surface, frame->buffer, 0, 0);
    wl_surface_damage_buffer(win->surface, 0, 0, width, height);
    /* Request wl_surface.frame strictly before commit to pace CPU SHM frames to compositor VSync. */
    if (!win->frame_cb) {
        win->frame_cb = wl_surface_frame(win->surface);
        if (win->frame_cb) {
            wl_callback_add_listener(win->frame_cb, &frame_callback_listener, win);
            win->frame_pending = true;
            win->frame_requested_us = ag_monotonic_us();
        }
    }
    wl_surface_commit(win->surface);
    return wl_display_flush(display) < 0 && errno != EAGAIN ? AG_IO : 0;
}

static void apply_surface_scale(struct wayland_window *win)
{
    if (!win || !win->surface || !win->owner) return;
    struct ag_window *w = win->owner;
    int logical_width = ag_pixels(w->width, 1), logical_height = ag_pixels(w->height, 1);
    if (win->viewport) {
        wp_viewport_set_destination(win->viewport, logical_width, logical_height);
    } else {
        int iscale = (int)(w->scale + 0.5f);
        if (iscale < 1) iscale = 1;
        wl_surface_set_buffer_scale(win->surface, iscale);
    }
}

static void before_present_wayland(struct ag_window *w)
{
    struct wayland_window *win = state(w);
    if (!win || !win->surface || !win->shell_surface || !win->configured) return;
    if (win->has_pending_serial) {
        xdg_surface_ack_configure(win->shell_surface, win->pending_serial);
        win->has_pending_serial = false;
    }
    int logical_width = ag_pixels(w->width, 1), logical_height = ag_pixels(w->height, 1);
    if (win->committed_width != logical_width || win->committed_height != logical_height ||
        win->committed_scale != w->scale) {
        xdg_surface_set_window_geometry(win->shell_surface, 0, 0, logical_width, logical_height);
        apply_surface_scale(win);
        win->committed_width = logical_width;
        win->committed_height = logical_height;
        win->committed_scale = w->scale;
    }
}

static void update_scale(struct wayland_window *win)
{
    if (win->fractional_scale) {
        ag_scale(win->owner, win->fractional_scale / 120.0f);
        apply_surface_scale(win);
        return;
    }
    int scale = 1;
    for (struct surface_output *m = memberships; m; m = m->next) {
        if (m->window == win && m->output->scale > scale) scale = m->output->scale;
    }
    ag_scale(win->owner, (float)scale);
    apply_surface_scale(win);
}

static void surface_enter(void *data, struct wl_surface *surface, struct wl_output *object)
{
    (void)surface;
    struct output *output = outputs;
    while (output && output->object != object) output = output->next;
    if (!output) return;
    for (struct surface_output *m = memberships; m; m = m->next) {
        if (m->window == data && m->output == output) return;
    }
    struct surface_output *member = malloc(sizeof *member);
    if (!member) return;
    *member = (struct surface_output){ memberships, data, output };
    memberships = member;
    update_scale(data);
}

static void surface_leave(void *data, struct wl_surface *surface, struct wl_output *object)
{
    (void)surface;
    struct surface_output **link = &memberships;
    while (*link) {
        struct surface_output *member = *link;
        if (member->window == data && member->output->object == object) {
            *link = member->next;
            free(member);
            break;
        }
        link = &member->next;
    }
    update_scale(data);
}

static const struct wl_surface_listener surface_listener = { .enter = surface_enter, .leave = surface_leave };

static void fractional_scale(void *data, struct wp_fractional_scale_v1 *object, uint32_t scale)
{
    (void)object;
    struct wayland_window *win = data;
    win->fractional_scale = scale;
    update_scale(win);
}

static const struct wp_fractional_scale_v1_listener fractional_listener = { .preferred_scale = fractional_scale };

static void decoration_configure(void *data, struct zxdg_toplevel_decoration_v1 *object, uint32_t mode)
{
    (void)data; (void)object; (void)mode;
}

static const struct zxdg_toplevel_decoration_v1_listener decoration_listener = { .configure = decoration_configure };

static void configure_surface(void *data, struct xdg_surface *surface, uint32_t serial)
{
    struct wayland_window *win = data;
    struct ag_window *w = win->owner;
    float width = win->pending_width > 0 ? (float)win->pending_width : win->preferred_width;
    float height = win->pending_height > 0 ? (float)win->pending_height : win->preferred_height;
    bool first = !win->configured;
    bool size_changed = (width != w->width || height != w->height);
    win->configured = true;
    w->unconfigured = false;
    ag_resize(w, width, height);
    if (first || !size_changed) {
        /* Ack initial map and non-resize state changes immediately; defer resize ack/geometry
         * until before_present_wayland so the compositor applies them atomically with the new buffer. */
        xdg_surface_ack_configure(surface, serial);
        win->has_pending_serial = false;
        int logical_width = ag_pixels(w->width, 1), logical_height = ag_pixels(w->height, 1);
        xdg_surface_set_window_geometry(win->shell_surface, 0, 0, logical_width, logical_height);
        apply_surface_scale(win);
        win->committed_width = logical_width;
        win->committed_height = logical_height;
        win->committed_scale = w->scale;
    } else {
        win->pending_serial = serial;
        win->has_pending_serial = true;
    }
    if (first || win->newly_activated || win->finished_resizing || (size_changed && !win->resizing)) {
        /* First frame and non-drag configure transitions render immediately without stalling on an old callback. */
        clear_frame_callback(win);
        w->bypass_pacing = true;
    }
    win->newly_activated = false;
    win->finished_resizing = false;
    if (first) ag_window_damage_all(w);
    if (win->pending_frame) {
        int rc = present_wayland(w);
        if (rc < 0) asynchronous_error = rc;
    }
}

static const struct xdg_surface_listener xdg_surface_listener = { .configure = configure_surface };

static void configure_toplevel(void *data, struct xdg_toplevel *toplevel, int32_t width, int32_t height, struct wl_array *states)
{
    (void)toplevel;
    struct wayland_window *win = data;
    win->pending_width = width;
    win->pending_height = height;
    win->fullscreen_active = false;
    win->maximized = false;
    bool was_activated = win->activated;
    bool was_resizing = win->resizing;
    win->activated = false;
    win->resizing = false;
    uint32_t *flag;
    wl_array_for_each(flag, states) {
        if (*flag == XDG_TOPLEVEL_STATE_FULLSCREEN) win->fullscreen_active = true;
        if (*flag == XDG_TOPLEVEL_STATE_MAXIMIZED) win->maximized = true;
        if (*flag == XDG_TOPLEVEL_STATE_ACTIVATED) win->activated = true;
        if (*flag == XDG_TOPLEVEL_STATE_RESIZING) win->resizing = true;
    }
    win->newly_activated = (win->activated && !was_activated);
    win->finished_resizing = (was_resizing && !win->resizing);
    if (win->activated && !was_activated && ag_window_has_modal_child(win->owner->id)) {
        raise_modal_child(win, last_serial);
    }
    if (!win->owner->fullscreen && !win->fullscreen_active && !win->maximized) {
        if (width > 0) win->preferred_width = (float)width;
        if (height > 0) win->preferred_height = (float)height;
    }
}

static void close_toplevel(void *data, struct xdg_toplevel *toplevel)
{
    (void)toplevel;
    struct wayland_window *win = data;
    ag_emit(win->owner, AG_CLOSE_REQUESTED, 0, 0);
}

static const struct xdg_toplevel_listener toplevel_listener = { .configure = configure_toplevel, .close = close_toplevel };

static void size_hints(struct wayland_window *win)
{
    struct ag_window *w = win->owner;
    if (!w->resizable) {
        int width = ag_pixels(win->preferred_width, 1), height = ag_pixels(win->preferred_height, 1);
        xdg_toplevel_set_min_size(win->toplevel, width, height);
        xdg_toplevel_set_max_size(win->toplevel, width, height);
        return;
    }
    xdg_toplevel_set_min_size(win->toplevel, w->min_width ? ag_pixels(w->min_width, 1) : 0,
                               w->min_height ? ag_pixels(w->min_height, 1) : 0);
    xdg_toplevel_set_max_size(win->toplevel, w->max_width ? ag_pixels(w->max_width, 1) : 0,
                               w->max_height ? ag_pixels(w->max_height, 1) : 0);
}

static void clear_scroll(void)
{
    scroll[0] = scroll[1] = 0;
    steps[0] = steps[1] = 0;
    value120[0] = value120[1] = 0;
}

static void unmap(struct wayland_window *win)
{
    cancel_touches(win);
    if (dnd_window == win) dnd_window = NULL;
    if (pinch_window == win) pinch_window = NULL;
    if (ime_window == win) {
        win->ime_width = win->ime_height = 0;
        update_ime_area();
        ime_window = NULL;
    }
    if (mouse_window == win) {
        mouse_window = NULL;
        clear_scroll();
    }
    if (key_window == win) {
        key_window = NULL;
        repeat_at = 0;
    }
    struct surface_output **link = &memberships;
    while (*link) {
        struct surface_output *member = *link;
        if (member->window == win) {
            *link = member->next;
            free(member);
        } else {
            link = &member->next;
        }
    }
    while (win->frames) release_frame(win->frames);
    clear_frame_callback(win);
    ag_renderer_destroy_window(win->owner->id);
    win->owner->native_handle = 0;
    win->owner->gpu_presented = false;
    win->owner->unconfigured = false;
    if (win->decoration) zxdg_toplevel_decoration_v1_destroy(win->decoration);
#ifdef AVOGUI_HAS_XDG_DIALOG
    if (win->dialog) xdg_dialog_v1_destroy(win->dialog);
    win->dialog = NULL;
#endif
    if (win->exported) zxdg_exported_v2_destroy(win->exported);
    free(win->exported_handle);
    win->exported = NULL;
    win->exported_handle = NULL;
    if (win->fractional) wp_fractional_scale_v1_destroy(win->fractional);
    if (win->viewport) wp_viewport_destroy(win->viewport);
    if (win->toplevel) xdg_toplevel_destroy(win->toplevel);
    if (win->shell_surface) xdg_surface_destroy(win->shell_surface);
    if (win->surface) wl_surface_destroy(win->surface);
    win->surface = NULL;
    win->shell_surface = NULL;
    win->toplevel = NULL;
    win->decoration = NULL;
    win->fractional = NULL;
    win->viewport = NULL;
    win->pending_width = win->pending_height = 0;
    win->committed_width = win->committed_height = 0;
    win->committed_scale = 0.0f;
    win->pending_serial = 0;
    win->fractional_scale = 0;
    win->configured = win->fullscreen_active = win->maximized = win->activated = win->resizing = false;
    win->newly_activated = win->finished_resizing = win->pending_frame = win->has_pending_serial = false;
}

static int map_window(struct wayland_window *win)
{
    win->surface = wl_compositor_create_surface(compositor);
    if (!win->surface) goto failed;
    win->owner->native_display = display;
    win->owner->native_handle = (uintptr_t)win->surface;
    win->owner->surface_kind = 2;
    win->owner->unconfigured = true;
    wl_surface_add_listener(win->surface, &surface_listener, win);
    win->shell_surface = xdg_wm_base_get_xdg_surface(shell, win->surface);
    if (!win->shell_surface) goto failed;
    xdg_surface_add_listener(win->shell_surface, &xdg_surface_listener, win);
    win->toplevel = xdg_surface_get_toplevel(win->shell_surface);
    if (!win->toplevel) goto failed;
    xdg_toplevel_add_listener(win->toplevel, &toplevel_listener, win);
    xdg_toplevel_set_title(win->toplevel, win->title);
    xdg_toplevel_set_app_id(win->toplevel, "avocet-gui");
    if (win->owner->parent_id > 0) {
        struct ag_window *parent = ag_find_window(win->owner->parent_id);
        if (parent && parent->platform) {
            struct wayland_window *pwin = state(parent);
            if (pwin->toplevel) xdg_toplevel_set_parent(win->toplevel, pwin->toplevel);
        }
    }
#ifdef AVOGUI_HAS_XDG_DIALOG
    if (win->owner->modal && dialog_manager) {
        win->dialog = xdg_wm_dialog_v1_get_xdg_dialog(dialog_manager, win->toplevel);
        if (win->dialog) xdg_dialog_v1_set_modal(win->dialog);
    }
#endif
    size_hints(win);
    if (win->owner->fullscreen) xdg_toplevel_set_fullscreen(win->toplevel, NULL);
    if (decoration_manager) {
        win->decoration = zxdg_decoration_manager_v1_get_toplevel_decoration(decoration_manager, win->toplevel);
        if (!win->decoration) goto failed;
        zxdg_toplevel_decoration_v1_add_listener(win->decoration, &decoration_listener, win);
        zxdg_toplevel_decoration_v1_set_mode(win->decoration, win->owner->decorations ?
            ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE : ZXDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE);
    }
    if (scale_manager && viewporter) {
        win->viewport = wp_viewporter_get_viewport(viewporter, win->surface);
        win->fractional = wp_fractional_scale_manager_v1_get_fractional_scale(scale_manager, win->surface);
        if (!win->viewport || !win->fractional) goto failed;
        wp_fractional_scale_v1_add_listener(win->fractional, &fractional_listener, win);
    }
    wl_surface_commit(win->surface);
    if (wl_display_flush(display) < 0 && errno != EAGAIN) goto failed;
    return 0;

failed:
    unmap(win);
    return AG_UNAVAILABLE;
}

static int open_wayland(struct ag_window *w, const char *title)
{
    struct wayland_window *win = calloc(1, sizeof *win);
    if (!win) return AG_UNAVAILABLE;
    win->title = strdup(title);
    if (!win->title) {
        free(win);
        return AG_UNAVAILABLE;
    }
    w->platform = win;
    win->owner = w;
    w->width = win->preferred_width = (float)ag_pixels(w->width, 1);
    w->height = win->preferred_height = (float)ag_pixels(w->height, 1);
    int rc = w->visible ? map_window(win) : 0;
    if (rc < 0) {
        free(win->title);
        free(win);
    }
    return rc;
}

static int close_wayland(struct ag_window *w)
{
    struct wayland_window *win = state(w);
    unmap(win);
    wl_display_flush(display);
    free(win->title);
    free(win);
    return 0;
}

static int title_wayland(struct ag_window *w, const char *title)
{
    struct wayland_window *win = state(w);
    char *name = strdup(title);
    if (!name) return AG_UNAVAILABLE;
    free(win->title);
    win->title = name;
    if (win->toplevel) xdg_toplevel_set_title(win->toplevel, title);
    return 0;
}

static int size_wayland(struct ag_window *w, float width, float height)
{
    struct wayland_window *win = state(w);
    if (w->fullscreen || win->fullscreen_active || win->maximized) return AG_UNSUPPORTED;
    w->bypass_pacing = true;
    win->preferred_width = (float)ag_pixels(width, 1);
    win->preferred_height = (float)ag_pixels(height, 1);
    win->pending_width = win->pending_height = 0;
    if (win->toplevel) {
        size_hints(win);
        wl_surface_commit(win->surface);
    }
    ag_resize(w, win->preferred_width, win->preferred_height);
    return 0;
}

static int position_wayland(struct ag_window *w, float x, float y)
{
    (void)w; (void)x; (void)y;
    return AG_UNSUPPORTED;
}

static int fullscreen_wayland(struct ag_window *w, bool enabled)
{
    struct wayland_window *win = state(w);
    w->fullscreen = enabled;
    if (win->toplevel) {
        if (enabled) xdg_toplevel_set_fullscreen(win->toplevel, NULL);
        else xdg_toplevel_unset_fullscreen(win->toplevel);
    }
    return 0;
}

static int minimize_wayland(struct ag_window *w, bool enabled)
{
    struct wayland_window *win = state(w);
    if (!enabled || !win->toplevel) return AG_UNSUPPORTED;
    clear_frame_callback(win);
    xdg_toplevel_set_minimized(win->toplevel);
    return 0;
}

static int show_wayland(struct ag_window *w, bool visible)
{
    struct wayland_window *win = state(w);
    if (w->visible == visible) return 0;
    if (visible) {
        clear_frame_callback(win);
        w->bypass_pacing = true;
        int rc = map_window(win);
        if (rc < 0) return rc;
        w->visible = true;
        if (w->pixels) win->pending_frame = true;
        ag_window_damage_all(w);
    } else {
        unmap(win);
        w->visible = false;
        ag_focus(w, false);
        ag_scale(w, 1);
        wl_display_flush(display);
    }
    return 0;
}

static void ping(void *data, struct xdg_wm_base *base, uint32_t serial)
{
    (void)data;
    xdg_wm_base_pong(base, serial);
}

static const struct xdg_wm_base_listener shell_listener = { .ping = ping };

static int modifiers(void)
{
    if (!key_state) return 0;
    return (xkb_state_mod_name_is_active(key_state, XKB_MOD_NAME_SHIFT, XKB_STATE_MODS_EFFECTIVE) > 0 ? AG_SHIFT : 0) |
           (xkb_state_mod_name_is_active(key_state, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0 ? AG_CONTROL : 0) |
           (xkb_state_mod_name_is_active(key_state, XKB_MOD_NAME_ALT, XKB_STATE_MODS_EFFECTIVE) > 0 ? AG_ALT : 0) |
           (xkb_state_mod_name_is_active(key_state, XKB_MOD_NAME_LOGO, XKB_STATE_MODS_EFFECTIVE) > 0 ? AG_SUPER : 0);
}

static void emit_pointer(int action, int button)
{
    if (mouse_window) ag_input(mouse_window->owner, AG_POINTER, action, button, modifiers(), 0, mouse_x, mouse_y, 0, 0);
}

static void show_cursor(struct wl_pointer *object, uint32_t serial)
{
    static const char *names[] = {
        "left_ptr", "hand2", "xterm", "crosshair", "fleur", "sb_h_double_arrow",
        "sb_v_double_arrow", "bottom_right_corner", "bottom_left_corner", "not-allowed", "watch"
    };
    if (mouse_window->cursor == AG_CURSOR_HIDDEN) {
        wl_pointer_set_cursor(object, serial, NULL, 0, 0);
        return;
    }
    if (!cursor_theme) cursor_theme = wl_cursor_theme_load(NULL, 24, shm);
    if (!cursor_theme) return;
    struct wl_cursor *cursor = wl_cursor_theme_get_cursor(cursor_theme, names[mouse_window->cursor]);
    if (!cursor) cursor = wl_cursor_theme_get_cursor(cursor_theme, "left_ptr");
    if (!cursor || !cursor->image_count) return;
    struct wl_cursor_image *image = cursor->images[0];
    struct wl_buffer *buffer = wl_cursor_image_get_buffer(image);
    if (!cursor_surface) cursor_surface = wl_compositor_create_surface(compositor);
    if (!buffer || !cursor_surface) return;
    wl_pointer_set_cursor(object, serial, cursor_surface, image->hotspot_x, image->hotspot_y);
    wl_surface_attach(cursor_surface, buffer, 0, 0);
    wl_surface_damage_buffer(cursor_surface, 0, 0, image->width, image->height);
    wl_surface_commit(cursor_surface);
}

static int cursor_wayland(struct ag_window *w, int32_t shape)
{
    struct wayland_window *win = state(w);
    if (win->cursor != shape) {
        win->cursor = shape;
        if (pointer && win == mouse_window) show_cursor(pointer, pointer_serial);
    }
    return 0;
}

static void pointer_enter(void *data, struct wl_pointer *object, uint32_t serial, struct wl_surface *surface,
                          wl_fixed_t x, wl_fixed_t y)
{
    (void)data;
    mouse_window = surface ? wl_surface_get_user_data(surface) : NULL;
    pointer_serial = serial;
    last_serial = serial;
    mouse_x = (float)wl_fixed_to_double(x);
    mouse_y = (float)wl_fixed_to_double(y);
    emit_pointer(AG_POINTER_ENTER, 0);
    if (mouse_window) show_cursor(object, serial);
}

static void pointer_leave(void *data, struct wl_pointer *object, uint32_t serial, struct wl_surface *surface)
{
    (void)data; (void)object; (void)serial;
    if (mouse_window && mouse_window->surface == surface) {
        emit_pointer(AG_POINTER_LEAVE, 0);
        mouse_window = NULL;
        clear_scroll();
    }
}

static void pointer_motion(void *data, struct wl_pointer *object, uint32_t time, wl_fixed_t x, wl_fixed_t y)
{
    (void)data; (void)object; (void)time;
    mouse_x = (float)wl_fixed_to_double(x);
    mouse_y = (float)wl_fixed_to_double(y);
    emit_pointer(AG_POINTER_MOVE, 0);
}

static void pointer_button(void *data, struct wl_pointer *object, uint32_t serial, uint32_t time, uint32_t button,
                           uint32_t pressed)
{
    (void)data; (void)object; (void)time;
    last_serial = serial;
    if (pressed && mouse_window && ag_window_has_modal_child(mouse_window->owner->id)) {
        raise_modal_child(mouse_window, serial);
        return;
    }
    int code;
    switch (button) {
    case 0x110: code = AG_PRIMARY; break;   /* Linux BTN_LEFT */
    case 0x111: code = AG_SECONDARY; break;
    case 0x112: code = AG_MIDDLE; break;
    case 0x113: case 0x116: code = AG_BACK; break;
    case 0x114: case 0x115: code = AG_FORWARD; break;
    default: code = (int)button; break;
    }
    emit_pointer(pressed ? AG_POINTER_DOWN : AG_POINTER_UP, code);
}

static void pointer_frame(void *data, struct wl_pointer *object)
{
    (void)data; (void)object;
    float delta[2];
    for (int axis = 0; axis < 2; ++axis) {
        delta[axis] = value120[axis] ? value120[axis] * (40.0f / 120.0f) :
                      steps[axis] ? steps[axis] * 40.0f : scroll[axis];
    }
    if (mouse_window && (delta[0] || delta[1]))
        ag_input(mouse_window->owner, AG_SCROLL, 0, 0, modifiers(), 0, mouse_x, mouse_y, delta[1], delta[0]);
    clear_scroll();
}

static void pointer_axis(void *data, struct wl_pointer *object, uint32_t time, uint32_t axis, wl_fixed_t value)
{
    (void)data; (void)time;
    if (axis < 2) scroll[axis] += (float)wl_fixed_to_double(value);
    if (wl_pointer_get_version(object) < WL_POINTER_FRAME_SINCE_VERSION) pointer_frame(NULL, object);
}

static void pointer_axis_source(void *data, struct wl_pointer *object, uint32_t source)
{
    (void)data; (void)object; (void)source;
}

static void pointer_axis_stop(void *data, struct wl_pointer *object, uint32_t time, uint32_t axis)
{
    (void)data; (void)object; (void)time; (void)axis;
}

static void pointer_axis_discrete(void *data, struct wl_pointer *object, uint32_t axis, int32_t discrete)
{
    (void)data; (void)object;
    if (axis < 2) steps[axis] += discrete;
}

#ifdef WL_POINTER_AXIS_VALUE120_SINCE_VERSION
static void pointer_axis_120(void *data, struct wl_pointer *object, uint32_t axis, int32_t value)
{
    (void)data; (void)object;
    if (axis < 2) value120[axis] += value;
}
#endif

static const struct wl_pointer_listener pointer_listener = {
    .enter = pointer_enter, .leave = pointer_leave, .motion = pointer_motion, .button = pointer_button,
    .axis = pointer_axis, .frame = pointer_frame, .axis_source = pointer_axis_source, .axis_stop = pointer_axis_stop,
    .axis_discrete = pointer_axis_discrete,
#ifdef WL_POINTER_AXIS_VALUE120_SINCE_VERSION
    .axis_value120 = pointer_axis_120,
#endif
};

static void keyboard_keymap(void *data, struct wl_keyboard *object, uint32_t format, int32_t fd, uint32_t size)
{
    (void)data; (void)object;
    struct xkb_keymap *keymap = NULL;
    if (format == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 && size) {
        char *map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
        if (map != MAP_FAILED) {
            if (map[size - 1] == 0) keymap = xkb_keymap_new_from_string(xkb, map, XKB_KEYMAP_FORMAT_TEXT_V1, 0);
            munmap(map, size);
        }
    }
    close(fd);
    if (!keymap) return;
    struct xkb_state *new_state = xkb_state_new(keymap);
    xkb_keymap_unref(keymap);
    if (!new_state) return;
    xkb_state_unref(key_state);
    key_state = new_state;
}

static void keyboard_enter(void *data, struct wl_keyboard *object, uint32_t serial, struct wl_surface *surface,
                           struct wl_array *keys)
{
    (void)data; (void)object; (void)keys;
    last_serial = serial;
    key_window = surface ? wl_surface_get_user_data(surface) : NULL;
    if (key_window && ag_window_has_modal_child(key_window->owner->id)) {
        raise_modal_child(key_window, serial);
        return;
    }
    if (key_window) ag_focus(key_window->owner, true);
}

static void keyboard_leave(void *data, struct wl_keyboard *object, uint32_t serial, struct wl_surface *surface)
{
    (void)data; (void)object; (void)serial;
    if (key_window && key_window->surface == surface) {
        ag_focus(key_window->owner, false);
        key_window = NULL;
        repeat_at = 0;
    }
}

static void emit_key(uint32_t key, int action)
{
    if (!key_window) return;
    const xkb_keysym_t *symbols = NULL;
    if (key_state) {
        struct xkb_keymap *map = xkb_state_get_keymap(key_state);
        xkb_keymap_key_get_syms_by_level(map, key + 8, xkb_state_key_get_layout(key_state, key + 8), 0, &symbols);
    }
    int code = symbols ? ag_linux_keysym(*symbols) : 0;
    int modifier = code == AG_KEY_SHIFT ? AG_SHIFT : code == AG_KEY_CONTROL ? AG_CONTROL :
                   code == AG_KEY_ALT ? AG_ALT : code == AG_KEY_SUPER ? AG_SUPER : 0;
    int mods = modifiers();
    ag_input(key_window->owner, AG_KEY, action, code, action == AG_KEY_UP ? mods & ~modifier : mods | modifier,
             (int)key, 0, 0, 0, 0);
    if (action == AG_KEY_UP || !key_state || ime_composing || (mods & (AG_CONTROL | AG_ALT | AG_SUPER))) return;
    char text[64];
    int length = xkb_state_key_get_utf8(key_state, key + 8, text, sizeof text);
    if (length > 0 && length < sizeof text && (unsigned char)text[0] >= 32 && text[0] != 127)
        ag_payload((struct ag_event){ .window = key_window->owner->id, .kind = AG_TEXT_INPUT }, text, length);
}

static void keyboard_key(void *data, struct wl_keyboard *object, uint32_t serial, uint32_t time, uint32_t key,
                         uint32_t pressed)
{
    (void)data; (void)object; (void)time;
    last_serial = serial;
    emit_key(key, pressed ? AG_KEY_DOWN : AG_KEY_UP);
    if (pressed && key_state && repeat_rate > 0 && xkb_keymap_key_repeats(xkb_state_get_keymap(key_state), key + 8)) {
        repeat_key = key;
        repeat_at = ag_linux_ms() + repeat_delay;
    } else if (!pressed && repeat_key == key) {
        repeat_at = 0;
    }
}

static void keyboard_modifiers(void *data, struct wl_keyboard *object, uint32_t serial, uint32_t depressed,
                               uint32_t latched, uint32_t locked, uint32_t group)
{
    (void)data; (void)object; (void)serial;
    if (key_state) xkb_state_update_mask(key_state, depressed, latched, locked, 0, 0, group);
}

static void keyboard_repeat(void *data, struct wl_keyboard *object, int32_t rate, int32_t delay)
{
    (void)data; (void)object;
    repeat_rate = rate;
    repeat_delay = delay < 0 ? 0 : delay;
    if (rate <= 0) repeat_at = 0;
}

static const struct wl_keyboard_listener keyboard_listener = {
    .keymap = keyboard_keymap, .enter = keyboard_enter, .leave = keyboard_leave, .key = keyboard_key,
    .modifiers = keyboard_modifiers, .repeat_info = keyboard_repeat
};

static void touch_emit(const struct touch_point *point, int action)
{
    ag_input(point->window->owner, AG_POINTER, action,
             action == AG_POINTER_DOWN || action == AG_POINTER_UP ? AG_PRIMARY : 0,
             modifiers(), point->id, point->x, point->y, -1, 1);
}

static void cancel_touches(struct wayland_window *win)
{
    struct touch_point **next = &touches;
    while (*next) {
        struct touch_point *point = *next;
        if (!win || point->window == win) {
            touch_emit(point, AG_POINTER_CANCEL);
            *next = point->next;
            free(point);
        } else {
            next = &point->next;
        }
    }
}

static void touch_down(void *data, struct wl_touch *object, uint32_t serial, uint32_t time,
                       struct wl_surface *surface, int32_t id, wl_fixed_t x, wl_fixed_t y)
{
    (void)data; (void)object; (void)time;
    last_serial = serial;
    struct wayland_window *win = surface ? wl_surface_get_user_data(surface) : NULL;
    if (!win) return;
    if (ag_window_has_modal_child(win->owner->id)) {
        raise_modal_child(win, serial);
        return;
    }
    struct touch_point *point = malloc(sizeof *point);
    if (!point) return;
    *point = (struct touch_point){ touches, win, id, (float)wl_fixed_to_double(x), (float)wl_fixed_to_double(y) };
    touches = point;
    touch_emit(point, AG_POINTER_DOWN);
}

static void touch_up(void *data, struct wl_touch *object, uint32_t serial, uint32_t time, int32_t id)
{
    (void)data; (void)object; (void)serial; (void)time;
    struct touch_point **next = &touches;
    while (*next && (*next)->id != id) next = &(*next)->next;
    if (!*next) return;
    struct touch_point *point = *next;
    touch_emit(point, AG_POINTER_UP);
    *next = point->next;
    free(point);
}

static void touch_motion(void *data, struct wl_touch *object, uint32_t time, int32_t id, wl_fixed_t x, wl_fixed_t y)
{
    (void)data; (void)object; (void)time;
    for (struct touch_point *point = touches; point; point = point->next) {
        if (point->id != id) continue;
        point->x = (float)wl_fixed_to_double(x);
        point->y = (float)wl_fixed_to_double(y);
        touch_emit(point, AG_POINTER_MOVE);
        return;
    }
}

static void touch_frame(void *data, struct wl_touch *object) { (void)data; (void)object; }
static void touch_cancel(void *data, struct wl_touch *object) { (void)data; (void)object; cancel_touches(NULL); }

static void touch_shape(void *data, struct wl_touch *object, int32_t id, wl_fixed_t major, wl_fixed_t minor)
{ (void)data; (void)object; (void)id; (void)major; (void)minor; }

static void touch_orientation(void *data, struct wl_touch *object, int32_t id, wl_fixed_t angle)
{ (void)data; (void)object; (void)id; (void)angle; }

static const struct wl_touch_listener touch_listener = {
    .down = touch_down, .up = touch_up, .motion = touch_motion, .frame = touch_frame, .cancel = touch_cancel,
    .shape = touch_shape, .orientation = touch_orientation
};

static void pinch_begin(void *data, struct zwp_pointer_gesture_pinch_v1 *object, uint32_t serial,
                        uint32_t time, struct wl_surface *surface, uint32_t fingers)
{
    (void)data; (void)object; (void)serial; (void)time; (void)fingers;
    pinch_window = surface ? wl_surface_get_user_data(surface) : NULL;
    pinch_x = mouse_x;
    pinch_y = mouse_y;
    pinch_scale = 1.0f;
}

static void pinch_update(void *data, struct zwp_pointer_gesture_pinch_v1 *object, uint32_t time,
                         wl_fixed_t x, wl_fixed_t y, wl_fixed_t scale, wl_fixed_t angle)
{
    (void)data; (void)object; (void)time;
    if (!pinch_window) return;
    pinch_x += (float)wl_fixed_to_double(x);
    pinch_y += (float)wl_fixed_to_double(y);
    float absolute = (float)wl_fixed_to_double(scale);
    float zoom = absolute > 0 ? absolute / pinch_scale : 1.0f;
    if (absolute > 0) pinch_scale = absolute;
    float rotation = (float)(wl_fixed_to_double(angle) * (3.141592653589793 / 180.0));
    ag_input(pinch_window->owner, AG_GESTURE, 0, 0, 0, 0, pinch_x, pinch_y, zoom, rotation);
}

static void pinch_end(void *data, struct zwp_pointer_gesture_pinch_v1 *object, uint32_t serial, uint32_t time, int32_t cancelled)
{
    (void)data; (void)object; (void)serial; (void)time; (void)cancelled;
    pinch_window = NULL;
}

static const struct zwp_pointer_gesture_pinch_v1_listener pinch_listener = {
    .begin = pinch_begin, .update = pinch_update, .end = pinch_end
};

static void connect_pinch(void)
{
    if (!gesture_manager || !pointer || pinch) return;
    pinch = zwp_pointer_gestures_v1_get_pinch_gesture(gesture_manager, pointer);
    if (pinch) zwp_pointer_gesture_pinch_v1_add_listener(pinch, &pinch_listener, NULL);
}

static void disconnect_pinch(void)
{
    if (pinch) zwp_pointer_gesture_pinch_v1_destroy(pinch);
    pinch = NULL;
    pinch_window = NULL;
}

static void seat_caps(void *data, struct wl_seat *object, uint32_t caps)
{
    (void)data;
    if ((caps & WL_SEAT_CAPABILITY_POINTER) && !pointer) {
        pointer = wl_seat_get_pointer(object);
        if (pointer) wl_pointer_add_listener(pointer, &pointer_listener, NULL);
        connect_pinch();
    } else if (!(caps & WL_SEAT_CAPABILITY_POINTER) && pointer) {
        disconnect_pinch();
        emit_pointer(AG_POINTER_CANCEL, 0);
        mouse_window = NULL;
        clear_scroll();
        if (wl_pointer_get_version(pointer) >= WL_POINTER_RELEASE_SINCE_VERSION) wl_pointer_release(pointer);
        else wl_pointer_destroy(pointer);
        pointer = NULL;
    }
    if ((caps & WL_SEAT_CAPABILITY_TOUCH) && !touch) {
        touch = wl_seat_get_touch(object);
        if (touch) wl_touch_add_listener(touch, &touch_listener, NULL);
    } else if (!(caps & WL_SEAT_CAPABILITY_TOUCH) && touch) {
        cancel_touches(NULL);
        if (wl_touch_get_version(touch) >= WL_TOUCH_RELEASE_SINCE_VERSION) wl_touch_release(touch);
        else wl_touch_destroy(touch);
        touch = NULL;
    }
    if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !keyboard) {
        keyboard = wl_seat_get_keyboard(object);
        if (keyboard) wl_keyboard_add_listener(keyboard, &keyboard_listener, NULL);
    } else if (!(caps & WL_SEAT_CAPABILITY_KEYBOARD) && keyboard) {
        if (key_window) ag_focus(key_window->owner, false);
        key_window = NULL;
        repeat_at = 0;
        xkb_state_unref(key_state);
        key_state = NULL;
        if (wl_keyboard_get_version(keyboard) >= WL_KEYBOARD_RELEASE_SINCE_VERSION) wl_keyboard_release(keyboard);
        else wl_keyboard_destroy(keyboard);
        keyboard = NULL;
    }
}

static void seat_label(void *data, struct wl_seat *object, const char *name)
{
    (void)data; (void)object; (void)name;
}

static const struct wl_seat_listener seat_listener = { .capabilities = seat_caps, .name = seat_label };

static void xdg_output_logical_position(void *data, struct zxdg_output_v1 *obj, int32_t x, int32_t y)
{
    (void)obj;
    struct output *output = data;
    output->logical_x = x;
    output->logical_y = y;
    output->has_logical_pos = true;
}

static void xdg_output_logical_size(void *data, struct zxdg_output_v1 *obj, int32_t w, int32_t h)
{
    (void)obj;
    struct output *output = data;
    output->logical_w = w;
    output->logical_h = h;
    output->has_logical_size = true;
}

static void xdg_output_done(void *data, struct zxdg_output_v1 *obj)
{
    (void)data; (void)obj;
}

static void xdg_output_name(void *data, struct zxdg_output_v1 *obj, const char *name)
{
    (void)obj;
    struct output *output = data;
    if (name && *name && !output->label) output->label = strdup(name);
}

static void xdg_output_description(void *data, struct zxdg_output_v1 *obj, const char *desc)
{
    (void)data; (void)obj; (void)desc;
}

static const struct zxdg_output_v1_listener xdg_output_listener = {
    .logical_position = xdg_output_logical_position,
    .logical_size = xdg_output_logical_size,
    .done = xdg_output_done,
    .name = xdg_output_name,
    .description = xdg_output_description
};

static void bind_xdg_output(struct output *output)
{
    if (!xdg_output_manager || !output || output->xdg_output) return;
    output->xdg_output = zxdg_output_manager_v1_get_xdg_output(xdg_output_manager, output->object);
    if (output->xdg_output) zxdg_output_v1_add_listener(output->xdg_output, &xdg_output_listener, output);
}

static void output_geometry(void *data, struct wl_output *object, int32_t x, int32_t y, int32_t width, int32_t height,
                            int32_t subpixel, const char *make, const char *model, int32_t transform)
{
    (void)object; (void)width; (void)height; (void)subpixel;
    struct output *output = data;
    output->x = x;
    output->y = y;
    output->transform = transform;
    free(output->make);
    free(output->model);
    output->make = make && *make ? strdup(make) : NULL;
    output->model = model && *model ? strdup(model) : NULL;
}

static void output_mode(void *data, struct wl_output *object, uint32_t flags, int32_t width, int32_t height,
                        int32_t refresh)
{
    (void)object; (void)refresh;
    struct output *output = data;
    if (flags & WL_OUTPUT_MODE_CURRENT) {
        output->mode_w = width;
        output->mode_h = height;
    } else if (output->mode_w == 0 && output->mode_h == 0) {
        output->mode_w = width;
        output->mode_h = height;
    }
}

static void output_done(void *data, struct wl_output *object)
{
    (void)data; (void)object;
}

static void output_scale(void *data, struct wl_output *object, int32_t scale)
{
    (void)object;
    struct output *output = data;
    output->scale = scale > 0 ? scale : 1;
    for (struct surface_output *member = memberships; member; member = member->next) {
        if (member->output == output) update_scale(member->window);
    }
}

static void output_name(void *data, struct wl_output *object, const char *name)
{
    (void)object;
    struct output *output = data;
    if (name && *name) {
        free(output->label);
        output->label = strdup(name);
    }
}

static void output_description(void *data, struct wl_output *object, const char *desc)
{
    (void)data; (void)object; (void)desc;
}

static const struct wl_output_listener output_listener = {
    .geometry = output_geometry, .mode = output_mode, .done = output_done, .scale = output_scale,
    .name = output_name, .description = output_description
};

static void global(void *data, struct wl_registry *reg, uint32_t name, const char *iface, uint32_t version)
{
    (void)data;
    if (strcmp(iface, "wl_compositor") == 0 && !compositor && version >= 4)
        compositor = wl_registry_bind(reg, name, &wl_compositor_interface, 4);
    else if (strcmp(iface, "wl_shm") == 0 && !shm)
        shm = wl_registry_bind(reg, name, &wl_shm_interface, 1);
    else if (strcmp(iface, "xdg_wm_base") == 0 && !shell) {
        shell = wl_registry_bind(reg, name, &xdg_wm_base_interface, 1);
        if (shell) xdg_wm_base_add_listener(shell, &shell_listener, NULL);
    } else if (strcmp(iface, "zxdg_decoration_manager_v1") == 0 && !decoration_manager)
        decoration_manager = wl_registry_bind(reg, name, &zxdg_decoration_manager_v1_interface, 1);
    else if (strcmp(iface, "wp_fractional_scale_manager_v1") == 0 && !scale_manager)
        scale_manager = wl_registry_bind(reg, name, &wp_fractional_scale_manager_v1_interface, 1);
    else if (strcmp(iface, "wp_viewporter") == 0 && !viewporter)
        viewporter = wl_registry_bind(reg, name, &wp_viewporter_interface, 1);
    else if (strcmp(iface, "zxdg_output_manager_v1") == 0 && !xdg_output_manager) {
        xdg_output_manager = wl_registry_bind(reg, name, &zxdg_output_manager_v1_interface, version < 3 ? version : 3);
        xdg_output_manager_name = name;
        for (struct output *o = outputs; o; o = o->next) bind_xdg_output(o);
    } else if (strcmp(iface, "zxdg_exporter_v2") == 0 && !xdg_exporter) {
        xdg_exporter = wl_registry_bind(reg, name, &zxdg_exporter_v2_interface, 1);
        xdg_exporter_name = name;
    }
#ifdef AVOGUI_HAS_XDG_ACTIVATION
    else if (strcmp(iface, "xdg_activation_v1") == 0 && !activation_manager) {
        activation_manager = wl_registry_bind(reg, name, &xdg_activation_v1_interface, 1);
        activation_manager_name = name;
    }
#endif
#ifdef AVOGUI_HAS_XDG_DIALOG
    else if (strcmp(iface, "xdg_wm_dialog_v1") == 0 && !dialog_manager) {
        dialog_manager = wl_registry_bind(reg, name, &xdg_wm_dialog_v1_interface, 1);
        dialog_manager_name = name;
    }
#endif
    else if (strcmp(iface, "wl_data_device_manager") == 0 && !data_device_manager) {
        data_device_manager = wl_registry_bind(reg, name, &wl_data_device_manager_interface, version < 3 ? version : 3);
        data_device_manager_name = name;
        connect_data_device();
    }
    else if (strcmp(iface, "zwp_pointer_gestures_v1") == 0 && !gesture_manager) {
        gesture_manager = wl_registry_bind(reg, name, &zwp_pointer_gestures_v1_interface, 1);
        gesture_manager_name = name;
        connect_pinch();
    }
    else if (strcmp(iface, "zwp_text_input_manager_v3") == 0 && !text_manager) {
        text_manager = wl_registry_bind(reg, name, &zwp_text_input_manager_v3_interface, 1);
        text_manager_name = name;
        connect_ime();
    }
    else if (strcmp(iface, "wl_seat") == 0 && !seat) {
#ifdef WL_POINTER_AXIS_VALUE120_SINCE_VERSION
        const uint32_t supported = 8;
#else
        const uint32_t supported = 7;
#endif
        seat = wl_registry_bind(reg, name, &wl_seat_interface, version < supported ? version : supported);
        seat_name = name;
        if (seat) wl_seat_add_listener(seat, &seat_listener, NULL);
        connect_ime();
        connect_data_device();
    } else if (strcmp(iface, "wl_output") == 0) {
        struct output *output = calloc(1, sizeof *output);
        if (!output) return;
        output->name = name;
        output->scale = 1;
        uint32_t ver = version < 4 ? version : 4;
        output->object = wl_registry_bind(reg, name, &wl_output_interface, ver);
        if (!output->object) {
            free(output);
            return;
        }
        output->next = outputs;
        outputs = output;
        wl_output_add_listener(output->object, &output_listener, output);
        bind_xdg_output(output);
    }
}

static void remove_global(void *data, struct wl_registry *reg, uint32_t name)
{
    (void)data; (void)reg;
    if (xdg_exporter && name == xdg_exporter_name) {
        zxdg_exporter_v2_destroy(xdg_exporter);
        xdg_exporter = NULL;
    }
#ifdef AVOGUI_HAS_XDG_ACTIVATION
    if (activation_manager && name == activation_manager_name) {
        xdg_activation_v1_destroy(activation_manager);
        activation_manager = NULL;
    }
#endif
#ifdef AVOGUI_HAS_XDG_DIALOG
    if (dialog_manager && name == dialog_manager_name) {
        xdg_wm_dialog_v1_destroy(dialog_manager);
        dialog_manager = NULL;
    }
#endif
    if (xdg_output_manager && name == xdg_output_manager_name) {
        for (struct output *o = outputs; o; o = o->next) {
            if (o->xdg_output) {
                zxdg_output_v1_destroy(o->xdg_output);
                o->xdg_output = NULL;
            }
        }
        zxdg_output_manager_v1_destroy(xdg_output_manager);
        xdg_output_manager = NULL;
    }
    if (gesture_manager && name == gesture_manager_name) {
        disconnect_pinch();
        zwp_pointer_gestures_v1_destroy(gesture_manager);
        gesture_manager = NULL;
    }
    if (text_manager && name == text_manager_name) {
        disconnect_ime();
        zwp_text_input_manager_v3_destroy(text_manager);
        text_manager = NULL;
    }
    if (data_device_manager && name == data_device_manager_name) {
        disconnect_data_device();
        wl_data_device_manager_destroy(data_device_manager);
        data_device_manager = NULL;
    }
    if (seat && name == seat_name) {
        disconnect_data_device();
        disconnect_ime();
        seat_caps(NULL, seat, 0);
        if (wl_seat_get_version(seat) >= WL_SEAT_RELEASE_SINCE_VERSION) wl_seat_release(seat);
        else wl_seat_destroy(seat);
        seat = NULL;
    }
    struct output **link = &outputs;
    while (*link && (*link)->name != name) link = &(*link)->next;
    if (!*link) return;
    struct output *output = *link;
    *link = output->next;
    struct surface_output **membership = &memberships;
    while (*membership) {
        struct surface_output *member = *membership;
        if (member->output == output) {
            *membership = member->next;
            update_scale(member->window);
            free(member);
        } else {
            membership = &member->next;
        }
    }
    if (output->xdg_output) zxdg_output_v1_destroy(output->xdg_output);
    free(output->label);
    free(output->make);
    free(output->model);
    wl_output_destroy(output->object);
    free(output);
}

static const struct wl_registry_listener registry_listener = { .global = global, .global_remove = remove_global };

static bool connect_wayland(void)
{
    const char *socket = getenv("WAYLAND_DISPLAY");
    const char *inherited = getenv("WAYLAND_SOCKET");
    if ((!socket || !*socket) && (!inherited || !*inherited)) return false;
    display = wl_display_connect(NULL);
    if (!display) return false;
    xkb = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    registry = wl_display_get_registry(display);
    if (xkb && registry) {
        wl_registry_add_listener(registry, &registry_listener, NULL);
        if (wl_display_roundtrip(display) >= 0 && compositor && shm && shell) {
            wl_display_roundtrip(display);
            return true;
        }
    }
    if (xdg_exporter) remove_global(NULL, NULL, xdg_exporter_name);
#ifdef AVOGUI_HAS_XDG_ACTIVATION
    if (activation_manager) remove_global(NULL, NULL, activation_manager_name);
#endif
#ifdef AVOGUI_HAS_XDG_DIALOG
    if (dialog_manager) remove_global(NULL, NULL, dialog_manager_name);
#endif
    if (xdg_output_manager) remove_global(NULL, NULL, xdg_output_manager_name);
    if (seat) remove_global(NULL, NULL, seat_name);
    if (data_device_manager) remove_global(NULL, NULL, data_device_manager_name);
    if (text_manager) remove_global(NULL, NULL, text_manager_name);
    if (gesture_manager) remove_global(NULL, NULL, gesture_manager_name);
    while (outputs) remove_global(NULL, NULL, outputs->name);
    if (viewporter) wp_viewporter_destroy(viewporter);
    if (scale_manager) wp_fractional_scale_manager_v1_destroy(scale_manager);
    if (decoration_manager) zxdg_decoration_manager_v1_destroy(decoration_manager);
    if (shell) xdg_wm_base_destroy(shell);
    if (shm) wl_shm_destroy(shm);
    if (compositor) wl_compositor_destroy(compositor);
    if (registry) wl_registry_destroy(registry);
    wl_display_disconnect(display);
    xkb_context_unref(xkb);
    display = NULL;
    registry = NULL;
    viewporter = NULL;
    scale_manager = NULL;
    decoration_manager = NULL;
    shell = NULL;
    shm = NULL;
    compositor = NULL;
    xkb = NULL;
    return false;
}

static int pump_wayland(int64_t timeout)
{
    int64_t start = ag_linux_ms();
    for (;;) {
        if (wl_display_dispatch_pending(display) < 0) return AG_IO;
        if (asynchronous_error) {
            int rc = asynchronous_error;
            asynchronous_error = 0;
            return rc;
        }
        int64_t pace = ag_next_pace_wait_ms();
        if (pace == 0) return 0;
        int64_t now = ag_linux_ms();
        if (repeat_at && repeat_rate > 0 && repeat_at <= now) {
            emit_key(repeat_key, AG_KEY_REPEAT);
            repeat_at = now + (repeat_rate > 1000 ? 1 : 1000 / repeat_rate);
            if (ag_events_pending()) return 0;
        }
        int64_t remaining = timeout < 0 ? -1 : timeout - (now - start);
        if (timeout > 0 && remaining <= 0) return 0;
        if (repeat_at && (remaining < 0 || repeat_at - now < remaining)) remaining = repeat_at - now;
        if (pace > 0 && (remaining < 0 || pace < remaining)) remaining = pace;
        if (wl_display_prepare_read(display) != 0) continue;
        struct pollfd fd = { .fd = wl_display_get_fd(display), .events = POLLIN };
        if (wl_display_flush(display) < 0) {
            if (errno != EAGAIN) {
                wl_display_cancel_read(display);
                return AG_IO;
            }
            fd.events |= POLLOUT;
        }
        int rc = poll(&fd, 1, remaining > INT_MAX ? INT_MAX : (int)remaining);
        if (rc > 0 && (fd.revents & POLLIN)) {
            if (wl_display_read_events(display) < 0) return AG_IO;
        } else {
            wl_display_cancel_read(display);
        }
        if (rc < 0 && errno == EINTR) continue;
        if (rc < 0 || (fd.revents & (POLLERR | POLLHUP | POLLNVAL))) return AG_IO;
        if (rc == 0) {
            if (ag_next_pace_wait_ms() == 0) return 0;
            if (timeout == 0 && !(fd.revents & POLLIN)) return 0;
            if (timeout > 0 && ag_linux_ms() - start >= timeout) return 0;
        }
    }
}

static void exported_handle_cb(void *data, struct zxdg_exported_v2 *exported, const char *handle)
{
    (void)exported;
    struct wayland_window *win = data;
    free(win->exported_handle);
    win->exported_handle = handle ? strdup(handle) : NULL;
}

static const struct zxdg_exported_v2_listener exported_listener = {
    .handle = exported_handle_cb
};

static int export_handle_wayland(struct ag_window *w, char *buf, size_t cap)
{
    if (!w || !buf || cap == 0 || !xdg_exporter) return AG_UNSUPPORTED;
    struct wayland_window *win = state(w);
    if (!win || !win->surface) return AG_UNSUPPORTED;
    if (!win->exported) {
        win->exported = zxdg_exporter_v2_export_toplevel(xdg_exporter, win->surface);
        if (!win->exported) return AG_UNAVAILABLE;
        zxdg_exported_v2_add_listener(win->exported, &exported_listener, win);
        wl_display_roundtrip(display);
    }
    if (!win->exported_handle || !*win->exported_handle) return AG_UNSUPPORTED;
    int n = snprintf(buf, cap, "wayland:%s", win->exported_handle);
    return (n > 0 && (size_t)n < cap) ? 0 : AG_INVALID;
}

static int monitors_wayland(struct ag_monitor **out, int32_t *count_out)
{
    if (!display) return AG_UNAVAILABLE;
    wl_display_roundtrip(display);
    int32_t count = 0;
    for (struct output *o = outputs; o; o = o->next) ++count;
    if (count == 0) {
        *out = NULL;
        *count_out = 0;
        return 0;
    }
    struct ag_monitor *list = calloc((size_t)count, sizeof *list);
    if (!list) return AG_UNAVAILABLE;
    int32_t idx = count - 1;
    bool has_primary = false;
    for (struct output *o = outputs; o; o = o->next, --idx) {
        struct ag_monitor *m = &list[idx];
        char fallback[128];
        if (o->label && *o->label) {
            m->name = strdup(o->label);
        } else if (o->make && o->model) {
            snprintf(fallback, sizeof fallback, "%s %s", o->make, o->model);
            m->name = strdup(fallback);
        } else if (o->model) {
            m->name = strdup(o->model);
        } else {
            snprintf(fallback, sizeof fallback, "Wayland Output %u", o->name);
            m->name = strdup(fallback);
        }
        bool rotated = (o->transform == WL_OUTPUT_TRANSFORM_90 ||
                        o->transform == WL_OUTPUT_TRANSFORM_270 ||
                        o->transform == WL_OUTPUT_TRANSFORM_FLIPPED_90 ||
                        o->transform == WL_OUTPUT_TRANSFORM_FLIPPED_270);
        int32_t phys_w = rotated ? o->mode_h : o->mode_w;
        int32_t phys_h = rotated ? o->mode_w : o->mode_h;
        float scale = o->scale > 0 ? (float)o->scale : 1.0f;
        float lw = o->has_logical_size && o->logical_w > 0 ? (float)o->logical_w : (phys_w > 0 ? (float)phys_w / scale : 0.0f);
        float lh = o->has_logical_size && o->logical_h > 0 ? (float)o->logical_h : (phys_h > 0 ? (float)phys_h / scale : 0.0f);
        if (o->has_logical_size && o->logical_w > 0 && phys_w > 0) {
            float computed = (float)phys_w / (float)o->logical_w;
            if (computed >= 0.5f && computed <= 8.0f) scale = computed;
        }
        float lx = o->has_logical_pos ? (float)o->logical_x : (float)o->x;
        float ly = o->has_logical_pos ? (float)o->logical_y : (float)o->y;
        m->bx = m->wx = lx;
        m->by = m->wy = ly;
        m->bw = m->ww = lw;
        m->bh = m->wh = lh;
        m->scale = scale;
        if (!has_primary && lx == 0.0f && ly == 0.0f) {
            m->primary = true;
            has_primary = true;
        }
    }
    if (!has_primary && count > 0) list[0].primary = true;
    *out = list;
    *count_out = count;
    return 0;
}

const struct ag_backend ag_wayland = {
    connect_wayland, open_wayland, close_wayland, title_wayland, size_wayland, position_wayland,
    fullscreen_wayland, minimize_wayland, show_wayland, pump_wayland, present_wayland,
    .cursor = cursor_wayland, .ime_area = ime_area_wayland,
    .clipboard_read_text = clipboard_read_text_wayland,
    .clipboard_write_text = clipboard_write_text_wayland,
    .clipboard_read_png = clipboard_read_png_wayland,
    .clipboard_write_png = clipboard_write_png_wayland,
    .monitors = monitors_wayland,
    .export_handle = export_handle_wayland,
    .before_present = before_present_wayland,
    .redraw_wait_us = redraw_wait_us_wayland
};
