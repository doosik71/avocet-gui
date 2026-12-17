#include "backend.h"
#include "render/renderer.h"
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <time.h>
#endif

struct event_node {
    struct ag_event value;
    struct event_node *next;
    size_t length;
    char bytes[];
};

static const struct ag_backend *backend;
static struct ag_window *windows;
static int64_t next_id = 1;
static struct event_node *head, *tail;
static struct event_node *delivered;
static bool event_allocation_failed;
static bool event_run_active;
static bool resize_awaiting_present;
static uint32_t *offscreen_frame;
static size_t offscreen_count;
static struct ag_monitor *cached_monitors;
static int32_t cached_monitor_count;

int64_t ag_monotonic_us(void)
{
#ifdef _WIN32
    static LARGE_INTEGER freq;
    LARGE_INTEGER counter;
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    if (freq.QuadPart && QueryPerformanceCounter(&counter)) {
        return (int64_t)((counter.QuadPart * 1000000LL) / freq.QuadPart);
    }
    return (int64_t)GetTickCount64() * 1000LL;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000LL + (int64_t)(ts.tv_nsec / 1000LL);
#endif
}

static int64_t window_pace_wait_us(struct ag_window *w, int64_t now_us)
{
    if (!w || w->bypass_pacing || !backend || !backend->redraw_wait_us) return 0;
    return backend->redraw_wait_us(w, now_us);
}

static bool has_ready_window_work(int64_t now_us, int64_t *min_wait_us_out)
{
    int64_t min_wait = -1;
    bool ready = false;
    for (struct ag_window *w = windows; w; w = w->next) {
        if (!w->needs_resize_event && !w->needs_redraw) continue;
        int64_t wait_us = window_pace_wait_us(w, now_us);
        if (wait_us <= 0) {
            ready = true;
            break;
        }
        if (min_wait < 0 || wait_us < min_wait) min_wait = wait_us;
    }
    if (min_wait_us_out) *min_wait_us_out = ready ? 0 : min_wait;
    return ready;
}

bool ag_events_pending(void)
{
    return head || event_allocation_failed || has_ready_window_work(ag_monotonic_us(), NULL);
}

int64_t ag_next_pace_wait_ms(void)
{
    if (head || event_allocation_failed) return 0;
    int64_t wait_us = -1;
    if (has_ready_window_work(ag_monotonic_us(), &wait_us)) return 0;
    if (wait_us < 0) return -1;
    return (wait_us + 999) / 1000;
}

static bool connect_display(void)
{
    if (backend) return true;
#ifdef _WIN32
    if (ag_win32.connect()) backend = &ag_win32;
#else
    if (ag_wayland.connect()) backend = &ag_wayland;
    else if (ag_x11.connect()) backend = &ag_x11;
#endif
    return backend != NULL;
}

const struct ag_backend *ag_active_backend(void)
{
    return connect_display() ? backend : NULL;
}

struct ag_window *ag_find_window(int64_t id)
{
    for (struct ag_window *w = windows; w; w = w->next) {
        if (w->id == id) return w;
    }
    return NULL;
}

static struct ag_window *find_window(int64_t id)
{
    return ag_find_window(id);
}

struct ag_window *ag_window_modal_child(int64_t id)
{
    for (struct ag_window *w = windows; w; w = w->next) {
        if (w->parent_id == id && w->modal && w->visible) {
            struct ag_window *deeper = ag_window_modal_child(w->id);
            return deeper ? deeper : w;
        }
    }
    return NULL;
}

bool ag_window_has_modal_child(int64_t id)
{
    return ag_window_modal_child(id) != NULL;
}

void ag_window_clear_damage(struct ag_window *w)
{
    if (!w) return;
    w->has_damage = false;
    w->damage_x = w->damage_y = w->damage_w = w->damage_h = 0;
}

