#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <windowsx.h>
#include <imm.h>
#include <shellapi.h>
#include "backend.h"
#include "a11y.h"
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

static const wchar_t window_class[] = L"AvocetGUI.Window";

int32_t ag_system_dark(void)
{
    DWORD light = 1, size = sizeof light;
    LSTATUS status = RegGetValueW(HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"AppsUseLightTheme", RRF_RT_REG_DWORD, NULL, &light, &size);
    return status == ERROR_SUCCESS && light == 0;
}

struct win_window {
    HWND handle;
    DWORD style;
    WINDOWPLACEMENT placement;
    bool ready, inside, dragging;
    bool composing, cursor_hidden;
    wchar_t surrogate;
    HCURSOR cursor;
    double gesture_zoom, gesture_angle;
};

struct win_event_run {
    LPVOID app_fiber, pump_fiber;
    HWND sizing_window;
    int64_t timeout;
    int status;
    unsigned message_depth, sizing_depth;
    bool converted_thread, inside_message, stopping;
};

static struct win_event_run event_run;

static struct win_window *state(struct ag_window *w) { return w->platform; }

static wchar_t *wide(const char *utf8)
{
    int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8, -1, NULL, 0);
    if (!size) return NULL;
    wchar_t *result = malloc((size_t)size * sizeof *result);
    if (result && !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8, -1, result, size)) {
        free(result);
        return NULL;
    }
    return result;
}

static int modifiers(void)
{
    return ((GetKeyState(VK_SHIFT) < 0) ? AG_SHIFT : 0) |
           ((GetKeyState(VK_CONTROL) < 0) ? AG_CONTROL : 0) |
           ((GetKeyState(VK_MENU) < 0) ? AG_ALT : 0) |
           ((GetKeyState(VK_LWIN) < 0 || GetKeyState(VK_RWIN) < 0) ? AG_SUPER : 0);
}

static int key_code(WPARAM key)
{
    if (key >= 'A' && key <= 'Z') return AG_KEY_A + (int)(key - 'A');
    if (key >= '0' && key <= '9') return AG_KEY_DIGIT0 + (int)(key - '0');
    if (key >= VK_F1 && key <= VK_F24) return AG_KEY_F1 + (int)(key - VK_F1);
    switch (key) {
    case VK_UP: return AG_KEY_UP_ARROW;
    case VK_DOWN: return AG_KEY_DOWN_ARROW;
    case VK_LEFT: return AG_KEY_LEFT_ARROW;
    case VK_RIGHT: return AG_KEY_RIGHT_ARROW;
    case VK_HOME: return AG_KEY_HOME;
    case VK_END: return AG_KEY_END;
    case VK_PRIOR: return AG_KEY_PAGE_UP;
    case VK_NEXT: return AG_KEY_PAGE_DOWN;
    case VK_BACK: return AG_KEY_BACKSPACE;
    case VK_DELETE: return AG_KEY_DELETE;
    case VK_INSERT: return AG_KEY_INSERT;
    case VK_TAB: return AG_KEY_TAB;
    case VK_RETURN: return AG_KEY_ENTER;
    case VK_ESCAPE: return AG_KEY_ESCAPE;
    case VK_SPACE: return AG_KEY_SPACE;
    case VK_OEM_MINUS: return AG_KEY_MINUS;
    case VK_OEM_PLUS: return AG_KEY_EQUAL;
    case VK_OEM_4: return AG_KEY_LEFT_BRACKET;
    case VK_OEM_6: return AG_KEY_RIGHT_BRACKET;
    case VK_OEM_5:
    case VK_OEM_102: return AG_KEY_BACKSLASH;
    case VK_OEM_1: return AG_KEY_SEMICOLON;
    case VK_OEM_7: return AG_KEY_QUOTE;
    case VK_OEM_COMMA: return AG_KEY_COMMA;
    case VK_OEM_PERIOD: return AG_KEY_PERIOD;
    case VK_OEM_2: return AG_KEY_SLASH;
    case VK_OEM_3: return AG_KEY_BACKTICK;
    case VK_SHIFT: return AG_KEY_SHIFT;
    case VK_CONTROL: return AG_KEY_CONTROL;
    case VK_MENU: return AG_KEY_ALT;
    case VK_LWIN:
    case VK_RWIN: return AG_KEY_SUPER;
    case VK_CAPITAL: return AG_KEY_CAPS_LOCK;
    case VK_NUMLOCK: return AG_KEY_NUM_LOCK;
    case VK_SCROLL: return AG_KEY_SCROLL_LOCK;
    case VK_SNAPSHOT: return AG_KEY_PRINT_SCREEN;
    case VK_PAUSE: return AG_KEY_PAUSE;
    default: return 0;
    }
}

static void pointer(struct ag_window *w, int action, int button, LPARAM lp)
{
    ag_input(w, AG_POINTER, action, button, modifiers(), 0,
             GET_X_LPARAM(lp) / w->scale, GET_Y_LPARAM(lp) / w->scale, 0, 0);
}

static RECT outer_rect(const struct ag_window *w, DWORD style, float width, float height)
{
    RECT result = { 0, 0, ag_pixels(width, w->scale), ag_pixels(height, w->scale) };
    AdjustWindowRectExForDpi(&result, style, FALSE, 0, (UINT)(w->scale * 96 + 0.5f));
    return result;
}

