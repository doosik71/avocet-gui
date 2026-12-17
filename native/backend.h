#ifndef AVOGUI_BACKEND_H
#define AVOGUI_BACKEND_H

#include "avogui.h"
#include <stdbool.h>
#include <stddef.h>

struct ag_monitor {
    char *name;
    float bx, by, bw, bh;
    float wx, wy, ww, wh;
    float scale;
    bool primary;
};

struct ag_window {
    int64_t id;
    int64_t parent_id;
    bool modal;
    struct ag_window *next;
    void *platform;
    void *native_display;
    uintptr_t native_handle;
    int32_t surface_kind;
    bool gpu_presented;
    bool unconfigured;
    bool attention_pending;
    bool needs_resize_event;
    bool needs_redraw;
    bool has_damage;
    bool presented_once;
    bool bypass_pacing;
    int32_t damage_x, damage_y, damage_w, damage_h;
    int64_t last_present_us;
    float width, height, scale;
    float min_width, min_height, max_width, max_height;
    bool resizable, decorations, visible, fullscreen, focused;
    uint32_t *pixels;
    int pixel_width, pixel_height;
    uint32_t *frame;
    int frame_width, frame_height;
};

struct ag_backend {
    bool (*connect)(void);
    int (*open)(struct ag_window *, const char *title);
    int (*close)(struct ag_window *);
    int (*title)(struct ag_window *, const char *);
    int (*size)(struct ag_window *, float, float);
    int (*position)(struct ag_window *, float, float);
    int (*fullscreen)(struct ag_window *, bool);
    int (*minimize)(struct ag_window *, bool);
    int (*show)(struct ag_window *, bool);
    int (*pump)(int64_t timeout_ms);
    int (*present)(struct ag_window *);
    int (*begin_event_run)(void);
    void (*end_event_run)(void);
    int (*cursor)(struct ag_window *, int32_t);
    int (*ime_area)(struct ag_window *, float, float, float, float);
    int (*clipboard_read_text)(char **text_out);
    int (*clipboard_write_text)(const char *text);
    int (*clipboard_read_png)(uint8_t **png_out, size_t *size_out);
    int (*clipboard_write_png)(const uint8_t *png, size_t size);
    int (*monitors)(struct ag_monitor **out, int32_t *count_out);
    int (*export_handle)(struct ag_window *, char *buf, size_t cap);
    void (*before_present)(struct ag_window *);
    int64_t (*redraw_wait_us)(struct ag_window *, int64_t now_us);
};

extern const struct ag_backend ag_win32;
extern const struct ag_backend ag_wayland;
extern const struct ag_backend ag_x11;

const struct ag_backend *ag_active_backend(void);
struct ag_window *ag_find_window(int64_t id);
struct ag_window *ag_window_modal_child(int64_t id);
bool ag_window_has_modal_child(int64_t id);
#define AG_FRAME_INTERVAL_US 16667

int64_t ag_monotonic_us(void);
void ag_request_modal_attention(struct ag_window *modal);
void ag_window_add_damage(struct ag_window *w, int32_t x, int32_t y, int32_t width, int32_t height);
void ag_window_add_damage_logical(struct ag_window *w, float x, float y, float width, float height);
void ag_window_damage_all(struct ag_window *w);
void ag_window_clamp_damage(struct ag_window *w);
void ag_window_clear_damage(struct ag_window *w);
void ag_free_monitors(struct ag_monitor *list, int32_t count);
int ag_pixels(float logical, float scale);
bool ag_events_pending(void);
int64_t ag_next_pace_wait_ms(void);
void ag_resize(struct ag_window *, float width, float height);
void ag_scale(struct ag_window *, float scale);
void ag_focus(struct ag_window *, bool focused);
void ag_emit(struct ag_window *, int kind, float x, float y);
void ag_input(struct ag_window *, int kind, int action, int code, int modifiers,
              int raw_key, float x, float y, float dx, float dy);
void ag_payload(struct ag_event, const char *bytes, size_t length);
int ag_linux_keysym(uint32_t keysym);
int64_t ag_linux_ms(void);
void ag_linux_emit_uri_list(struct ag_window *w, float x, float y, const char *data, size_t length);
char *ag_linux_decode_file_uri(const char *uri, size_t len);
void ag_a11y_window_opened(struct ag_window *w, const char *title);
void ag_a11y_window_closed(int64_t window_id);
void ag_a11y_window_focus(int64_t window_id, bool focused);
void ag_a11y_pump(void);

#endif
