#include "backend.h"
#include "render/renderer.h"
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <xkbcommon/xkbcommon-keysyms.h>

static void *clipboard_data;
static size_t clipboard_size;

void ag_clipboard_release(void)
{
    free(clipboard_data);
    clipboard_data = NULL;
    clipboard_size = 0;
}

const char *ag_clipboard_text(void)
{
    return clipboard_data;
}

int32_t ag_clipboard_read_text(void)
{
    ag_clipboard_release();
    const struct ag_backend *active = ag_active_backend();
    if (!active || !active->clipboard_read_text) return AG_UNSUPPORTED;
    char *text = NULL;
    int32_t rc = active->clipboard_read_text(&text);
    if (rc <= 0) {
        free(text);
        return rc;
    }
    clipboard_data = text;
    clipboard_size = strlen(text);
    return 1;
}

int32_t ag_clipboard_write_text(const char *text)
{
    if (!text) return AG_INVALID;
    const struct ag_backend *active = ag_active_backend();
    if (!active || !active->clipboard_write_text) return AG_UNSUPPORTED;
    return active->clipboard_write_text(text);
}

int32_t ag_clipboard_read_image(int64_t *width, int64_t *height)
{
    ag_clipboard_release();
    if (!width || !height) return AG_INVALID;
    const struct ag_backend *active = ag_active_backend();
    if (!active || !active->clipboard_read_png) return AG_UNSUPPORTED;
    uint8_t *png = NULL;
    size_t png_size = 0;
    int32_t rc = active->clipboard_read_png(&png, &png_size);
    if (rc <= 0) {
        free(png);
        return rc;
    }
    if (png_size > (size_t)INT64_MAX) {
        free(png);
        return AG_DECODE;
    }
    int64_t w = 0, h = 0;
    rc = ag_image_dimensions(png, (int64_t)png_size, AG_IMAGE_PNG, 0, 0, &w, &h);
    if (rc < 0) {
        free(png);
        return rc;
    }
    if (w <= 0 || h <= 0 || w > 32767 || h > 32767 || w * h > 67108864) {
        free(png);
        return AG_INVALID;
    }
    size_t bytes = (size_t)w * (size_t)h * 4;
    uint8_t *rgba = malloc(bytes);
    if (!rgba) {
        free(png);
        return AG_IO;
    }
    rc = ag_image_decode_rgba(png, (int64_t)png_size, AG_IMAGE_PNG, w, h, rgba, (int64_t)bytes);
    free(png);
    if (rc < 0) {
        free(rgba);
        return rc;
    }
    clipboard_data = rgba;
    clipboard_size = bytes;
    *width = w;
    *height = h;
    return 1;
}

int32_t ag_clipboard_image(uint8_t *pixels, int64_t length)
{
    if (!pixels || length <= 0 || (uint64_t)length != clipboard_size) return AG_INVALID;
    memcpy(pixels, clipboard_data, clipboard_size);
    return 0;
}

int32_t ag_clipboard_write_image(int64_t width, int64_t height, const uint8_t *pixels, int64_t length)
{
    const struct ag_backend *active = ag_active_backend();
    if (!active || !active->clipboard_write_png) return AG_UNSUPPORTED;
    uint8_t *png = NULL;
    size_t png_size = 0;
    int32_t rc = ag_image_encode_png(width, height, pixels, length, &png, &png_size);
    if (rc < 0) return rc;
    rc = active->clipboard_write_png(png, png_size);
    free(png);
    return rc;
}

static int hex_digit(char ch)
{
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

void ag_linux_emit_uri_list(struct ag_window *w, float x, float y, const char *data, size_t length)
{
    if (!w || !data || !length) return;
    char *paths = NULL;
    size_t size = 0;
    int32_t collected = 0;
    size_t pos = 0;
    while (pos < length && collected < INT32_MAX) {
        size_t end = pos;
        while (end < length && data[end] != '\n' && data[end] != '\r') ++end;
        size_t next = end;
        while (next < length && (data[next] == '\n' || data[next] == '\r')) ++next;
        if (end > pos && data[pos] != '#') {
            const char *line = data + pos;
            size_t len = end - pos;
            if (len >= 7 && memcmp(line, "file://", 7) == 0) {
                line += 7;
                len -= 7;
                if (len >= 9 && memcmp(line, "localhost", 9) == 0 && (len == 9 || line[9] == '/')) {
                    line += 9;
                    len -= 9;
                }
                if (len > 0 && line[0] == '/') {
                    char *decoded = malloc(len + 1);
                    if (!decoded) break;
                    size_t out = 0;
                    bool valid = true;
                    for (size_t i = 0; i < len; ++i) {
                        if (line[i] == '%' && i + 2 < len) {
                            int hi = hex_digit(line[i + 1]);
                            int lo = hex_digit(line[i + 2]);
                            if (hi >= 0 && lo >= 0) {
                                int value = (hi << 4) | lo;
                                if (value == 0) { valid = false; break; }
                                decoded[out++] = (char)value;
                                i += 2;
                                continue;
                            }
                        }
                        if (line[i] == '\0') { valid = false; break; }
                        decoded[out++] = line[i];
                    }
                    decoded[out] = '\0';
                    if (valid && out > 0 && out < SIZE_MAX - size - 1) {
                        char *grown = realloc(paths, size + out + 1);
                        if (!grown) {
                            free(decoded);
                            break;
                        }
                        paths = grown;
                        memcpy(paths + size, decoded, out + 1);
                        size += out + 1;
                        ++collected;
                    }
                    free(decoded);
                }
            }
        }
        pos = next;
    }
    if (collected > 0) {
        ag_payload((struct ag_event){ .window = w->id, .kind = AG_FILES_DROPPED, .code = collected,
            .x = x, .y = y }, paths, size);
    }
    free(paths);
}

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
