# M8 Accessibility, Multi-Window, and OS Integration (`v0.1.7`)

This example demonstrates and verifies the M8 features from [the milestone plan](../../docs/milestone.md#m8-접근성-다중-창-os-통합-v017):

- **Accessibility tree (`ui.A11yTree`)**: every rendered widget and overlay produces an `A11yNode` with semantic `A11yRole`, non-empty `name`, `value`, logical `bounds`, `A11yState` (`enabled`, `focusable`, `focused`, `selected`, `checked`, `expanded`, `modal`, `readonly`, `multiline`), and tracked focus ID.
- **Native accessibility bridges (`gui.sync_a11y`, `gui.poll_a11y_action`)**:
  - **Linux**: AT-SPI2 over D-Bus (`org.a11y.Bus` discovery, `org.a11y.atspi.Registry` embedding, `Accessible`/`Component`/`Action`/`Text`/`Application` interfaces, `ChildrenChanged`/`StateChanged`/`Window:Activate` signals).
  - **Windows**: UI Automation (`WM_GETOBJECT` returning `IRawElementProviderFragmentRoot`, `Invoke`/`Value`/`Toggle`/`SelectionItem`/`ExpandCollapse` patterns, `UiaRaiseAutomationEvent` / `UiaRaiseStructureChangedEvent` gated on `UiaClientsAreListening()`).
- **Secondary and modal windows (`ui.window`, `window.open_child`, `gui.MultiWindow`)**: declarative secondary inspector windows and modal dialog windows with owned native parenting (`xdg_toplevel_set_parent` + `xdg-dialog-v1`, `XSetTransientForHint` + `_NET_WM_STATE_MODAL`, Win32 `hWndParent` + `EnableWindow`), selectable modal attention feedback (`ui.ModalAttention`: `None`, `BorderPulse`, `Flash`, `Shake`, `Bounce`), optional parent window dimming (`ui.Window.dim_parent`), `on_close` message delivery, `cmd.close_window`, and independent per-window DPI scale tracking.
- **Native OS dialogs (`gui.dialog`, `cmd.request_open_files`, `cmd.request_save_file`, `cmd.request_show_message`)**:
  - **Linux**: XDG Desktop Portal (`org.freedesktop.portal.FileChooser` over D-Bus with `OpenFile` / `SaveFile`, glob filters, `current_folder`, `current_name`, `multiple`, `directory`, parent window export via X11 XID or Wayland `xdg-foreign-v2`), with `zenity`/`kdialog` fallback for file pickers and native message boxes.
  - **Windows**: COM Common Item Dialog (`IFileOpenDialog` / `IFileSaveDialog`) and `MessageBoxW`.
- **Monitor enumeration & per-monitor DPI (`window.monitors`, `WindowEvent.ScaleChanged`)**:
  - **Linux Wayland**: `wl_output` v4 + `xdg-output-unstable-v1` + `wp_fractional_scale_v1` + `wp_viewporter`.
  - **Linux X11**: `XRandR` (`XRRGetMonitors`) + `_NET_WORKAREA` + `Xft.dpi`/`GDK_SCALE`/`QT_SCALE_FACTOR`/`AVOCET_GUI_SCALE` + `RRScreenChangeNotify`.
  - **Windows**: `EnumDisplayMonitors` + `GetMonitorInfoW` + `GetDpiForMonitor` (Per-Monitor V2) + `WM_DPICHANGED`.

## Run

Build the native library for your platform first, then run from the repository root:

```sh
avocet run examples/m8
```

## Verification smoke suite

```sh
avocet check examples/m8
avocet run examples/m8 -- --smoke
```

`--smoke` runs deterministic checks covering the full accessibility tree across all widget families, focus synchronization to the native A11y store, declarative secondary & modal window lifecycle, modal parent-input blocking, `cmd.close_window`, independent per-window DPI `ScaleChanged` routing, OS dialog argument validation & command queueing, monitor enumeration, and (when a live display session is available) live multi-window open/present/a11y-sync/close verification.

## Platform & hardware verification notes

- **Headless / Linux WSLg (Wayland)**: CMake build, `avocet check`, `avocet test`, API snapshot check, and `--smoke` (including live Wayland multi-window creation, monitor enumeration, and AT-SPI2 store sync) are verified directly on Linux.
- **Unverified hardware/OS combinations**: Windows MSVC compilation, live NVDA screen-reader interaction on Windows, live Orca screen-reader interaction on a full Linux desktop with an active AT-SPI2 bus, and physical drag between two monitors with different DPI scales require the corresponding OS/hardware and are recorded as unverified in headless/single-monitor Linux environments.
