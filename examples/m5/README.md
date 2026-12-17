# M5 input showcase (`v0.1.4`)

This example exercises the M5 input features in [the milestone plan](../../docs/milestone.md#m5-입력-완성-v014): IME composition, single-line and multiline text editing, text and image clipboard, external file drop and local drag-and-drop, keyboard focus traversal, shortcuts, cursor shapes, touch/pen pointers, and trackpad gestures.

## Run

Build the native library for your platform using the [M3 build instructions](../m3/README.md), then run from the repository root.

```sh
avocet run examples/m5
```

Pass `-- --print-result` to print the final field values after closing the window.

### Interactive checks

- **Text editing & Korean IME**: Click or tab into **Single line** or **Multiline**. Type Hangul with the OS IME to confirm preedit text appears underlined inside the field and the caret lands after the committed syllable. Test `Shift` + arrows, `Ctrl` + Left/Right (word movement), `Home`/`End`, `Ctrl+A`, `Ctrl+C`/`X`/`V`, `Ctrl+Z`, `Ctrl+Shift+Z`/`Ctrl+Y`, and mouse drag selection.
- **Clipboard (text & image)**: Copy and paste text between this window and another application. Click **Copy sample image** and **Paste image** to copy a 2x2 RGBA image to the OS clipboard and paste it back into the preview slot (or paste an image copied from another app).
- **Drag and drop**: Drag files from the OS file manager into the window to append their paths to **Multiline**. Drag **Drag this sample** onto **Drop sample here** to test local drag-and-drop.
- **Focus & shortcuts**: Press `Tab` and `Shift+Tab` to traverse focusable widgets with a visible focus ring. Press `Ctrl+L` to clear both fields and `Ctrl+D` to toggle Light/Dark mode.
- **Cursor, touch/pen, gestures**: Hover over editors (`Text`), buttons (`Pointer`), and the drag handle (`Move`). Touch, pen (with pressure), and pinch/rotate trackpad gestures update the status line when supported hardware is present.

## Headless smoke test

```sh
avocet check examples/m5
avocet run examples/m5 -- --smoke
```

The smoke test verifies UTF-8 Hangul boundary clamping, selection, undo/redo, word navigation, IME preedit/commit, `editor.hit_test`, `FocusScope` initial focus, `Tab`/`Shift+Tab`, focus trapping, `Keymap` shortcuts, local drag-and-drop, external file drop routing, and headless CPU rendering without opening an OS window.

## Platform status and unverified hardware

- **Windows (Win32)**: Verified locally for build, native event/IME/cursor/drop regression tests (`avogui_event_run_test`), text/image clipboard (`CF_UNICODETEXT`, `CF_DIBV5`/`CF_DIB`), IMM32 IME, `WM_DROPFILES`, cursor shapes, and headless M5 smoke test.
- **Linux (Wayland & X11)**: Wayland (`text-input-v3`, `wl_data_device` clipboard & `text/uri-list` drop, `wl_touch`, `zwp_pointer_gestures_v1`, `wl_cursor`) and X11 (`XIMPreeditCallbacks`/`XIMPreeditPosition`, `CLIPBOARD` selection, `Xdnd` file drop, cursor shapes) are implemented in C11; runtime verification requires a Linux Wayland/X11 session (not locally runnable on Windows).
- **Hardware-dependent input**: Touch, pen pressure (`WM_POINTER*` / `wl_touch`), and trackpad pinch/rotate gestures (`WM_GESTURE` / `zwp_pointer_gestures_v1`) are implemented in the native backends; physical device verification on touch/pen/precision-trackpad hardware remains unverified in automated runs.
