#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <limits.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "avogui.h"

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
    if (!OpenClipboard(NULL)) return AG_IO;
    HGLOBAL memory = GetClipboardData(CF_UNICODETEXT);
    const wchar_t *wide = memory ? GlobalLock(memory) : NULL;
    int result = memory ? AG_IO : 0;
    if (wide) {
        size_t count = GlobalSize(memory) / sizeof *wide;
        const wchar_t *end = wmemchr(wide, L'\0', count);
        if (end && end - wide < INT_MAX) {
            int units = (int)(end - wide) + 1;
            int bytes = WideCharToMultiByte(CP_UTF8, 0, wide, units, NULL, 0, NULL, NULL);
            char *text = bytes > 0 ? malloc(bytes) : NULL;
            if (text && WideCharToMultiByte(CP_UTF8, 0, wide, units, text, bytes, NULL, NULL)) {
                clipboard_data = text;
                result = 1;
            } else {
                free(text);
            }
        }
        GlobalUnlock(memory);
    }
    CloseClipboard();
    return result;
}

static int write_clipboard(UINT format, HGLOBAL memory)
{
    HWND owner = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE,
                                 NULL, GetModuleHandleW(NULL), NULL);
    bool stored = false;
    if (owner && OpenClipboard(owner)) {
        stored = EmptyClipboard() && SetClipboardData(format, memory);
        CloseClipboard();
    }
    if (owner) DestroyWindow(owner);
    if (!stored) GlobalFree(memory);
    return stored ? 0 : AG_IO;
}

int32_t ag_clipboard_write_text(const char *text)
{
    if (!text) return AG_INVALID;
    size_t extra = 0, len = 0;
    for (const char *p = text; *p; ++p) {
        if (*p == '\r') {
            if (p[1] != '\n') ++extra;
        } else if (*p == '\n') {
            if (p == text || p[-1] != '\r') ++extra;
        }
        ++len;
    }
    const char *source = text;
    char *crlf = NULL;
    if (extra) {
        if (extra > SIZE_MAX - len - 1) return AG_INVALID;
        crlf = malloc(len + extra + 1);
        if (!crlf) return AG_IO;
        size_t out = 0;
        for (const char *p = text; *p; ++p) {
            if (*p == '\r') {
                crlf[out++] = '\r';
                crlf[out++] = '\n';
                if (p[1] == '\n') ++p;
            } else if (*p == '\n') {
                crlf[out++] = '\r';
                crlf[out++] = '\n';
            } else {
                crlf[out++] = *p;
            }
        }
        crlf[out] = '\0';
        source = crlf;
    }
    int units = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, source, -1, NULL, 0);
    if (units <= 0) { free(crlf); return AG_INVALID; }
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, (size_t)units * sizeof(wchar_t));
    if (!memory) { free(crlf); return AG_IO; }
    wchar_t *wide = GlobalLock(memory);
    if (!wide) { GlobalFree(memory); free(crlf); return AG_IO; }
    int written = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, source, -1, wide, units);
    GlobalUnlock(memory);
    free(crlf);
    if (!written) { GlobalFree(memory); return AG_IO; }
    return write_clipboard(CF_UNICODETEXT, memory);
}

