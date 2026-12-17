#ifndef AVOGUI_H
#define AVOGUI_H

#include <stdint.h>

#define AG_UNSUPPORTED -1
#define AG_INVALID -2
#define AG_CLOSED -3
#define AG_UNAVAILABLE -4
#define AG_IO -5
#define AG_RENDER -6
#define AG_DECODE -7

#define AG_OPENED 1
#define AG_CLOSE_REQUESTED 2
#define AG_CLOSED_EVENT 3
#define AG_FOCUSED 4
#define AG_UNFOCUSED 5
#define AG_REDRAW 6
#define AG_RESIZED 7
#define AG_MOVED 8
#define AG_SCALE 9
#define AG_POINTER 10
#define AG_SCROLL 11
#define AG_KEY 12
#define AG_THEME_CHANGED 13
#define AG_TEXT_INPUT 14
#define AG_IME_START 15
#define AG_IME_UPDATE 16
#define AG_IME_COMMIT 17
#define AG_IME_CANCEL 18
#define AG_FILES_DROPPED 19
#define AG_GESTURE 20

#define AG_CURSOR_DEFAULT 0
#define AG_CURSOR_POINTER 1
#define AG_CURSOR_TEXT 2
#define AG_CURSOR_CROSSHAIR 3
#define AG_CURSOR_MOVE 4
#define AG_CURSOR_RESIZE_HORIZONTAL 5
#define AG_CURSOR_RESIZE_VERTICAL 6
#define AG_CURSOR_RESIZE_DOWN 7
#define AG_CURSOR_RESIZE_UP 8
#define AG_CURSOR_NOT_ALLOWED 9
#define AG_CURSOR_WAIT 10
#define AG_CURSOR_HIDDEN 11

#define AG_POINTER_ENTER 0
#define AG_POINTER_MOVE 1
#define AG_POINTER_DOWN 2
#define AG_POINTER_UP 3
#define AG_POINTER_LEAVE 4
#define AG_POINTER_CANCEL 5

#define AG_PRIMARY 1
#define AG_SECONDARY 2
#define AG_MIDDLE 3
#define AG_BACK 4
#define AG_FORWARD 5

#define AG_KEY_DOWN 0
#define AG_KEY_REPEAT 1
#define AG_KEY_UP 2

#define AG_SHIFT 1
#define AG_CONTROL 2
#define AG_ALT 4
#define AG_SUPER 8

/* Keep the order in sync with the key table in event.avo. Zero is unknown. */
#define AG_KEY_A 1
#define AG_KEY_DIGIT0 27
#define AG_KEY_F1 37
#define AG_KEY_UP_ARROW 61
#define AG_KEY_DOWN_ARROW 62
#define AG_KEY_LEFT_ARROW 63
#define AG_KEY_RIGHT_ARROW 64
#define AG_KEY_HOME 65
#define AG_KEY_END 66
#define AG_KEY_PAGE_UP 67
#define AG_KEY_PAGE_DOWN 68
#define AG_KEY_BACKSPACE 69
#define AG_KEY_DELETE 70
#define AG_KEY_INSERT 71
#define AG_KEY_TAB 72
#define AG_KEY_ENTER 73
#define AG_KEY_ESCAPE 74
#define AG_KEY_SPACE 75
#define AG_KEY_MINUS 76
#define AG_KEY_EQUAL 77
#define AG_KEY_LEFT_BRACKET 78
#define AG_KEY_RIGHT_BRACKET 79
#define AG_KEY_BACKSLASH 80
#define AG_KEY_SEMICOLON 81
#define AG_KEY_QUOTE 82
#define AG_KEY_COMMA 83
#define AG_KEY_PERIOD 84
#define AG_KEY_SLASH 85
#define AG_KEY_BACKTICK 86
#define AG_KEY_SHIFT 87
#define AG_KEY_CONTROL 88
#define AG_KEY_ALT 89
#define AG_KEY_SUPER 90
#define AG_KEY_CAPS_LOCK 91
#define AG_KEY_NUM_LOCK 92
#define AG_KEY_SCROLL_LOCK 93
#define AG_KEY_PRINT_SCREEN 94
#define AG_KEY_PAUSE 95

struct ag_event {
    int64_t window;
    int32_t kind;
    int32_t action;
    int32_t code;
    int32_t modifiers;
    int32_t raw_key;
    float x;
    float y;
    float dx;
    float dy;
};

