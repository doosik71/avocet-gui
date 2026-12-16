#ifndef AVOGUI_BACKEND_H
#define AVOGUI_BACKEND_H

#include "avogui.h"
#include <stdbool.h>
#include <stddef.h>

struct ag_window {
    int64_t id;
    struct ag_window *next;
    void *platform;
    void *native_display;
    uintptr_t native_handle;
    int32_t surface_kind;
    bool gpu_presented;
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
};

extern const struct ag_backend ag_win32;
extern const struct ag_backend ag_wayland;
extern const struct ag_backend ag_x11;

const struct ag_backend *ag_active_backend(void);
int ag_pixels(float logical, float scale);
bool ag_events_pending(void);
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

#endif
