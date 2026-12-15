#ifndef AVOGUI_H
#define AVOGUI_H

#include <stdint.h>

#define AG_UNSUPPORTED -1
#define AG_INVALID -2
#define AG_CLOSED -3
#define AG_UNAVAILABLE -4
#define AG_IO -5
#define AG_RENDER -6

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

int64_t ag_add_window(const char *title, float width, float height, float min_width, float min_height,
                float max_width, float max_height, int32_t resizable, int32_t decorations,
                int32_t visible, int32_t fullscreen);
int32_t ag_close(int64_t id);
int32_t ag_set_title(int64_t id, const char *title);
int32_t ag_set_size(int64_t id, float width, float height);
int32_t ag_set_position(int64_t id, float x, float y);
int32_t ag_set_fullscreen(int64_t id, int32_t enabled);
int32_t ag_set_minimized(int64_t id, int32_t enabled);
int32_t ag_set_visible(int64_t id, int32_t visible);
int32_t ag_is_focused(int64_t id);
float ag_scale_factor(int64_t id);

struct ag_event ag_next_event(int64_t timeout_ms);
int32_t ag_begin_event_run(void);
struct ag_event ag_run_next_event(void);
void ag_end_event_run(void);

int32_t ag_begin_frame(int64_t id);
int32_t ag_fill_rect(int64_t id, float x, float y, float width, float height,
                     float r, float g, float b, float a);
int32_t ag_end_frame(int64_t id);

#endif