static int read_dib(const uint8_t *data, size_t length, int64_t *width, int64_t *height)
{
    if (length < sizeof(BITMAPINFOHEADER)) return AG_INVALID;
    const BITMAPINFOHEADER *head = (const void *)data;
    if (head->biSize < sizeof *head || head->biSize > length || head->biWidth <= 0 ||
        head->biHeight == 0 || head->biHeight == LONG_MIN || head->biPlanes != 1 ||
        (head->biBitCount != 24 && head->biBitCount != 32)) return AG_UNSUPPORTED;

    bool alpha = false;
    size_t offset = head->biSize;
    if (head->biCompression == BI_BITFIELDS && head->biBitCount == 32) {
        size_t masks_at = sizeof *head;
        if (length < masks_at + 3 * sizeof(DWORD)) return AG_INVALID;
        const DWORD *masks = (const void *)(data + masks_at);
        if (masks[0] != 0x00ff0000 || masks[1] != 0x0000ff00 || masks[2] != 0x000000ff)
            return AG_UNSUPPORTED;
        if (offset == masks_at) offset += 3 * sizeof(DWORD);
        alpha = head->biSize >= 56 && masks[3] == 0xff000000;
    } else if (head->biCompression != BI_RGB) {
        return AG_UNSUPPORTED;
    }
    if (head->biClrUsed > (length - offset) / sizeof(RGBQUAD)) return AG_INVALID;
    offset += (size_t)head->biClrUsed * sizeof(RGBQUAD);
    size_t w = head->biWidth;
    size_t h = head->biHeight < 0 ? -head->biHeight : head->biHeight;
    size_t bpp = head->biBitCount / 8;
    if (w > (SIZE_MAX - 3) / 4) return AG_INVALID;
    size_t stride = (w * bpp + 3) & ~(size_t)3;
    if (h > (length - offset) / stride || h > SIZE_MAX / (w * 4)) return AG_INVALID;
    uint8_t *rgba = malloc(w * h * 4);
    if (!rgba) return AG_IO;
    for (size_t y = 0; y < h; y++) {
        const uint8_t *row = data + offset + stride * (head->biHeight < 0 ? y : h - 1 - y);
        uint8_t *dest = rgba + y * w * 4;
        for (size_t x = 0; x < w; x++, row += bpp, dest += 4) {
            dest[0] = row[2]; dest[1] = row[1]; dest[2] = row[0]; dest[3] = alpha ? row[3] : 255;
        }
    }
    clipboard_data = rgba;
    clipboard_size = w * h * 4;
    *width = w;
    *height = h;
    return 1;
}

int32_t ag_clipboard_read_image(int64_t *width, int64_t *height)
{
    ag_clipboard_release();
    if (!width || !height) return AG_INVALID;
    if (!OpenClipboard(NULL)) return AG_IO;
    HGLOBAL memory = GetClipboardData(CF_DIBV5);
    if (!memory) memory = GetClipboardData(CF_DIB);
    const uint8_t *data = memory ? GlobalLock(memory) : NULL;
    int result = memory ? AG_IO : 0;
    if (data) {
        result = read_dib(data, GlobalSize(memory), width, height);
        GlobalUnlock(memory);
    }
    CloseClipboard();
    return result;
}

int32_t ag_clipboard_image(uint8_t *pixels, int64_t length)
{
    if (!pixels || length <= 0 || (uint64_t)length != clipboard_size) return AG_INVALID;
    memcpy(pixels, clipboard_data, clipboard_size);
    return 0;
}

int32_t ag_clipboard_write_image(int64_t width, int64_t height, const uint8_t *pixels, int64_t length)
{
    if (!pixels || width <= 0 || height <= 0 || width > LONG_MAX || height > LONG_MAX ||
        length <= 0 || width > length / 4 / height || width * height * 4 != length ||
        (uint64_t)length > SIZE_MAX - sizeof(BITMAPV5HEADER)) return AG_INVALID;
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, sizeof(BITMAPV5HEADER) + (size_t)length);
    if (!memory) return AG_IO;
    BITMAPV5HEADER *head = GlobalLock(memory);
    if (!head) { GlobalFree(memory); return AG_IO; }
    head->bV5Size = sizeof *head;
    head->bV5Width = (LONG)width;
    head->bV5Height = -(LONG)height;
    head->bV5Planes = 1;
    head->bV5BitCount = 32;
    head->bV5Compression = BI_BITFIELDS;
    head->bV5RedMask = 0x00ff0000;
    head->bV5GreenMask = 0x0000ff00;
    head->bV5BlueMask = 0x000000ff;
    head->bV5AlphaMask = 0xff000000;
    head->bV5CSType = LCS_sRGB;
    head->bV5Intent = LCS_GM_IMAGES;
    uint8_t *dest = (uint8_t *)(head + 1);
    for (int64_t i = 0; i < length; i += 4) {
        dest[i] = pixels[i + 2]; dest[i + 1] = pixels[i + 1];
        dest[i + 2] = pixels[i]; dest[i + 3] = pixels[i + 3];
    }
    GlobalUnlock(memory);
    return write_clipboard(CF_DIBV5, memory);
}