static void paint(struct ag_window *w, HWND hwnd)
{
    PAINTSTRUCT paint_info;
    HDC dc = BeginPaint(hwnd, &paint_info);
    if (w->gpu_presented) {
        /* GPU swapchain owns client-area presentation; avoid overwriting it with GDI. */
    } else if (w->pixels) {
        RECT rect;
        GetClientRect(hwnd, &rect);
        BITMAPINFO bitmap = { 0 };
        bitmap.bmiHeader.biSize = sizeof bitmap.bmiHeader;
        bitmap.bmiHeader.biWidth = w->pixel_width;
        bitmap.bmiHeader.biHeight = -w->pixel_height;
        bitmap.bmiHeader.biPlanes = 1;
        bitmap.bmiHeader.biBitCount = 32;
        bitmap.bmiHeader.biCompression = BI_RGB;
        StretchDIBits(dc, 0, 0, rect.right, rect.bottom, 0, 0, w->pixel_width, w->pixel_height,
                      w->pixels, &bitmap, DIB_RGB_COLORS, SRCCOPY);
    } else {
        FillRect(dc, &paint_info.rcPaint, (HBRUSH)GetStockObject(BLACK_BRUSH));
        if (state(w)->ready) {
            ag_window_add_damage(w, paint_info.rcPaint.left, paint_info.rcPaint.top,
                                 paint_info.rcPaint.right - paint_info.rcPaint.left,
                                 paint_info.rcPaint.bottom - paint_info.rcPaint.top);
        }
    }
    EndPaint(hwnd, &paint_info);
}


static char *utf8_from_wide(const wchar_t *text, int units, int *length)
{
    int bytes = units ? WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, units, NULL, 0, NULL, NULL) : 0;
    if (units && !bytes) return NULL;
    char *result = malloc((size_t)bytes + 1);
    if (!result) return NULL;
    if (bytes && !WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, units, result, bytes, NULL, NULL)) {
        free(result);
        return NULL;
    }
    result[bytes] = '\0';
    *length = bytes;
    return result;
}

static void emit_character(struct ag_window *w, uint32_t cp)
{
    if (cp < 32 || (cp >= 0x7F && cp <= 0x9F) || (cp >= 0xD800 && cp <= 0xDFFF) || cp > 0x10FFFF) return;
    wchar_t units[2];
    int count = 1;
    if (cp > 0xFFFF) {
        cp -= 0x10000;
        units[0] = (wchar_t)(0xD800 | (cp >> 10));
        units[1] = (wchar_t)(0xDC00 | (cp & 0x3FF));
        count = 2;
    } else {
        units[0] = (wchar_t)cp;
    }
    char buffer[4];
    int length = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, units, count, buffer, sizeof buffer, NULL, NULL);
    if (length > 0) ag_payload((struct ag_event){ .window = w->id, .kind = AG_TEXT_INPUT }, buffer, (size_t)length);
}

static void emit_utf16_unit(struct ag_window *w, wchar_t unit)
{
    struct win_window *win = state(w);
    if (unit >= 0xD800 && unit <= 0xDBFF) {
        win->surrogate = unit;
        return;
    }
    uint32_t cp = unit;
    if (win->surrogate && unit >= 0xDC00 && unit <= 0xDFFF)
        cp = 0x10000 + (((uint32_t)win->surrogate - 0xD800) << 10) + (unit - 0xDC00);
    win->surrogate = 0;
    emit_character(w, cp);
}

static void composition_part(struct ag_window *w, HIMC context, DWORD part)
{
    LONG bytes = ImmGetCompositionStringW(context, part, NULL, 0);
    if (bytes < 0 || bytes % sizeof(wchar_t) != 0) return;
    wchar_t *wide_text = malloc((size_t)bytes + sizeof *wide_text);
    if (!wide_text) return;
    if (bytes && ImmGetCompositionStringW(context, part, wide_text, bytes) != bytes) {
        free(wide_text);
        return;
    }
    int units = bytes / sizeof *wide_text;
    int length = 0;
    char *utf8 = utf8_from_wide(wide_text, units, &length);
    if (utf8) {
        struct ag_event event = { .window = w->id, .kind = AG_IME_COMMIT };
        if (part == GCS_COMPSTR) {
            LONG position = ImmGetCompositionStringW(context, GCS_CURSORPOS, NULL, 0);
            event.kind = AG_IME_UPDATE;
            event.code = event.action = -1;
            if (position >= 0 && position <= units) {
                if (position > 0 && position < units && wide_text[position] >= 0xDC00 && wide_text[position] <= 0xDFFF)
                    --position;
                int cursor = position ? WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide_text, position, NULL, 0, NULL, NULL) : 0;
                event.code = event.action = cursor;
            }
            state(w)->composing = true;
        } else {
            state(w)->composing = false;
        }
        ag_payload(event, utf8, (size_t)length);
        free(utf8);
    }
    free(wide_text);
}