void ag_window_clamp_damage(struct ag_window *w)
{
    if (!w || !w->has_damage) return;
    int32_t max_w = ag_pixels(w->width, w->scale);
    int32_t max_h = ag_pixels(w->height, w->scale);
    int32_t x0 = w->damage_x < 0 ? 0 : w->damage_x;
    int32_t y0 = w->damage_y < 0 ? 0 : w->damage_y;
    int32_t x1 = w->damage_x + w->damage_w;
    int32_t y1 = w->damage_y + w->damage_h;
    if (x1 > max_w) x1 = max_w;
    if (y1 > max_h) y1 = max_h;
    if (x1 <= x0 || y1 <= y0) {
        ag_window_clear_damage(w);
        return;
    }
    w->damage_x = x0;
    w->damage_y = y0;
    w->damage_w = x1 - x0;
    w->damage_h = y1 - y0;
}

void ag_window_add_damage(struct ag_window *w, int32_t x, int32_t y, int32_t width, int32_t height)
{
    if (!w || width <= 0 || height <= 0) return;
    int32_t max_w = ag_pixels(w->width, w->scale);
    int32_t max_h = ag_pixels(w->height, w->scale);
    int64_t rx0 = x < 0 ? 0 : (int64_t)x;
    int64_t ry0 = y < 0 ? 0 : (int64_t)y;
    int64_t rx1 = (int64_t)x + (int64_t)width;
    int64_t ry1 = (int64_t)y + (int64_t)height;
    if (rx1 > max_w) rx1 = max_w;
    if (ry1 > max_h) ry1 = max_h;
    if (rx1 <= rx0 || ry1 <= ry0) return;

    int32_t x0 = (int32_t)rx0, y0 = (int32_t)ry0, x1 = (int32_t)rx1, y1 = (int32_t)ry1;
    if (w->has_damage) {
        int32_t ox1 = w->damage_x + w->damage_w;
        int32_t oy1 = w->damage_y + w->damage_h;
        if (w->damage_x < x0) x0 = w->damage_x;
        if (w->damage_y < y0) y0 = w->damage_y;
        if (ox1 > x1) x1 = ox1;
        if (oy1 > y1) y1 = oy1;
    }
    w->damage_x = x0;
    w->damage_y = y0;
    w->damage_w = x1 - x0;
    w->damage_h = y1 - y0;
    w->has_damage = true;
    w->needs_redraw = true;
}

void ag_window_add_damage_logical(struct ag_window *w, float x, float y, float width, float height)
{
    if (!w || !isfinite(x) || !isfinite(y) || !isfinite(width) || !isfinite(height) || width <= 0.0f || height <= 0.0f)
        return;
    float s = w->scale > 0.0f ? w->scale : 1.0f;
    int32_t x0 = (int32_t)floorf(x * s);
    int32_t y0 = (int32_t)floorf(y * s);
    int32_t x1 = (int32_t)ceilf((x + width) * s);
    int32_t y1 = (int32_t)ceilf((y + height) * s);
    ag_window_add_damage(w, x0, y0, x1 - x0, y1 - y0);
}

void ag_window_damage_all(struct ag_window *w)
{
    if (!w) return;
    ag_window_add_damage(w, 0, 0, ag_pixels(w->width, w->scale), ag_pixels(w->height, w->scale));
}

void ag_request_modal_attention(struct ag_window *modal)
{
    if (!modal) return;
    modal->attention_pending = true;
    ag_renderer_invalidate_window(modal->id);
    ag_window_damage_all(modal);
}

void ag_free_monitors(struct ag_monitor *list, int32_t count)
{
    if (!list) return;
    for (int32_t i = 0; i < count; ++i) free(list[i].name);
    free(list);
}

int32_t ag_monitors_refresh(void)
{
    ag_free_monitors(cached_monitors, cached_monitor_count);
    cached_monitors = NULL;
    cached_monitor_count = 0;
    if (!connect_display()) return AG_UNAVAILABLE;
    if (!backend->monitors) return AG_UNSUPPORTED;
    struct ag_monitor *list = NULL;
    int32_t count = 0;
    int rc = backend->monitors(&list, &count);
    if (rc < 0) {
        ag_free_monitors(list, count);
        return rc;
    }
    cached_monitors = list;
    cached_monitor_count = count;
    return count;
}