#ifdef __cplusplus
extern "C" {
#endif

int64_t ag_add_window(const char *title, float width, float height, float min_width, float min_height,
                float max_width, float max_height, int32_t resizable, int32_t decorations,
                int32_t visible, int32_t fullscreen);
int64_t ag_add_child_window(int64_t parent_id, int32_t modal, const char *title, float width, float height,
                float min_width, float min_height, float max_width, float max_height,
                int32_t resizable, int32_t decorations, int32_t visible, int32_t fullscreen);
int32_t ag_close(int64_t id);
int32_t ag_set_title(int64_t id, const char *title);
int32_t ag_set_size(int64_t id, float width, float height);
int32_t ag_set_position(int64_t id, float x, float y);
int32_t ag_set_fullscreen(int64_t id, int32_t enabled);
int32_t ag_set_minimized(int64_t id, int32_t enabled);
int32_t ag_set_visible(int64_t id, int32_t visible);
int32_t ag_is_focused(int64_t id);
int32_t ag_take_modal_attention(int64_t id);
float ag_scale_factor(int64_t id);
int32_t ag_request_redraw(int64_t id);
int32_t ag_system_dark(void);
int32_t ag_set_cursor(int64_t id, int32_t cursor);
/* A zero-sized area clears the editor's IME association. */
int32_t ag_set_ime_area(int64_t id, float x, float y, float width, float height);

struct ag_event ag_next_event(int64_t timeout_ms);
int32_t ag_begin_event_run(void);
struct ag_event ag_run_next_event(void);
void ag_end_event_run(void);
/* Valid until the next event is read or the run ends. Drop paths are packed NUL-terminated strings. */
/* Owned by the event queue until the next receive or end of the event run. */
const char *ag_event_data(int64_t offset);

int32_t ag_clipboard_read_text(void);
const char *ag_clipboard_text(void);
int32_t ag_clipboard_write_text(const char *text);
int32_t ag_clipboard_read_image(int64_t *width, int64_t *height);
int32_t ag_clipboard_image(uint8_t *pixels, int64_t length);
int32_t ag_clipboard_write_image(int64_t width, int64_t height, const uint8_t *pixels, int64_t length);
void ag_clipboard_release(void);

int32_t ag_begin_frame(int64_t id);
int32_t ag_begin_offscreen(int32_t width, int32_t height);
int32_t ag_end_offscreen(uint8_t *rgba, int64_t byte_count);
void ag_cancel_offscreen(void);
int32_t ag_fill_rect(int64_t id, float x, float y, float width, float height,
                     float r, float g, float b, float a);
int32_t ag_renderer_set_solid_fill(int64_t window, float r, float g, float b, float a);
int32_t ag_renderer_fill_rect_current(int64_t window, float x, float y, float width, float height);
int32_t ag_renderer_fill_rects_batch(int64_t window, const float *rects, int64_t count);
const char *ag_renderer_name(void);
int32_t ag_renderer_copy_fill_to_stroke(int64_t window);
int32_t ag_renderer_set_linear_fill(int64_t window, float x0, float y0, float x1, float y1,
                                    const float *stops, int64_t stop_count);
int32_t ag_renderer_set_radial_fill(int64_t window, float cx, float cy, float radius,
                                    const float *stops, int64_t stop_count);
int32_t ag_renderer_fill_rounded_rect(int64_t window, float x, float y, float width, float height, float radius);
int32_t ag_renderer_fill_path(int64_t window, const int32_t *verbs, int64_t verb_count,
                              const float *coords, int64_t coord_count, int32_t fill_rule);
int32_t ag_renderer_draw_shadow(int64_t window, const int32_t *verbs, int64_t verb_count,
                                const float *coords, int64_t coord_count,
                                float offset_x, float offset_y, float blur, float spread,
                                float r, float g, float b, float a);
int32_t ag_renderer_stroke_path(int64_t window, const int32_t *verbs, int64_t verb_count,
                                const float *coords, int64_t coord_count, float width, int32_t cap,
                                int32_t join, float miter_limit, const float *dashes,
                                int64_t dash_count, float dash_offset);
int32_t ag_renderer_push_clip(int64_t window, float x, float y, float width, float height);
int32_t ag_renderer_pop_clip(int64_t window);
int32_t ag_renderer_push_transform(int64_t window, float xx, float xy, float yx, float yy, float dx, float dy);
int32_t ag_renderer_pop_transform(int64_t window);
int32_t ag_renderer_push_layer(int64_t window, float opacity);
int32_t ag_renderer_pop_layer(int64_t window);
int32_t ag_renderer_draw_image(int64_t window, int64_t image_width, int64_t image_height,
                               const uint8_t *rgba, int64_t byte_count,
                               float x, float y, float width, float height);
int32_t ag_text_load_font(const char *path, int64_t *identity_out);
int32_t ag_text_measure_spans(const char *content, int64_t content_bytes, const int64_t *span_lengths,
                              const char *families, int64_t family_bytes, const int64_t *family_lengths,
                              const int64_t *font_ids, const int32_t *attributes, const float *values,
                              int64_t span_count, float max_width, int32_t has_max_width,
                              float *width_out, float *height_out, float *baseline_out, int64_t *lines_out);
int32_t ag_renderer_draw_text(int64_t window, float x, float y, float width, float height,
                              const char *content, int64_t content_bytes, const int64_t *span_lengths,
                              const char *families, int64_t family_bytes, const int64_t *family_lengths,
                              const int64_t *font_ids, const int32_t *attributes, const float *values,
                              int64_t span_count);
int32_t ag_end_frame(int64_t id);
int32_t ag_cancel_frame(int64_t id);

#define AG_IMAGE_AUTO 0
#define AG_IMAGE_PNG 1
#define AG_IMAGE_JPEG 2
#define AG_IMAGE_SVG 3
int32_t ag_image_dimensions(const uint8_t *data, int64_t byte_count, int32_t format,
                            int64_t requested_width, int64_t requested_height,
                            int64_t *width_out, int64_t *height_out);
int32_t ag_image_decode_rgba(const uint8_t *data, int64_t byte_count, int32_t format,
                             int64_t width, int64_t height, uint8_t *pixels, int64_t pixel_count);

/* Monitor enumeration (M8). */
int32_t ag_monitors_refresh(void);
const char *ag_monitor_name(int32_t index);
int32_t ag_monitor_info(int32_t index, float *bx, float *by, float *bw, float *bh,
                        float *wx, float *wy, float *ww, float *wh,
                        float *scale, int32_t *primary);

/* Native OS dialogs (M8). */
#define AG_DIALOG_INFO 0
#define AG_DIALOG_WARNING 1
#define AG_DIALOG_ERROR 2
#define AG_DIALOG_QUESTION 3

#define AG_DIALOG_BTN_OK 0
#define AG_DIALOG_BTN_OK_CANCEL 1
#define AG_DIALOG_BTN_YES_NO 2

#define AG_DIALOG_OK 1
#define AG_DIALOG_YES 2
#define AG_DIALOG_NO 3
#define AG_DIALOG_CANCEL 4

int32_t ag_dialog_open_files(int64_t parent_id, const char *title, const char *initial_dir,
                             const char *filters_packed, int64_t filters_len,
                             int32_t multiple, int32_t directories);
int32_t ag_dialog_save_file(int64_t parent_id, const char *title, const char *initial_dir,
                            const char *suggested_name, const char *filters_packed,
                            int64_t filters_len);
int32_t ag_dialog_show_message(int64_t parent_id, const char *title, const char *message,
                               int32_t kind, int32_t buttons);
const char *ag_dialog_result(int64_t offset);
void ag_dialog_release(void);

/* Accessibility tree and platform bridge (M8: Win32 UIA / Linux AT-SPI2). */
#define AG_A11Y_ROLE_WINDOW 0
#define AG_A11Y_ROLE_PANEL 1
#define AG_A11Y_ROLE_TEXT 2
#define AG_A11Y_ROLE_IMAGE 3
#define AG_A11Y_ROLE_BUTTON 4
#define AG_A11Y_ROLE_CHECKBOX 5
#define AG_A11Y_ROLE_RADIO 6
#define AG_A11Y_ROLE_TEXT_INPUT 7
#define AG_A11Y_ROLE_PROGRESS 8
#define AG_A11Y_ROLE_SEPARATOR 9
#define AG_A11Y_ROLE_TAB_LIST 10
#define AG_A11Y_ROLE_TAB 11
#define AG_A11Y_ROLE_TREE 12
#define AG_A11Y_ROLE_TREE_ITEM 13
#define AG_A11Y_ROLE_MENU_BAR 14
#define AG_A11Y_ROLE_MENU 15
#define AG_A11Y_ROLE_MENU_ITEM 16
#define AG_A11Y_ROLE_DIALOG 17
#define AG_A11Y_ROLE_TOOLTIP 18
#define AG_A11Y_ROLE_ALERT 19
#define AG_A11Y_ROLE_LIST 20
#define AG_A11Y_ROLE_LIST_ITEM 21
#define AG_A11Y_ROLE_TABLE 22
#define AG_A11Y_ROLE_CANVAS 23
#define AG_A11Y_ROLE_SCROLL_AREA 24
#define AG_A11Y_ROLE_GROUP 25

#define AG_A11Y_STATE_ENABLED 1u
#define AG_A11Y_STATE_FOCUSABLE 2u
#define AG_A11Y_STATE_FOCUSED 4u
#define AG_A11Y_STATE_SELECTED 8u
#define AG_A11Y_STATE_CHECKABLE 16u
#define AG_A11Y_STATE_CHECKED 32u
#define AG_A11Y_STATE_EXPANDABLE 64u
#define AG_A11Y_STATE_EXPANDED 128u
#define AG_A11Y_STATE_MODAL 256u
#define AG_A11Y_STATE_READONLY 512u
#define AG_A11Y_STATE_MULTILINE 1024u

#define AG_A11Y_ACTION_NONE 0
#define AG_A11Y_ACTION_INVOKE 1
#define AG_A11Y_ACTION_FOCUS 2

int32_t ag_a11y_begin(int64_t window_id);
int32_t ag_a11y_push_node(int64_t window_id, int32_t id, int32_t parent_id, int32_t role,
                          const char *name, const char *value,
                          float x, float y, float w, float h, uint32_t state_flags);
int32_t ag_a11y_commit(int64_t window_id, int32_t focused_id);
int32_t ag_a11y_poll_action(int64_t window_id, int32_t *node_id_out, int32_t *action_out);
int32_t ag_a11y_node_count(int64_t window_id);
int32_t ag_a11y_focused_node(int64_t window_id);
const char *ag_a11y_backend_name(void);

#ifdef __cplusplus
}
#endif

#endif