static void drop_files(struct ag_window *w, HDROP drop)
{
    POINT point = {0};
    DragQueryPoint(drop, &point);
    UINT count = DragQueryFileW(drop, 0xFFFFFFFF, NULL, 0);
    char *paths = NULL;
    size_t size = 0;
    int32_t collected = 0;
    for (UINT i = 0; i < count; ++i) {
        UINT units = DragQueryFileW(drop, i, NULL, 0);
        if (!units || units >= INT_MAX) continue;
        wchar_t *path = malloc(((size_t)units + 1) * sizeof *path);
        if (!path) break;
        int length;
        char *utf8 = DragQueryFileW(drop, i, path, units + 1) == units ? utf8_from_wide(path, (int)units, &length) : NULL;
        free(path);
        if (!utf8) continue;
        if ((size_t)length >= SIZE_MAX - size || collected == INT32_MAX) {
            free(utf8);
            break;
        }
        size_t next = size + (size_t)length + 1;
        char *grown = realloc(paths, next);
        if (!grown) {
            free(utf8);
            break;
        }
        paths = grown;
        memcpy(paths + size, utf8, (size_t)length + 1);
        size = next;
        ++collected;
        free(utf8);
    }
    DragFinish(drop);
    if (collected) ag_payload((struct ag_event){ .window = w->id, .kind = AG_FILES_DROPPED, .code = collected,
        .x = point.x / w->scale, .y = point.y / w->scale }, paths, size);
    free(paths);
}

static bool extended_pointer(struct ag_window *w, HWND hwnd, UINT msg, WPARAM wp)
{
    UINT pointer_id = GET_POINTERID_WPARAM(wp);
    POINTER_INFO info;
    if (!GetPointerInfo(pointer_id, &info) || (info.pointerType != PT_TOUCH && info.pointerType != PT_PEN))
        return false;
    POINT point = info.ptPixelLocation;
    ScreenToClient(hwnd, &point);
    int action = msg == WM_POINTERCAPTURECHANGED || (info.pointerFlags & POINTER_FLAG_CANCELED) ? AG_POINTER_CANCEL :
                 msg == WM_POINTERDOWN ? AG_POINTER_DOWN : msg == WM_POINTERUP ? AG_POINTER_UP : AG_POINTER_MOVE;
    float pressure = -1.0f;
    if (info.pointerType == PT_PEN) {
        POINTER_PEN_INFO pen;
        if (GetPointerPenInfo(pointer_id, &pen) && (pen.penMask & PEN_MASK_PRESSURE))
            pressure = pen.pressure / 1024.0f;
    } else {
        POINTER_TOUCH_INFO touch;
        if (GetPointerTouchInfo(pointer_id, &touch) && (touch.touchMask & TOUCH_MASK_PRESSURE))
            pressure = touch.pressure / 1024.0f;
    }
    ag_input(w, AG_POINTER, action, action == AG_POINTER_DOWN || action == AG_POINTER_UP ? AG_PRIMARY : 0,
        modifiers(), (int)pointer_id, point.x / w->scale, point.y / w->scale, pressure, info.pointerType == PT_TOUCH ? 1 : 2);
    return true;
}

static bool emit_gesture(struct ag_window *w, HWND hwnd, LPARAM lp)
{
    GESTUREINFO info = { .cbSize = sizeof info };
    if (!GetGestureInfo((HGESTUREINFO)lp, &info)) return false;
    struct win_window *win = state(w);
    float zoom = 1.0f, rotation = 0.0f;
    if (info.dwID == GID_ZOOM) {
        double distance = (double)(uint32_t)info.ullArguments;
        if (!(info.dwFlags & GF_BEGIN) && win->gesture_zoom > 0 && distance > 0)
            zoom = (float)(distance / win->gesture_zoom);
        win->gesture_zoom = distance;
    } else if (info.dwID == GID_ROTATE) {
        double angle = GID_ROTATE_ANGLE_FROM_ARGUMENT(LOWORD(info.ullArguments));
        if (!(info.dwFlags & GF_BEGIN)) {
            double difference = angle - win->gesture_angle;
            if (difference > 3.14159265) difference -= 6.28318530;
            if (difference < -3.14159265) difference += 6.28318530;
            rotation = (float)difference;
        }
        win->gesture_angle = angle;
    } else {
        return false;
    }
    if (zoom != 1.0f || rotation != 0.0f) {
        POINT point = { info.ptsLocation.x, info.ptsLocation.y };
        ScreenToClient(hwnd, &point);
        ag_input(w, AG_GESTURE, 0, 0, 0, 0, point.x / w->scale, point.y / w->scale, zoom, rotation);
    }
    CloseGestureInfoHandle((HGESTUREINFO)lp);
    return true;
}