const char *ag_monitor_name(int32_t index)
{
    if (index < 0 || index >= cached_monitor_count || !cached_monitors) return NULL;
    return cached_monitors[index].name ? cached_monitors[index].name : "";
}

int32_t ag_monitor_info(int32_t index, float *bx, float *by, float *bw, float *bh,
                        float *wx, float *wy, float *ww, float *wh,
                        float *scale, int32_t *primary)
{
    if (index < 0 || index >= cached_monitor_count || !cached_monitors) return AG_INVALID;
    const struct ag_monitor *m = &cached_monitors[index];
    if (bx) *bx = m->bx;
    if (by) *by = m->by;
    if (bw) *bw = m->bw;
    if (bh) *bh = m->bh;
    if (wx) *wx = m->wx;
    if (wy) *wy = m->wy;
    if (ww) *ww = m->ww;
    if (wh) *wh = m->wh;
    if (scale) *scale = m->scale;
    if (primary) *primary = m->primary ? 1 : 0;
    return 0;
}

int32_t ag_request_redraw(int64_t id)
{
    struct ag_window *w = find_window(id);
    if (!w) return AG_CLOSED;
    ag_window_damage_all(w);
    return 0;
}

int32_t ag_set_cursor(int64_t id, int32_t cursor)
{
    struct ag_window *w = find_window(id);
    if (!w) return AG_CLOSED;
    if (cursor < AG_CURSOR_DEFAULT || cursor > AG_CURSOR_HIDDEN) return AG_INVALID;
    return backend->cursor ? backend->cursor(w, cursor) : AG_UNSUPPORTED;
}

int32_t ag_set_ime_area(int64_t id, float x, float y, float width, float height)
{
    struct ag_window *w = find_window(id);
    if (!w) return AG_CLOSED;
    if (!isfinite(x) || !isfinite(y) || !isfinite(width) || !isfinite(height) ||
        width < 0 || height < 0 || fabsf(x) > 32767 || fabsf(y) > 32767 ||
        width > 32767 || height > 32767) return AG_INVALID;
    return backend->ime_area ? backend->ime_area(w, x, y, width, height) : AG_UNSUPPORTED;
}

#ifndef _WIN32
int32_t ag_system_dark(void)
{
    const char *theme = getenv("GTK_THEME");
    return theme && (strstr(theme, ":dark") || strstr(theme, "-dark"));
}
#endif

void ag_payload(struct ag_event event, const char *bytes, size_t length)
{
    if (length > SIZE_MAX - sizeof(struct event_node) - 1) {
        event_allocation_failed = true;
        return;
    }
    struct event_node *node = malloc(sizeof *node + length + 1);
    if (!node) {
        event_allocation_failed = true;
        return;
    }
    *node = (struct event_node){ .value = event, .length = length };
    if (length) memcpy(node->bytes, bytes, length);
    node->bytes[length] = '\0';
    if (tail) tail->next = node;
    else head = node;
    tail = node;
}

void ag_input(struct ag_window *w, int kind, int action, int code, int modifiers,
              int raw_key, float x, float y, float dx, float dy)
{
    if (w && (kind == AG_POINTER || kind == AG_SCROLL || kind == AG_KEY ||
              kind == AG_TEXT_INPUT || kind == AG_IME_START || kind == AG_IME_UPDATE ||
              kind == AG_IME_COMMIT || kind == AG_GESTURE || kind == AG_FILES_DROPPED) &&
        ag_window_has_modal_child(w->id)) {
        return;
    }
    ag_payload((struct ag_event){ w->id, kind, action, code, modifiers, raw_key, x, y, dx, dy }, NULL, 0);
}

void ag_emit(struct ag_window *w, int kind, float x, float y)
{
    if (w && kind == AG_REDRAW) {
        ag_window_damage_all(w);
        return;
    }
    ag_input(w, kind, 0, 0, 0, 0, x, y, 0, 0);
}

