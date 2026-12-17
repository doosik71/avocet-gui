# M4 counter

The counter defines its interface in `view` and changes state in `update`. The window and headless smoke test share the same layout, message handling, and CPU renderer.

## Run

Build the native library for your platform using the [M3 build instructions](../m3/README.md), then run from the repository root.

```sh
avocet run examples/m4
```

Click **Increase**, **Decrease**, or **Reset** to change the counter. **Count by five** changes the increment, and **Dark mode** switches the theme. Enter or Space activates the focused button. Esc closes the window.

## Headless smoke test

```sh
avocet check examples/m4
avocet run examples/m4 -- --smoke
```

The smoke test checks layout coordinates, scroll clipping, keyed clicks, state updates, image dimensions, and the rendered theme change. It also checks that editing one of 1,000 text nodes shapes only the changed text again. It opens no OS window. Use the AOT command above on Windows. The equivalent JIT test exited with heap-corruption status on the compiler used to validate this example.

## Implementation status

The example uses `gui.mount_view`, `gui.handle_view_event`, and `gui.update_view` inside `event.run`. The compiler used here rejects the function-valued `App`/`Node` path in a consuming package, so `gui.run(App)` remains a declaration. The headless test uses the same mounted view through `gui.testing`'s view functions.

The current implementation covers row, column, stack, grid, wrap, and scroll layouts, plus text, image, button, radio, progress, badge, and decoration widgets. Layout reuses text measurements by key or position. Incremental placement and drawing of only the changed subtree, editable input, and background `cmd.perform` remain open M4 work. On Windows, system theme follows the app appearance setting and updates on theme events. Linux uses an explicit dark `GTK_THEME` setting when available and otherwise falls back to light.