static LRESULT handle_window_message(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    struct ag_window *w = (void *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (msg == WM_NCCREATE) {
        w = ((CREATESTRUCTW *)lp)->lpCreateParams;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)w);
        state(w)->handle = hwnd;
        w->scale = GetDpiForWindow(hwnd) / 96.0f;
        if (w->scale <= 0) w->scale = 1;
    }
    if (!w) return DefWindowProcW(hwnd, msg, wp, lp);
    struct win_window *win = state(w);
    if (msg == WM_PAINT) {
        paint(w, hwnd);
        return 0;
    }
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_GETMINMAXINFO && !w->fullscreen) {
        MINMAXINFO *info = (void *)lp;
        if (w->min_width) {
            RECT min = outer_rect(w, win->style, w->min_width, w->min_height);
            info->ptMinTrackSize = (POINT){ min.right - min.left, min.bottom - min.top };
        }
        if (w->max_width) {
            RECT max = outer_rect(w, win->style, w->max_width, w->max_height);
            info->ptMaxTrackSize = (POINT){ max.right - max.left, max.bottom - max.top };
        }
        return 0;
    }
    if (!win->ready) return DefWindowProcW(hwnd, msg, wp, lp);
    switch (msg) {
    case WM_GETOBJECT: {
        LRESULT a11y_res = ag_win32_a11y_get_object(w, wp, lp);
        if (a11y_res != 0) return a11y_res;
        break;
    }
    case WM_SETTINGCHANGE:
    case WM_THEMECHANGED:
        ag_emit(w, AG_THEME_CHANGED, 0, 0);
        break;
    case WM_CLOSE:
        ag_emit(w, AG_CLOSE_REQUESTED, 0, 0);
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wp) != WA_INACTIVE) {
            struct ag_window *modal = ag_window_modal_child(w->id);
            if (modal && modal->platform) {
                HWND mh = state(modal)->handle;
                if (IsWindow(mh)) {
                    BringWindowToTop(mh);
                    SetActiveWindow(mh);
                    ag_request_modal_attention(modal);
                }
            }
        }
        break;
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
        if (msg == WM_SETFOCUS) {
            struct ag_window *modal = ag_window_modal_child(w->id);
            if (modal && modal->platform) {
                HWND mh = state(modal)->handle;
                if (IsWindow(mh)) {
                    SetActiveWindow(mh);
                    ag_request_modal_attention(modal);
                    return 0;
                }
            }
        }
        if (msg == WM_KILLFOCUS) {
            win->surrogate = 0;
            if (win->composing) ag_emit(w, AG_IME_CANCEL, 0, 0);
            win->composing = false;
        }
        ag_focus(w, msg == WM_SETFOCUS);
        break;
    case WM_SETCURSOR:
        if ((HIWORD(lp) == WM_LBUTTONDOWN || HIWORD(lp) == WM_RBUTTONDOWN) && ag_window_has_modal_child(w->id)) {
            struct ag_window *modal = ag_window_modal_child(w->id);
            if (modal) ag_request_modal_attention(modal);
        }
        if (LOWORD(lp) == HTCLIENT && (win->cursor || win->cursor_hidden)) {
            SetCursor(win->cursor_hidden ? NULL : win->cursor);
            return TRUE;
        }
        break;
    case WM_CHAR:
        emit_utf16_unit(w, (wchar_t)wp);
        return 0;
    case WM_UNICHAR:
        if (wp == UNICODE_NOCHAR) return TRUE;
        win->surrogate = 0;
        emit_character(w, (uint32_t)wp);
        return 0;
    case WM_IME_SETCONTEXT:
        return DefWindowProcW(hwnd, msg, wp, lp & ~(LPARAM)ISC_SHOWUICOMPOSITIONWINDOW);
    case WM_IME_STARTCOMPOSITION:
        win->composing = true;
        ag_emit(w, AG_IME_START, 0, 0);
        return 0;
    case WM_IME_COMPOSITION: {
        HIMC context = ImmGetContext(hwnd);
        if (context) {
            if (lp & GCS_RESULTSTR) composition_part(w, context, GCS_RESULTSTR);
            if (lp & (GCS_COMPSTR | GCS_CURSORPOS)) composition_part(w, context, GCS_COMPSTR);
            ImmReleaseContext(hwnd, context);
        }
        if (lp == 0 && win->composing) {
            ag_emit(w, AG_IME_CANCEL, 0, 0);
            win->composing = false;
        }
        return 0;
    }
    case WM_IME_ENDCOMPOSITION:
        if (win->composing) ag_emit(w, AG_IME_CANCEL, 0, 0);
        win->composing = false;
        return 0;
    case WM_DROPFILES:
        drop_files(w, (HDROP)wp);
        return 0;
    case WM_POINTERDOWN: case WM_POINTERUP: case WM_POINTERUPDATE: case WM_POINTERCAPTURECHANGED:
        if (extended_pointer(w, hwnd, msg, wp)) return 0;
        break;
    case WM_GESTURENOTIFY: {
        GESTURECONFIG config[] = { { GID_ZOOM, GC_ZOOM, 0 }, { GID_ROTATE, GC_ROTATE, 0 } };
        SetGestureConfig(hwnd, 0, 2, config, sizeof config[0]);
        break;
    }
    case WM_GESTURE:
        if (emit_gesture(w, hwnd, lp)) return 0;
        break;
    case WM_SIZE:
        if (wp != SIZE_MINIMIZED && LOWORD(lp) && HIWORD(lp))
            ag_resize(w, LOWORD(lp) / w->scale, HIWORD(lp) / w->scale);
        break;
    case WM_MOVE:
        if (!IsIconic(hwnd)) ag_emit(w, AG_MOVED, GET_X_LPARAM(lp) / w->scale, GET_Y_LPARAM(lp) / w->scale);
        break;
    case WM_DPICHANGED: {
        const RECT *rect = (const void *)lp;
        ag_scale(w, HIWORD(wp) / 96.0f);
        SetWindowPos(hwnd, NULL, rect->left, rect->top, rect->right - rect->left, rect->bottom - rect->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_MOUSEMOVE:
        if (!win->inside) {
            TRACKMOUSEEVENT track = { sizeof track, TME_LEAVE, hwnd, 0 };
            win->inside = TrackMouseEvent(&track) != 0;
            pointer(w, AG_POINTER_ENTER, 0, lp);
        }
        pointer(w, AG_POINTER_MOVE, 0, lp);
        break;
    case WM_MOUSELEAVE: {
        POINT point;
        GetCursorPos(&point);
        ScreenToClient(hwnd, &point);
        ag_input(w, AG_POINTER, AG_POINTER_LEAVE, 0, modifiers(), 0, point.x / w->scale, point.y / w->scale, 0, 0);
        win->inside = false;
        break;
    }
    case WM_CAPTURECHANGED:
        if (win->dragging) {
            POINT point;
            GetCursorPos(&point);
            ScreenToClient(hwnd, &point);
            ag_input(w, AG_POINTER, AG_POINTER_CANCEL, 0, modifiers(), 0, point.x / w->scale, point.y / w->scale, 0, 0);
            win->dragging = false;
        }
        break;
    case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_MBUTTONDOWN: case WM_XBUTTONDOWN:
    case WM_LBUTTONUP: case WM_RBUTTONUP: case WM_MBUTTONUP: case WM_XBUTTONUP: {
        bool down = msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN || msg == WM_MBUTTONDOWN || msg == WM_XBUTTONDOWN;
        int button = AG_PRIMARY;
        if (msg == WM_RBUTTONDOWN || msg == WM_RBUTTONUP) button = AG_SECONDARY;
        if (msg == WM_MBUTTONDOWN || msg == WM_MBUTTONUP) button = AG_MIDDLE;
        if (msg == WM_XBUTTONDOWN || msg == WM_XBUTTONUP)
            button = GET_XBUTTON_WPARAM(wp) == XBUTTON1 ? AG_BACK : AG_FORWARD;
        if (down) {
            SetCapture(hwnd);
            win->dragging = true;
        }
        pointer(w, down ? AG_POINTER_DOWN : AG_POINTER_UP, button, lp);
        if (!down && !(wp & (MK_LBUTTON | MK_RBUTTON | MK_MBUTTON | MK_XBUTTON1 | MK_XBUTTON2))) {
            win->dragging = false;
            if (GetCapture() == hwnd) ReleaseCapture();
        }
        return msg == WM_XBUTTONDOWN || msg == WM_XBUTTONUP;
    }
    case WM_MOUSEWHEEL: case WM_MOUSEHWHEEL: {
        POINT point = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        ScreenToClient(hwnd, &point);
        float delta = GET_WHEEL_DELTA_WPARAM(wp) * (40.0f / WHEEL_DELTA);
        ag_input(w, AG_SCROLL, 0, 0, modifiers(), 0, point.x / w->scale, point.y / w->scale,
                 msg == WM_MOUSEHWHEEL ? delta : 0, msg == WM_MOUSEWHEEL ? -delta : 0);
        return 0;
    }
    case WM_KEYDOWN: case WM_SYSKEYDOWN: case WM_KEYUP: case WM_SYSKEYUP: {
        int action = msg == WM_KEYUP || msg == WM_SYSKEYUP ? AG_KEY_UP :
            ((lp & (1L << 30)) ? AG_KEY_REPEAT : AG_KEY_DOWN);
        ag_input(w, AG_KEY, action, key_code(wp), modifiers(), (int)wp, 0, 0, 0, 0);
        break; /* Keep system shortcuts, including Alt+F4. */
    }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static LRESULT CALLBACK window_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (!event_run.pump_fiber || GetCurrentFiber() != event_run.pump_fiber)
        return handle_window_message(hwnd, msg, wp, lp);

    unsigned depth = ++event_run.message_depth;
    LRESULT result = handle_window_message(hwnd, msg, wp, lp);
    --event_run.message_depth;

    if (msg == WM_ENTERSIZEMOVE) {
        event_run.sizing_window = hwnd;
        event_run.sizing_depth = depth;
    }
    if (msg == WM_EXITSIZEMOVE && event_run.sizing_window == hwnd) event_run.sizing_window = NULL;
    if (event_run.sizing_window && depth == event_run.sizing_depth &&
        !event_run.stopping && ag_events_pending()) {
        // Yield at the sizing loop's message boundary. Synchronously nested messages
        // may still have a parent handler using window state.
        event_run.inside_message = true;
        SwitchToFiber(event_run.app_fiber);
        event_run.inside_message = false;
    }
    return result;
}

static bool connect_win32(void)
{
    WNDCLASSW cls = { 0 };
    cls.lpfnWndProc = window_proc;
    cls.hInstance = GetModuleHandleW(NULL);
    cls.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
    cls.lpszClassName = window_class;
    return RegisterClassW(&cls) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
}

static int size_win32(struct ag_window *w, float width, float height)
{
    struct win_window *win = state(w);
    if (w->fullscreen) return AG_UNSUPPORTED;
    DPI_AWARENESS_CONTEXT old = SetThreadDpiAwarenessContext(GetWindowDpiAwarenessContext(win->handle));
    RECT rect = outer_rect(w, win->style, width, height);
    bool resized = SetWindowPos(win->handle, NULL, 0, 0, rect.right - rect.left, rect.bottom - rect.top,
                                SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE) != 0;
    if (old) SetThreadDpiAwarenessContext(old);
    return resized ? 0 : AG_IO;
}

static int change_fullscreen(struct ag_window *w, bool enabled)
{
    if (w->fullscreen == enabled) return 0;
    struct win_window *win = state(w);
    HWND handle = win->handle;
    if (enabled) {
        MONITORINFO info = { .cbSize = sizeof info };
        win->placement.length = sizeof win->placement;
        if (!GetWindowPlacement(handle, &win->placement) ||
            !GetMonitorInfoW(MonitorFromWindow(handle, MONITOR_DEFAULTTONEAREST), &info)) return AG_IO;
        SetWindowLongPtrW(handle, GWL_STYLE, (GetWindowLongPtrW(handle, GWL_STYLE) & WS_VISIBLE) | WS_POPUP);
        w->fullscreen = true;
        RECT r = info.rcMonitor;
        if (SetWindowPos(handle, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top,
                         SWP_FRAMECHANGED | SWP_NOACTIVATE)) return 0;
        w->fullscreen = false;
        SetWindowLongPtrW(handle, GWL_STYLE, win->style | (w->visible ? WS_VISIBLE : 0));
        return AG_IO;
    }
    SetWindowLongPtrW(handle, GWL_STYLE, win->style | (w->visible ? WS_VISIBLE : 0));
    w->fullscreen = false;
    if (!w->visible) win->placement.showCmd = SW_HIDE;
    return SetWindowPlacement(handle, &win->placement) &&
           SetWindowPos(handle, NULL, 0, 0, 0, 0,
                        SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE) ? 0 : AG_IO;
}

static int fullscreen_win32(struct ag_window *w, bool enabled)
{
    HWND handle = state(w)->handle;
    DPI_AWARENESS_CONTEXT old = SetThreadDpiAwarenessContext(GetWindowDpiAwarenessContext(handle));
    int rc = change_fullscreen(w, enabled);
    if (old) SetThreadDpiAwarenessContext(old);
    return rc;
}

static int open_win32(struct ag_window *w, const char *title)
{
    struct win_window *win = calloc(1, sizeof *win);
    wchar_t *caption = wide(title);
    if (!win || !caption) {
        free(win);
        free(caption);
        return AG_INVALID;
    }
    w->platform = win;
    win->style = w->decorations ? WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX : WS_POPUP;
    if (w->resizable) win->style |= WS_THICKFRAME | WS_MAXIMIZEBOX;
    HWND parent_hwnd = NULL;
    if (w->parent_id > 0) {
        struct ag_window *parent = ag_find_window(w->parent_id);
        if (parent && parent->platform) parent_hwnd = state(parent)->handle;
    }
    DPI_AWARENESS_CONTEXT old = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    bool fullscreen = w->fullscreen;
    w->fullscreen = false;
    HWND handle = CreateWindowExW(0, window_class, caption, win->style, CW_USEDEFAULT, CW_USEDEFAULT,
                                  100, 100, parent_hwnd, NULL, GetModuleHandleW(NULL), w);
    free(caption);
    int rc = handle ? size_win32(w, w->width, w->height) : AG_UNAVAILABLE;
    if (rc == 0 && fullscreen) rc = fullscreen_win32(w, true);
    if (rc == 0) {
        w->native_display = NULL;
        w->native_handle = (uintptr_t)handle;
        w->surface_kind = 1;
        DragAcceptFiles(handle, TRUE);
        if (w->modal && parent_hwnd && w->visible) EnableWindow(parent_hwnd, FALSE);
        if (w->visible) ShowWindow(handle, SW_SHOW);
        w->focused = GetFocus() == handle;
        RECT rect;
        if (GetClientRect(handle, &rect)) {
            w->width = rect.right / w->scale;
            w->height = rect.bottom / w->scale;
        }
        win->ready = true;
    } else {
        if (handle) DestroyWindow(handle);
        free(win);
    }
    if (old) SetThreadDpiAwarenessContext(old);
    return rc;
}

static void restore_win32_modal_parent(struct ag_window *w)
{
    if (!w->modal || w->parent_id <= 0) return;
    struct ag_window *parent = ag_find_window(w->parent_id);
    if (!parent || !parent->platform) return;
    bool prev_visible = w->visible;
    w->visible = false;
    bool still_modal = ag_window_has_modal_child(w->parent_id);
    w->visible = prev_visible;
    if (!still_modal) {
        HWND ph = state(parent)->handle;
        EnableWindow(ph, TRUE);
        SetActiveWindow(ph);
    }
}

static int close_win32(struct ag_window *w)
{
    struct win_window *win = state(w);
    win->ready = false;
    restore_win32_modal_parent(w);
    if (!DestroyWindow(win->handle)) {
        win->ready = true;
        return AG_IO;
    }
    free(win);
    return 0;
}

static int title_win32(struct ag_window *w, const char *title)
{
    wchar_t *caption = wide(title);
    if (!caption) return AG_INVALID;
    bool ok = SetWindowTextW(state(w)->handle, caption) != 0;
    free(caption);
    return ok ? 0 : AG_IO;
}

static int position_win32(struct ag_window *w, float x, float y)
{
    HWND handle = state(w)->handle;
    DPI_AWARENESS_CONTEXT old = SetThreadDpiAwarenessContext(GetWindowDpiAwarenessContext(handle));
    RECT rect = outer_rect(w, w->fullscreen ? WS_POPUP : state(w)->style, w->width, w->height);
    bool moved = SetWindowPos(handle, NULL, (int)(x * w->scale) + rect.left, (int)(y * w->scale) + rect.top,
                              0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE) != 0;
    if (old) SetThreadDpiAwarenessContext(old);
    return moved ? 0 : AG_IO;
}

static int minimize_win32(struct ag_window *w, bool enabled)
{
    if (!w->visible) return AG_UNSUPPORTED;
    ShowWindow(state(w)->handle, enabled ? SW_MINIMIZE : SW_RESTORE);
    return 0;
}

static int show_win32(struct ag_window *w, bool visible)
{
    w->visible = visible;
    if (w->modal && w->parent_id > 0) {
        struct ag_window *parent = ag_find_window(w->parent_id);
        if (parent && parent->platform) {
            HWND ph = state(parent)->handle;
            if (visible) EnableWindow(ph, FALSE);
            else if (!ag_window_has_modal_child(w->parent_id)) EnableWindow(ph, TRUE);
        }
    }
    ShowWindow(state(w)->handle, visible ? SW_SHOW : SW_HIDE);
    if (visible) ag_window_damage_all(w);
    return 0;
}

static int pump_messages(int64_t timeout)
{
    ULONGLONG start = GetTickCount64();
    for (;;) {
        MSG msg;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) return AG_UNAVAILABLE;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            if (event_run.stopping || ag_events_pending()) return 0;
        }
        // PeekMessage also dispatches sent messages without returning a queued message.
        if (event_run.stopping || ag_events_pending() || timeout == 0) return 0;
        DWORD wait = INFINITE;
        if (timeout > 0) {
            ULONGLONG elapsed = GetTickCount64() - start;
            if (elapsed >= (ULONGLONG)timeout) return 0;
            ULONGLONG left = (ULONGLONG)timeout - elapsed;
            wait = left >= INFINITE ? INFINITE - 1 : (DWORD)left;
        }
        DWORD rc = MsgWaitForMultipleObjectsEx(0, NULL, wait, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (rc == WAIT_FAILED) return AG_IO;
    }
}