int ag_pixels(float logical, float scale)
{
    double pixels = (double)logical * scale;
    if (pixels < 1.0) return 1;
    if (pixels > 32767.0) return 32767;
    return (int)(pixels + 0.5);
}

void ag_resize(struct ag_window *w, float width, float height)
{
    if (width == w->width && height == w->height) return;
    w->width = width;
    w->height = height;
    w->needs_resize_event = true;
    ag_window_clamp_damage(w);
    ag_window_damage_all(w);
}

void ag_scale(struct ag_window *w, float scale)
{
    if (scale == w->scale) return;
    w->scale = scale;
    ag_emit(w, AG_SCALE, scale, 0);
    ag_window_clamp_damage(w);
    ag_window_damage_all(w);
}

void ag_focus(struct ag_window *w, bool focused)
{
    if (focused && ag_window_has_modal_child(w->id)) return;
    if (w->focused == focused) return;
    w->focused = focused;
    ag_emit(w, focused ? AG_FOCUSED : AG_UNFOCUSED, 0, 0);
    ag_a11y_window_focus(w->id, focused);
}

static bool size_valid(float width, float height)
{
    return width > 0.0f && width <= 32767.0f && height > 0.0f && height <= 32767.0f;
}

static float constrain(float value, float min, float max)
{
    if (min > 0 && value < min) return min;
    if (max > 0 && value > max) return max;
    return value;
}

int64_t ag_add_child_window(int64_t parent_id, int32_t modal, const char *title, float width, float height,
                float min_width, float min_height, float max_width, float max_height,
                int32_t resizable, int32_t decorations, int32_t visible, int32_t fullscreen)
{
    if (!title || !size_valid(width, height) ||
        ((min_width != 0 || min_height != 0) && !size_valid(min_width, min_height)) ||
        ((max_width != 0 || max_height != 0) && !size_valid(max_width, max_height)) ||
        (max_width && (min_width > max_width || min_height > max_height))) return AG_INVALID;
    if (parent_id < 0) return AG_INVALID;
    if (parent_id > 0 && !find_window(parent_id)) return AG_CLOSED;
    if (!connect_display()) return AG_UNAVAILABLE;
    if (next_id == INT64_MAX) return AG_UNAVAILABLE;
    struct ag_window *w = calloc(1, sizeof *w);
    if (!w) return AG_UNAVAILABLE;
    *w = (struct ag_window){
        .id = next_id++,
        .parent_id = parent_id,
        .modal = (parent_id > 0 && modal != 0),
        .width = constrain(width, min_width, max_width), .height = constrain(height, min_height, max_height),
        .scale = 1, .min_width = min_width, .min_height = min_height,
        .max_width = max_width, .max_height = max_height, .resizable = resizable != 0,
        .decorations = decorations != 0, .visible = visible != 0, .fullscreen = fullscreen != 0,
    };
    int rc = backend->open(w, title);
    if (rc < 0) {
        free(w);
        return rc;
    }
    w->next = windows;
    windows = w;
    ag_a11y_window_opened(w, title);
    ag_emit(w, AG_OPENED, 0, 0);
    w->needs_resize_event = true;
    if (w->focused) ag_emit(w, AG_FOCUSED, 0, 0);
    if (w->visible) ag_window_damage_all(w);
    return w->id;
}

int64_t ag_add_window(const char *title, float width, float height, float min_width, float min_height,
                float max_width, float max_height, int32_t resizable, int32_t decorations,
                int32_t visible, int32_t fullscreen)
{
    return ag_add_child_window(0, 0, title, width, height, min_width, min_height, max_width, max_height,
                               resizable, decorations, visible, fullscreen);
}

