#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include "avogui.h"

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