static VOID WINAPI event_pump_fiber(LPVOID unused)
{
    (void)unused;
    for (;;) {
        event_run.status = pump_messages(event_run.timeout);
        SwitchToFiber(event_run.app_fiber);
    }
}

static int begin_event_run_win32(void)
{
    LPVOID pump = CreateFiberEx(0, 0, FIBER_FLAG_FLOAT_SWITCH, event_pump_fiber, NULL);
    if (!pump) return AG_UNAVAILABLE;
    bool converted = !IsThreadAFiber();
    LPVOID app = converted ? ConvertThreadToFiberEx(NULL, FIBER_FLAG_FLOAT_SWITCH) : GetCurrentFiber();
    if (!app) {
        DeleteFiber(pump);
        return AG_UNAVAILABLE;
    }
    event_run = (struct win_event_run){ .app_fiber = app, .pump_fiber = pump, .converted_thread = converted };
    return 0;
}

static void end_event_run_win32(void)
{
    if (event_run.inside_message) {
        // Unwind the system's sizing loop before freeing the suspended stack.
        event_run.stopping = true;
        HWND hwnd = event_run.sizing_window;
        if (IsWindow(hwnd)) {
            SendMessageW(hwnd, WM_CANCELMODE, 0, 0);
            PostMessageW(hwnd, WM_NULL, 0, 0);
        }
        SwitchToFiber(event_run.pump_fiber);
    }
    DeleteFiber(event_run.pump_fiber);
    if (event_run.converted_thread) ConvertFiberToThread();
    event_run = (struct win_event_run){ 0 };
}