int32_t ag_close(int64_t id)
{
    struct ag_window **link = &windows;
    while (*link && (*link)->id != id) link = &(*link)->next;
    if (!*link) return AG_CLOSED;
    struct ag_window *w = *link;
    ag_a11y_window_closed(w->id);
    ag_renderer_destroy_window(w->id);
    int rc = backend->close(w);
    if (rc < 0) return rc;
    *link = w->next;
    ag_emit(w, AG_CLOSED_EVENT, 0, 0);
    free(w->pixels);
    free(w->frame);
    free(w);
    return 0;
}

int32_t ag_set_title(int64_t id, const char *title)
{
    struct ag_window *w = find_window(id);
    return w ? backend->title(w, title) : AG_CLOSED;
}

int32_t ag_set_size(int64_t id, float width, float height)
{
    struct ag_window *w = find_window(id);
    if (!w) return AG_CLOSED;
    if (!size_valid(width, height)) return AG_INVALID;
    return backend->size(w, constrain(width, w->min_width, w->max_width),
                         constrain(height, w->min_height, w->max_height));
}

int32_t ag_set_position(int64_t id, float x, float y)
{
    struct ag_window *w = find_window(id);
    if (!w) return AG_CLOSED;
    if (!isfinite(x) || !isfinite(y) || fabsf(x) > 32767 || fabsf(y) > 32767) return AG_INVALID;
    return backend->position(w, x, y);
}

int32_t ag_set_fullscreen(int64_t id, int32_t enabled)
{
    struct ag_window *w = find_window(id);
    return w ? backend->fullscreen(w, enabled != 0) : AG_CLOSED;
}

int32_t ag_set_minimized(int64_t id, int32_t enabled)
{
    struct ag_window *w = find_window(id);
    return w ? backend->minimize(w, enabled != 0) : AG_CLOSED;
}

int32_t ag_set_visible(int64_t id, int32_t visible)
{
    struct ag_window *w = find_window(id);
    return w ? backend->show(w, visible != 0) : AG_CLOSED;
}

int32_t ag_is_focused(int64_t id)
{
    struct ag_window *w = find_window(id);
    return w ? w->focused : AG_CLOSED;
}

int32_t ag_take_modal_attention(int64_t id)
{
    struct ag_window *w = find_window(id);
    if (!w) return AG_CLOSED;
    if (!w->attention_pending) return 0;
    w->attention_pending = false;
    return 1;
}

float ag_scale_factor(int64_t id)
{
    struct ag_window *w = find_window(id);
    return w ? w->scale : AG_CLOSED;
}

static struct ag_event take_ready_window_event(int64_t now_us)
{
    /* Flush deferred geometry changes before redraws so layout always precedes paint. */
    for (struct ag_window *w = windows; w; w = w->next) {
        if (w->needs_resize_event && window_pace_wait_us(w, now_us) <= 0) {
            w->needs_resize_event = false;
            resize_awaiting_present = true;
            return (struct ag_event){ .window = w->id, .kind = AG_RESIZED, .x = w->width, .y = w->height };
        }
    }
    for (struct ag_window *w = windows; w; w = w->next) {
        if (w->needs_redraw && window_pace_wait_us(w, now_us) <= 0) {
            w->needs_redraw = false;
            return (struct ag_event){ .window = w->id, .kind = AG_REDRAW };
        }
    }
    return (struct ag_event){ 0 };
}

