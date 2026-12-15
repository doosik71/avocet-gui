#include "backend.h"
#include <time.h>
#include <xkbcommon/xkbcommon-keysyms.h>

int64_t ag_linux_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * INT64_C(1000) + ts.tv_nsec / 1000000;
}

int ag_linux_keysym(uint32_t key)
{
    if (key >= XKB_KEY_a && key <= XKB_KEY_z) return AG_KEY_A + (int)(key - XKB_KEY_a);
    if (key >= XKB_KEY_A && key <= XKB_KEY_Z) return AG_KEY_A + (int)(key - XKB_KEY_A);
    if (key >= XKB_KEY_0 && key <= XKB_KEY_9) return AG_KEY_DIGIT0 + (int)(key - XKB_KEY_0);
    if (key >= XKB_KEY_F1 && key <= XKB_KEY_F24) return AG_KEY_F1 + (int)(key - XKB_KEY_F1);
    switch (key) {
    case XKB_KEY_Up: return AG_KEY_UP_ARROW;
    case XKB_KEY_Down: return AG_KEY_DOWN_ARROW;
    case XKB_KEY_Left: return AG_KEY_LEFT_ARROW;
    case XKB_KEY_Right: return AG_KEY_RIGHT_ARROW;
    case XKB_KEY_Home: return AG_KEY_HOME;
    case XKB_KEY_End: return AG_KEY_END;
    case XKB_KEY_Page_Up: return AG_KEY_PAGE_UP;
    case XKB_KEY_Page_Down: return AG_KEY_PAGE_DOWN;
    case XKB_KEY_BackSpace: return AG_KEY_BACKSPACE;
    case XKB_KEY_Delete: return AG_KEY_DELETE;
    case XKB_KEY_Insert: return AG_KEY_INSERT;
    case XKB_KEY_Tab: return AG_KEY_TAB;
    case XKB_KEY_Return:
    case XKB_KEY_KP_Enter: return AG_KEY_ENTER;
    case XKB_KEY_Escape: return AG_KEY_ESCAPE;
    case XKB_KEY_space: return AG_KEY_SPACE;
    case XKB_KEY_minus: return AG_KEY_MINUS;
    case XKB_KEY_equal: return AG_KEY_EQUAL;
    case XKB_KEY_bracketleft: return AG_KEY_LEFT_BRACKET;
    case XKB_KEY_bracketright: return AG_KEY_RIGHT_BRACKET;
    case XKB_KEY_backslash: return AG_KEY_BACKSLASH;
    case XKB_KEY_semicolon: return AG_KEY_SEMICOLON;
    case XKB_KEY_apostrophe: return AG_KEY_QUOTE;
    case XKB_KEY_comma: return AG_KEY_COMMA;
    case XKB_KEY_period: return AG_KEY_PERIOD;
    case XKB_KEY_slash: return AG_KEY_SLASH;
    case XKB_KEY_grave: return AG_KEY_BACKTICK;
    case XKB_KEY_Shift_L:
    case XKB_KEY_Shift_R: return AG_KEY_SHIFT;
    case XKB_KEY_Control_L:
    case XKB_KEY_Control_R: return AG_KEY_CONTROL;
    case XKB_KEY_Alt_L:
    case XKB_KEY_Alt_R:
    case XKB_KEY_ISO_Level3_Shift: return AG_KEY_ALT;
    case XKB_KEY_Super_L:
    case XKB_KEY_Super_R: return AG_KEY_SUPER;
    case XKB_KEY_Caps_Lock: return AG_KEY_CAPS_LOCK;
    case XKB_KEY_Num_Lock: return AG_KEY_NUM_LOCK;
    case XKB_KEY_Scroll_Lock: return AG_KEY_SCROLL_LOCK;
    case XKB_KEY_Print: return AG_KEY_PRINT_SCREEN;
    case XKB_KEY_Pause: return AG_KEY_PAUSE;
    default: return 0;
    }
}