static int pump_win32(int64_t timeout)
{
    if (!event_run.pump_fiber) return pump_messages(timeout);
    event_run.timeout = timeout;
    SwitchToFiber(event_run.pump_fiber);
    return event_run.inside_message ? 0 : event_run.status;
}

static int present_win32(struct ag_window *w)
{
    return InvalidateRect(state(w)->handle, NULL, FALSE) ? 0 : AG_IO;
}

static int cursor_win32(struct ag_window *w, int32_t cursor)
{
    static const int ids[] = { 32512, 32649, 32513, 32515, 32646, 32644, 32645, 32642, 32643, 32648, 32514 };
    struct win_window *win = state(w);
    bool hidden = cursor == AG_CURSOR_HIDDEN;
    HCURSOR handle = hidden ? NULL : LoadCursorW(NULL, MAKEINTRESOURCEW(ids[cursor]));
    if (!hidden && !handle) return AG_UNAVAILABLE;
    win->cursor = handle;
    win->cursor_hidden = hidden;
    POINT point;
    if (GetCursorPos(&point) && WindowFromPoint(point) == win->handle) {
        RECT client;
        if (ScreenToClient(win->handle, &point) && GetClientRect(win->handle, &client) && PtInRect(&client, point))
            SetCursor(handle);
    }
    return 0;
}