static struct ag_event next_event(int64_t timeout_ms)
{
    free(delivered);
    delivered = NULL;
    ag_a11y_pump();
    int64_t deadline_us = -1;
    if (timeout_ms > 0) {
        int64_t start_us = ag_monotonic_us();
        deadline_us = (timeout_ms > (INT64_MAX - start_us) / 1000) ? INT64_MAX : start_us + timeout_ms * 1000;
    }
    for (;;) {
        if (head) {
            struct event_node *node = head;
            struct ag_event result = node->value;
            head = node->next;
            if (!head) tail = NULL;
            if (node->length) delivered = node;
            else free(node);
            return result;
        }
        if (event_allocation_failed) {
            event_allocation_failed = false;
            return (struct ag_event){ .kind = AG_UNAVAILABLE };
        }
        int64_t now_us = ag_monotonic_us();
        int64_t pace_wait_us = -1;
        if (has_ready_window_work(now_us, &pace_wait_us)) {
            return take_ready_window_event(now_us);
        }
        if (timeout_ms == 0 && resize_awaiting_present) return (struct ag_event){ 0 };
        if (!connect_display()) return (struct ag_event){ .kind = AG_UNAVAILABLE };
        if (timeout_ms != 0) resize_awaiting_present = false;

        int64_t pump_ms = timeout_ms;
        if (timeout_ms > 0) {
            int64_t rem_us = deadline_us - now_us;
            if (rem_us <= 0) return (struct ag_event){ 0 };
            pump_ms = (rem_us + 999) / 1000;
        }
        if (pace_wait_us > 0) {
            int64_t pace_ms = (pace_wait_us + 999) / 1000;
            if (timeout_ms == 0) {
                pump_ms = 0;
            } else if (pump_ms < 0 || pace_ms < pump_ms) {
                pump_ms = pace_ms;
            }
        }
        int rc = backend->pump(pump_ms);
        if (rc < 0) return (struct ag_event){ .kind = rc };
        ag_a11y_pump();
        if (timeout_ms == 0) {
            if (head) continue;
            if (event_allocation_failed) continue;
            now_us = ag_monotonic_us();
            if (has_ready_window_work(now_us, NULL)) return take_ready_window_event(now_us);
            return (struct ag_event){ 0 };
        }
        if (timeout_ms > 0 && !head && !event_allocation_failed) {
            now_us = ag_monotonic_us();
            if (has_ready_window_work(now_us, NULL)) return take_ready_window_event(now_us);
            if (now_us >= deadline_us) return (struct ag_event){ 0 };
        }
    }
}

const char *ag_event_data(int64_t offset)
{
    if (offset < 0 || !delivered || (uint64_t)offset >= delivered->length) return NULL;
    return delivered->bytes + offset;
}

struct ag_event ag_next_event(int64_t timeout_ms)
{
    if (event_run_active) return (struct ag_event){ .kind = AG_INVALID };
    return next_event(timeout_ms);
}

int32_t ag_begin_event_run(void)
{
    if (event_run_active) return AG_INVALID;
    if (!connect_display()) return AG_UNAVAILABLE;
    if (backend->begin_event_run) {
        int rc = backend->begin_event_run();
        if (rc < 0) return rc;
    }
    event_run_active = true;
    return 0;
}

struct ag_event ag_run_next_event(void)
{
    if (!event_run_active) return (struct ag_event){ .kind = AG_INVALID };
    return next_event(-1);
}

void ag_end_event_run(void)
{
    if (!event_run_active) return;
    if (backend->end_event_run) backend->end_event_run();
    free(delivered);
    delivered = NULL;
    event_run_active = false;
}

int32_t ag_begin_frame(int64_t id)
{
    struct ag_window *w = find_window(id);
    if (!w) return AG_CLOSED;
    if ((double)w->width * w->scale > 32767 || (double)w->height * w->scale > 32767) return AG_RENDER;
    int width = ag_pixels(w->width, w->scale), height = ag_pixels(w->height, w->scale);
    if (!ag_renderer_is_gpu() || !w->native_handle) {
        size_t count = (size_t)width * height;
        if (width != w->frame_width || height != w->frame_height) {
            uint32_t *frame = realloc(w->frame, count * sizeof *frame);
            if (!frame) return AG_RENDER;
            w->frame = frame;
            w->frame_width = width;
            w->frame_height = height;
        }
    }
    bool uses_gpu = false;
    int32_t rc = ag_renderer_begin_window(id, w->native_display, w->native_handle, w->surface_kind,
                                          w->frame, width, height, w->scale, &uses_gpu);
    if (rc == 0 && !uses_gpu && !w->frame) {
        size_t count = (size_t)width * height;
        uint32_t *frame = malloc(count * sizeof *frame);
        if (!frame) {
            ag_renderer_cancel(id);
            return AG_RENDER;
        }
        w->frame = frame;
        w->frame_width = width;
        w->frame_height = height;
        ag_renderer_cancel(id);
        rc = ag_renderer_begin_window(id, w->native_display, w->native_handle, w->surface_kind,
                                      w->frame, width, height, w->scale, &uses_gpu);
    }
    return rc;
}

