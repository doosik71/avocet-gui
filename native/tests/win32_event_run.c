#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "avogui.h"
#include "../render/renderer.h"

static const wchar_t title[] = L"Avocet GUI event run test";
static const UINT simulate_sizing = WM_APP + 1;
static HWND window;
static WNDPROC original;
static HANDLE resized;
static BOOL in_sizing, cancelled;
static LONG resize_timed_out;

static void check(int ok, const char *message)
{
    if (!ok) {
        fprintf(stderr, "%s\n", message);
        exit(1);
    }
}

static BOOL CALLBACK find_window(HWND hwnd, LPARAM unused)
{
    (void)unused;
    wchar_t text[sizeof title / sizeof *title];
    if (GetWindowTextW(hwnd, text, sizeof text / sizeof *text) && lstrcmpW(title, text) == 0) {
        window = hwnd;
        return FALSE;
    }
    return TRUE;
}

static LRESULT CALLBACK test_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_CANCELMODE) cancelled = TRUE;
    if (msg == simulate_sizing) {
        // Exercise a nested sizing dispatch without moving the user's pointer.
        in_sizing = TRUE;
        CallWindowProcW(original, hwnd, WM_ENTERSIZEMOVE, 0, 0);
        check(SetWindowPos(hwnd, NULL, 0, 0, 320, 220, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE),
              "programmatic size change failed");
        CallWindowProcW(original, hwnd, WM_EXITSIZEMOVE, 0, 0);
        in_sizing = FALSE;
        return 0;
    }
    return CallWindowProcW(original, hwnd, msg, wp, lp);
}

static DWORD WINAPI send_size(LPVOID unused)
{
    (void)unused;
    check(SetWindowPos(window, NULL, 0, 0, 400, 230, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE),
          "cross-thread size change failed");
    if (WaitForSingleObject(resized, 3000) != WAIT_OBJECT_0) InterlockedExchange(&resize_timed_out, 1);
    // Wake a broken pump too, so the test reports a failure instead of hanging.
    check(PostMessageW(window, WM_KEYDOWN, VK_ESCAPE, 0), "could not post the test key");
    return 0;
}