static int ime_area_win32(struct ag_window *w, float x, float y, float width, float height)
{
    HWND hwnd = state(w)->handle;
    HIMC context = ImmGetContext(hwnd);
    if (!context) return AG_UNSUPPORTED;
    if (width == 0 && height == 0) {
        ImmNotifyIME(context, NI_COMPOSITIONSTR, CPS_CANCEL, 0);
        ImmReleaseContext(hwnd, context);
        return 0;
    }
    RECT rect = { (LONG)(x * w->scale), (LONG)(y * w->scale),
                  (LONG)((x + width) * w->scale), (LONG)((y + height) * w->scale) };
    COMPOSITIONFORM composition = { .dwStyle = CFS_POINT, .ptCurrentPos = {rect.left, rect.top} };
    CANDIDATEFORM candidate = { .dwStyle = CFS_EXCLUDE, .ptCurrentPos = {rect.left, rect.bottom}, .rcArea = rect };
    bool success = ImmSetCompositionWindow(context, &composition) != 0;
    ImmSetCandidateWindow(context, &candidate);
    ImmReleaseContext(hwnd, context);
    return success ? 0 : AG_UNAVAILABLE;
}

typedef HRESULT (WINAPI *ag_get_dpi_for_monitor_fn)(HMONITOR, int, UINT *, UINT *);