/* Negative ID reserved for the offscreen renderer. Window IDs are positive. */
int32_t ag_begin_offscreen(int32_t width, int32_t height)
{
    if (offscreen_frame || width <= 0 || height <= 0 || width > 32767 || height > 32767 ||
        (int64_t)width * height > 67108864) return AG_INVALID;
    size_t count = (size_t)width * height;
    uint32_t *pixels = calloc(count, sizeof *pixels);
    if (!pixels) return AG_RENDER;
    int32_t status = ag_renderer_begin(-1, pixels, width, height, 1.0f);
    if (status < 0) {
        free(pixels);
        return status;
    }
    offscreen_frame = pixels;
    offscreen_count = count;
    return 0;
}

static void free_offscreen(void)
{
    free(offscreen_frame);
    offscreen_frame = NULL;
    offscreen_count = 0;
}

int32_t ag_end_offscreen(uint8_t *rgba, int64_t byte_count)
{
    if (!offscreen_frame) return AG_INVALID;
    if (!rgba || byte_count != (int64_t)offscreen_count * 4) {
        ag_renderer_cancel(-1);
        free_offscreen();
        return AG_INVALID;
    }
    int32_t status = ag_renderer_end_offscreen(rgba, byte_count);
    free_offscreen();
    return status;
}

void ag_cancel_offscreen(void)
{
    if (offscreen_frame) {
        ag_renderer_cancel(-1);
        free_offscreen();
    }
}

int32_t ag_fill_rect(int64_t id, float x, float y, float width, float height,
                     float r, float g, float b, float a)
{
    struct ag_window *w = find_window(id);
    if (!w) return AG_CLOSED;
    if (!isfinite(x) || !isfinite(y) || !isfinite(width) || !isfinite(height) ||
        !isfinite(r) || !isfinite(g) || !isfinite(b) || !isfinite(a)) return AG_INVALID;
    return ag_renderer_fill_rect(id, x, y, width, height, r, g, b, a);
}

int32_t ag_end_frame(int64_t id)
{
    struct ag_window *w = find_window(id);
    if (!w) return AG_CLOSED;
    if (w->unconfigured) {
        ag_renderer_cancel(id);
        return 0;
    }
    if (w->visible && backend && backend->before_present) backend->before_present(w);
    ag_window_clamp_damage(w);
    bool has_damage = w->has_damage;
    int32_t dx = w->damage_x, dy = w->damage_y, dw = w->damage_w, dh = w->damage_h;
    bool gpu_presented = false;
    int rc = ag_renderer_end_window(id, w->visible, has_damage, dx, dy, dw, dh, &gpu_presented);
    if (rc < 0) return rc;
    w->needs_redraw = false;
    w->presented_once = true;
    w->bypass_pacing = false;
    w->last_present_us = ag_monotonic_us();
    ag_window_clear_damage(w);
    resize_awaiting_present = false;
    if (gpu_presented) {
        w->gpu_presented = true;
        return 0;
    }
    w->gpu_presented = false;
    uint32_t *previous = w->pixels;
    int previous_width = w->pixel_width, previous_height = w->pixel_height;
    w->pixels = w->frame;
    w->pixel_width = w->frame_width;
    w->pixel_height = w->frame_height;
    rc = w->visible ? backend->present(w) : 0;
    if (rc < 0) {
        w->pixels = previous;
        w->pixel_width = previous_width;
        w->pixel_height = previous_height;
    } else {
        w->frame = previous;
        w->frame_width = previous_width;
        w->frame_height = previous_height;
    }
    return rc;
}

int32_t ag_cancel_frame(int64_t id)
{
    return find_window(id) ? ag_renderer_cancel(id) : AG_CLOSED;
}
