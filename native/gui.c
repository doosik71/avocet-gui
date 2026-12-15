#include "backend.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

struct event_node {
    struct ag_event value;
    struct event_node *next;
};

static const struct ag_backend *backend;
static struct ag_window *windows;
static int64_t next_id = 1;
static struct event_node *head, *tail;
static bool event_allocation_failed;
static bool event_run_active;

bool ag_events_pending(void)
{
    return head || event_allocation_failed;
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

static struct ag_window *find_window(int64_t id)
{
    for (struct ag_window *w = windows; w; w = w->next) {
        if (w->id == id) return w;
    }
    return NULL;
}

void ag_input(struct ag_window *w, int kind, int action, int code, int modifiers,
              int raw_key, float x, float y, float dx, float dy)
{
    struct event_node *node = malloc(sizeof *node);
    if (!node) {
        event_allocation_failed = true;
        return;
    }
    *node = (struct event_node){ .value = { w->id, kind, action, code, modifiers, raw_key, x, y, dx, dy } };
    if (tail) tail->next = node;
    else head = node;
    tail = node;
}

void ag_emit(struct ag_window *w, int kind, float x, float y)
{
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
    ag_emit(w, AG_RESIZED, width, height);
    ag_emit(w, AG_REDRAW, 0, 0);
}

void ag_scale(struct ag_window *w, float scale)
{
    if (scale == w->scale) return;
    w->scale = scale;
    ag_emit(w, AG_SCALE, scale, 0);
    ag_emit(w, AG_REDRAW, 0, 0);
}

void ag_focus(struct ag_window *w, bool focused)
{
    if (w->focused == focused) return;
    w->focused = focused;
    ag_emit(w, focused ? AG_FOCUSED : AG_UNFOCUSED, 0, 0);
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

int64_t ag_add_window(const char *title, float width, float height, float min_width, float min_height,
                float max_width, float max_height, int32_t resizable, int32_t decorations,
                int32_t visible, int32_t fullscreen)
{
    if (!title || !size_valid(width, height) ||
        ((min_width != 0 || min_height != 0) && !size_valid(min_width, min_height)) ||
        ((max_width != 0 || max_height != 0) && !size_valid(max_width, max_height)) ||
        (max_width && (min_width > max_width || min_height > max_height))) return AG_INVALID;
    if (!connect_display()) return AG_UNAVAILABLE;
    if (next_id == INT64_MAX) return AG_UNAVAILABLE;
    struct ag_window *w = calloc(1, sizeof *w);
    if (!w) return AG_UNAVAILABLE;
    *w = (struct ag_window){
        .id = next_id++,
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
    ag_emit(w, AG_OPENED, 0, 0);
    ag_emit(w, AG_RESIZED, w->width, w->height);
    if (w->focused) ag_emit(w, AG_FOCUSED, 0, 0);
    if (w->visible) ag_emit(w, AG_REDRAW, 0, 0);
    return w->id;
}

int32_t ag_close(int64_t id)
{
    struct ag_window **link = &windows;
    while (*link && (*link)->id != id) link = &(*link)->next;
    if (!*link) return AG_CLOSED;
    struct ag_window *w = *link;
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

float ag_scale_factor(int64_t id)
{
    struct ag_window *w = find_window(id);
    return w ? w->scale : AG_CLOSED;
}

static struct ag_event next_event(int64_t timeout_ms)
{
    if (!head && !event_allocation_failed) {
        if (!connect_display()) return (struct ag_event){ .kind = AG_UNAVAILABLE };
        int rc = backend->pump(timeout_ms);
        if (rc < 0) return (struct ag_event){ .kind = rc };
    }
    if (head) {
        struct event_node *node = head;
        struct ag_event result = node->value;
        head = node->next;
        if (!head) tail = NULL;
        free(node);
        return result;
    }
    if (event_allocation_failed) {
        event_allocation_failed = false;
        return (struct ag_event){ .kind = AG_UNAVAILABLE };
    }
    return (struct ag_event){ 0 };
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
    event_run_active = false;
}

int32_t ag_begin_frame(int64_t id)
{
    struct ag_window *w = find_window(id);
    if (!w) return AG_CLOSED;
    if ((double)w->width * w->scale > 32767 || (double)w->height * w->scale > 32767) return AG_RENDER;
    int width = ag_pixels(w->width, w->scale), height = ag_pixels(w->height, w->scale);
    size_t count = (size_t)width * height;
    if (width != w->frame_width || height != w->frame_height) {
        uint32_t *frame = realloc(w->frame, count * sizeof *frame);
        if (!frame) return AG_RENDER;
        w->frame = frame;
        w->frame_width = width;
        w->frame_height = height;
    }
    memset(w->frame, 0, count * sizeof *w->frame);
    return 0;
}

static int edge(double px, int limit)
{
    if (px <= 0) return 0;
    if (px >= limit) return limit;
    return (int)(px + 0.5);
}

static unsigned channel(float value)
{
    if (value <= 0) return 0;
    if (value >= 1) return 255;
    return (unsigned)(value * 255 + 0.5f);
}

static unsigned blend(unsigned src, unsigned dst, unsigned alpha)
{
    return (src * alpha + dst * (255 - alpha) + 127) / 255;
}

int32_t ag_fill_rect(int64_t id, float x, float y, float width, float height,
                     float r, float g, float b, float a)
{
    struct ag_window *w = find_window(id);
    if (!w) return AG_CLOSED;
    if (!w->frame || !isfinite(x) || !isfinite(y) || !isfinite(width) || !isfinite(height) ||
        !isfinite(r) || !isfinite(g) || !isfinite(b) || !isfinite(a)) return AG_INVALID;
    if (width <= 0 || height <= 0) return 0;
    int left = edge((double)x * w->scale, w->frame_width);
    int top = edge((double)y * w->scale, w->frame_height);
    int right = edge(((double)x + width) * w->scale, w->frame_width);
    int bottom = edge(((double)y + height) * w->scale, w->frame_height);
    unsigned red = channel(r), green = channel(g), blue = channel(b), alpha = channel(a);
    uint32_t solid = (red << 16) | (green << 8) | blue;
    for (int row = top; row < bottom; ++row) {
        uint32_t *line = w->frame + (size_t)row * w->frame_width;
        for (int col = left; col < right; ++col) {
            uint32_t dst = line[col];
            line[col] = alpha == 255 ? solid :
                (blend(red, (dst >> 16) & 255, alpha) << 16) |
                (blend(green, (dst >> 8) & 255, alpha) << 8) |
                blend(blue, dst & 255, alpha);
        }
    }
    return 0;
}

int32_t ag_end_frame(int64_t id)
{
    struct ag_window *w = find_window(id);
    if (!w) return AG_CLOSED;
    uint32_t *previous = w->pixels;
    int previous_width = w->pixel_width, previous_height = w->pixel_height;
    w->pixels = w->frame;
    w->pixel_width = w->frame_width;
    w->pixel_height = w->frame_height;
    int rc = w->visible ? backend->present(w) : 0;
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