struct win_monitor_list {
    struct ag_monitor *items;
    int32_t count;
    int32_t capacity;
    ag_get_dpi_for_monitor_fn get_dpi;
    bool failed;
};

static BOOL CALLBACK enum_monitor_proc(HMONITOR mon, HDC hdc, LPRECT rect, LPARAM data)
{
    (void)hdc; (void)rect;
    struct win_monitor_list *acc = (struct win_monitor_list *)data;
    MONITORINFOEXW info;
    memset(&info, 0, sizeof info);
    info.cbSize = sizeof info;
    if (!GetMonitorInfoW(mon, (LPMONITORINFO)&info)) return TRUE;
    if (acc->count == acc->capacity) {
        int32_t next = acc->capacity ? acc->capacity * 2 : 4;
        struct ag_monitor *grown = realloc(acc->items, (size_t)next * sizeof *grown);
        if (!grown) { acc->failed = true; return FALSE; }
        acc->items = grown;
        acc->capacity = next;
    }
    float scale = 1.0f;
    if (acc->get_dpi) {
        UINT dx = 96, dy = 96;
        if (SUCCEEDED(acc->get_dpi(mon, 0 /* MDT_EFFECTIVE_DPI */, &dx, &dy)) && dx > 0) {
            scale = (float)dx / 96.0f;
        }
    }
    int name_len = 0;
    char *name = utf8_from_wide(info.szDevice, (int)wcslen(info.szDevice), &name_len);
    struct ag_monitor *m = &acc->items[acc->count++];
    m->name = name ? name : strdup("Monitor");
    m->bx = (float)info.rcMonitor.left / scale;
    m->by = (float)info.rcMonitor.top / scale;
    m->bw = (float)(info.rcMonitor.right - info.rcMonitor.left) / scale;
    m->bh = (float)(info.rcMonitor.bottom - info.rcMonitor.top) / scale;
    m->wx = (float)info.rcWork.left / scale;
    m->wy = (float)info.rcWork.top / scale;
    m->ww = (float)(info.rcWork.right - info.rcWork.left) / scale;
    m->wh = (float)(info.rcWork.bottom - info.rcWork.top) / scale;
    m->scale = scale;
    m->primary = (info.dwFlags & MONITORINFOF_PRIMARY) != 0;
    return TRUE;
}

static int monitors_win32(struct ag_monitor **out, int32_t *count_out)
{
    DPI_AWARENESS_CONTEXT old = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    HMODULE shcore = LoadLibraryW(L"shcore.dll");
    ag_get_dpi_for_monitor_fn get_dpi = shcore ? (ag_get_dpi_for_monitor_fn)GetProcAddress(shcore, "GetDpiForMonitor") : NULL;
    struct win_monitor_list acc = { .get_dpi = get_dpi };
    BOOL ok = EnumDisplayMonitors(NULL, NULL, enum_monitor_proc, (LPARAM)&acc);
    if (shcore) FreeLibrary(shcore);
    if (old) SetThreadDpiAwarenessContext(old);
    if (!ok || acc.failed) {
        ag_free_monitors(acc.items, acc.count);
        return AG_IO;
    }
    *out = acc.items;
    *count_out = acc.count;
    return 0;
}

HWND ag_win32_hwnd(int64_t window_id)
{
    struct ag_window *w = ag_find_window(window_id);
    if (!w || !w->platform) return NULL;
    return state(w)->handle;
}

const struct ag_backend ag_win32 = {
    connect_win32, open_win32, close_win32, title_win32, size_win32, position_win32,
    fullscreen_win32, minimize_win32, show_win32, pump_win32, present_win32,
    begin_event_run_win32, end_event_run_win32, cursor_win32, ime_area_win32,
    .monitors = monitors_win32
};