int main(void)
{
    int64_t id = ag_add_window("Avocet GUI event run test", 200, 150, 0, 0, 0, 0, 1, 1, 0, 0);
    check(id > 0, "could not create the hidden window");
    EnumThreadWindows(GetCurrentThreadId(), find_window, 0);
    check(window != NULL, "could not find the native window");
    original = (WNDPROC)SetWindowLongPtrW(window, GWLP_WNDPROC, (LONG_PTR)test_proc);
    check(original != NULL, "could not subclass the test window");

    check(ag_next_event(0).kind == AG_OPENED, "missing legacy Opened event");
    check(ag_next_event(0).kind == AG_RESIZED, "missing legacy initial Resized event");
    check(ag_next_event(0).kind == 0, "legacy queue must be empty");
    check(ag_begin_event_run() == 0, "runner did not start");
    check(ag_begin_event_run() == AG_INVALID, "nested runner should be rejected");
    check(ag_next_event(0).kind == AG_INVALID, "legacy polling should be rejected during the run");

    check(PostMessageW(window, simulate_sizing, 0, 0), "could not begin the test resize");
    struct ag_event item = ag_run_next_event();
    check(item.kind == AG_RESIZED && item.window == id && in_sizing,
          "resize was not delivered inside the sizing dispatch");
    item = ag_run_next_event();
    check(item.kind == AG_REDRAW && item.window == id && in_sizing, "incorrect redraw order");
    ag_end_event_run();
    check(cancelled && !in_sizing, "ending the run did not unwind the sizing message");
    check(ag_next_event(0).kind == 0, "duplicate resize or redraw after the run");

    check(PostMessageW(window, WM_CHAR, 0xD83D, 0), "could not post a high surrogate");
    check(PostMessageW(window, WM_CHAR, 0xDE00, 0), "could not post a low surrogate");
    check(PostMessageW(window, WM_CHAR, 0xAC00, 0), "could not post a Hangul syllable");
    check(ag_next_event(0).kind == AG_TEXT_INPUT, "missing supplementary character event");
    check(ag_event_data(0) && strcmp(ag_event_data(0), "\xF0\x9F\x98\x80") == 0, "invalid surrogate conversion");
    check(ag_next_event(0).kind == AG_TEXT_INPUT, "missing Hangul text event");
    check(ag_event_data(0) && strcmp(ag_event_data(0), "\xEA\xB0\x80") == 0, "invalid Hangul conversion");
    check(ag_next_event(0).kind == 0 && ag_event_data(0) == NULL, "event data survived its queue item");

    const wchar_t paths[] = L"C:\\first.txt\0C:\\\uD55C\uAE00.txt\0";
    HGLOBAL drop = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, sizeof(DROPFILES) + sizeof paths);
    check(drop != NULL, "could not allocate a test file drop");
    DROPFILES *header = GlobalLock(drop);
    check(header != NULL, "could not lock a test file drop");
    header->pFiles = sizeof *header;
    header->fWide = TRUE;
    memcpy(header + 1, paths, sizeof paths);
    GlobalUnlock(drop);
    check(PostMessageW(window, WM_DROPFILES, (WPARAM)drop, 0), "could not post a file drop");
    item = ag_next_event(0);
    check(item.kind == AG_FILES_DROPPED && item.code == 2, "missing the two dropped paths");
    const char *first = ag_event_data(0);
    check(first && strcmp(first, "C:\\first.txt") == 0, "invalid first dropped path");
    const char *second = ag_event_data((int64_t)strlen(first) + 1);
    check(second && strcmp(second, "C:\\\xED\x95\x9C\xEA\xB8\x80.txt") == 0, "invalid UTF-8 dropped path");
    check(ag_next_event(0).kind == 0 && ag_event_data(0) == NULL, "file drop data survived its queue item");

    check(ag_set_cursor(id, AG_CURSOR_TEXT) == 0, "could not set text cursor");
    check(ag_set_cursor(id, AG_CURSOR_HIDDEN) == 0, "could not hide cursor");
    check(ag_set_cursor(id, AG_CURSOR_DEFAULT) == 0, "could not restore default cursor");
    check(ag_set_cursor(id, 999) == AG_INVALID, "invalid cursor was accepted");
    int32_t ime_rc = ag_set_ime_area(id, 24.0f, 36.0f, 2.0f, 20.0f);
    check(ime_rc == 0 || ime_rc == AG_UNSUPPORTED, "unexpected IME area error");
    ime_rc = ag_set_ime_area(id, 0.0f, 0.0f, 0.0f, 0.0f);
    check(ime_rc == 0 || ime_rc == AG_UNSUPPORTED, "unexpected IME clear error");

    const uint8_t sample_rgba[16] = {
        42, 98, 195, 255, 232, 158, 72, 255,
        74, 147, 84, 255, 251, 231, 167, 255
    };
    uint8_t *png_bytes = NULL;
    size_t png_size = 0;
    check(ag_image_encode_png(2, 2, sample_rgba, sizeof sample_rgba, &png_bytes, &png_size) == 0 && png_bytes && png_size > 8,
          "PNG encoding failed");
    int64_t dec_w = 0, dec_h = 0;
    check(ag_image_dimensions(png_bytes, (int64_t)png_size, AG_IMAGE_PNG, 0, 0, &dec_w, &dec_h) == 0 &&
          dec_w == 2 && dec_h == 2, "PNG dimensions mismatch");
    uint8_t decoded_rgba[16] = {0};
    check(ag_image_decode_rgba(png_bytes, (int64_t)png_size, AG_IMAGE_PNG, 2, 2, decoded_rgba, sizeof decoded_rgba) == 0,
          "PNG decoding failed");
    check(memcmp(sample_rgba, decoded_rgba, sizeof sample_rgba) == 0, "PNG roundtrip pixels mismatch");
    free(png_bytes);

    /* M6 renderer selection and CPU-vs-D3D11 pixel parity test */
    SetEnvironmentVariableA("AVOCET_GUI_RENDERER", "cpu");
    check(strcmp(ag_renderer_name(), "cpu") == 0, "AVOCET_GUI_RENDERER=cpu did not select cpu");
    SetEnvironmentVariableA("AVOCET_GUI_RENDERER", "gpu");
    const char *gpu_name = ag_renderer_name();
    check(strcmp(gpu_name, "d3d11") == 0 || strcmp(gpu_name, "d3d11-warp") == 0,
          "AVOCET_GUI_RENDERER=gpu did not select d3d11");

    const int32_t rw = 256, rh = 192;
    const int64_t rbytes = (int64_t)rw * rh * 4;
    uint8_t *cpu_img = malloc((size_t)rbytes);
    uint8_t *gpu_img = malloc((size_t)rbytes);
    check(cpu_img && gpu_img, "could not allocate parity framebuffers");
    for (int pass = 0; pass < 2; ++pass) {
        SetEnvironmentVariableA("AVOCET_GUI_RENDERER", pass == 0 ? "cpu" : "gpu");
        check(ag_begin_offscreen(rw, rh) == 0, "begin offscreen parity frame failed");
        const float batch[] = {
            0.0f, 0.0f, 256.0f, 192.0f, 0.0f, 0.95f, 0.96f, 0.98f, 1.0f,
            16.0f, 16.0f, 100.0f, 52.0f, 10.0f, 0.14f, 0.42f, 0.80f, 1.0f,
        };
        check(ag_renderer_fill_rects_batch(-1, batch, 2) == 0, "batched rects failed");
        const float stops[] = { 0.0f, 0.95f, 0.35f, 0.25f, 1.0f, 1.0f, 0.20f, 0.45f, 0.95f, 1.0f };
        check(ag_renderer_set_linear_fill(-1, 132.0f, 16.0f, 240.0f, 68.0f, stops, 2) == 0, "linear fill failed");
        check(ag_renderer_fill_rounded_rect(-1, 132.0f, 16.0f, 108.0f, 52.0f, 8.0f) == 0, "grad rounded rect failed");
        check(ag_renderer_push_clip(-1, 16.0f, 84.0f, 224.0f, 92.0f) == 0, "push clip failed");
        check(ag_renderer_push_layer(-1, 0.5f) == 0, "push layer failed");
        check(ag_renderer_fill_rect(-1, 24.0f, 92.0f, 80.0f, 60.0f, 0.90f, 0.15f, 0.20f, 1.0f) == 0, "layer rect 1");
        check(ag_renderer_fill_rect(-1, 64.0f, 112.0f, 80.0f, 56.0f, 0.15f, 0.30f, 0.92f, 1.0f) == 0, "layer rect 2");
        check(ag_renderer_pop_layer(-1) == 0, "pop layer failed");
        check(ag_renderer_draw_image(-1, 2, 2, sample_rgba, sizeof sample_rgba, 176.0f, 104.0f, 48.0f, 48.0f) == 0,
              "draw image failed");
        check(ag_renderer_pop_clip(-1) == 0, "pop clip failed");
        check(ag_end_offscreen(pass == 0 ? cpu_img : gpu_img, rbytes) == 0, "end offscreen parity frame failed");
    }
    int max_diff = 0;
    int64_t diff_pixels = 0;
    double sum_diff = 0.0;
    for (int64_t i = 0; i < rbytes; i += 4) {
        int pd = 0;
        for (int c = 0; c < 3; ++c) {
            int d = abs((int)cpu_img[i + c] - (int)gpu_img[i + c]);
            if (d > pd) pd = d;
            sum_diff += d;
        }
        if (pd > max_diff) max_diff = pd;
        if (pd > 4) ++diff_pixels;
    }
    double mean_diff = sum_diff / ((double)rw * rh * 3.0);
    printf("CPU vs %s parity: mean_abs_diff=%.3f/255, max_diff=%d/255, edge_pixels>4=%lld/%d\n",
           gpu_name, mean_diff, max_diff, (long long)diff_pixels, rw * rh);
    /* Interior pixels match within 1-2/255; small AA edge differences occur only on rounded-rect corners. */
    check(mean_diff < 1.0 && diff_pixels < (int64_t)(rw * rh) / 50, "CPU and D3D11 GPU images diverged beyond tolerance");
    free(cpu_img);
    free(gpu_img);

    /* Also exercise direct GPU window presentation + identical-frame skip */
    SetEnvironmentVariableA("AVOCET_GUI_RENDERER", "gpu");
    check(ag_begin_frame(id) == 0, "GPU begin_frame failed");
    check(ag_fill_rect(id, 0.0f, 0.0f, 200.0f, 150.0f, 0.2f, 0.4f, 0.7f, 1.0f) == 0, "GPU fill_rect failed");
    check(ag_end_frame(id) == 0, "GPU end_frame failed");
    check(ag_begin_frame(id) == 0, "GPU second begin_frame failed");
    check(ag_fill_rect(id, 0.0f, 0.0f, 200.0f, 150.0f, 0.2f, 0.4f, 0.7f, 1.0f) == 0, "GPU second fill_rect failed");
    check(ag_end_frame(id) == 0, "GPU second end_frame failed");
    SetEnvironmentVariableA("AVOCET_GUI_RENDERER", NULL);

    check(ag_begin_event_run() == 0, "could not start a second run");
    resized = CreateEventW(NULL, TRUE, FALSE, NULL);
    check(resized != NULL, "could not create the resize signal");
    HANDLE sender = CreateThread(NULL, 0, send_size, NULL, 0, NULL);
    check(sender != NULL, "could not start the size sender");
    check(ag_run_next_event().kind == AG_RESIZED, "missing cross-thread resize event");
    check(SetEvent(resized), "could not acknowledge the resize");
    check(ag_run_next_event().kind == AG_REDRAW, "incorrect cross-thread redraw order");
    check(ag_run_next_event().kind == AG_KEY, "missing the sender's final key event");
    check(WaitForSingleObject(sender, 3000) == WAIT_OBJECT_0, "size sender did not finish");
    check(!InterlockedCompareExchange(&resize_timed_out, 0, 0), "sent WM_SIZE waited for a queued message");
    CloseHandle(sender);
    CloseHandle(resized);

    check(ag_close(id) == 0, "could not close the test window");
    check(ag_run_next_event().kind == AG_CLOSED_EVENT, "missing close event in second run");
    ag_end_event_run();
    check(ag_next_event(0).kind == 0, "legacy polling did not resume");
    puts("Win32 event run regression passed");
    return 0;
}
