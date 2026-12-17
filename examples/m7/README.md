# M7 advanced widgets, canvas, and animation (`v0.1.6`)

This example demonstrates and verifies the M7 features from [the milestone plan](../../docs/milestone.md#m7-고급-위젯과-애니메이션-v016):

- **Virtualized `virtual_list` and `virtual_table`**: 100,000 rows with O(visible) layout/rendering, fixed sticky headers, sortable columns, drag-resizable columns, interactive scrollbar thumb drag and track click, and data-identity-preserving row selection (`ui.list_row`, `ui.TableRow.selected`/`on_select`).
- **Navigation and overlays**: `tab_view`, `split`, `tree`, `menu_bar`, `context_menu`, `popover`, `tooltip`, `dialog` (with modal scrim and focus trapping), and `toast` (with manual and duration-based dismissal). Open interactive overlays (`dialog`, `context_menu`, `menu_bar` dropdowns, `popover`) occlude background widgets (`canvas`, `split`, column resizers, scrollbars, drag sources) and release active pointer captures cleanly.
- **Deterministic animation (`gui.anim` & `ui.animate`)**: `Linear`, `EaseIn`, `EaseOut`, `EaseInOut`, cubic `Bezier`, timed `Transition` with delay, fixed-substep `Spring`, frame-time-driven `ui.animate`, and `gui.next_frame_timeout` / `gui.has_pending_frames` for 60 Hz event-loop pacing with zero idle redraws.
- **Interactive paint `canvas_view`**: embedded `gfx.Scene` inside the widget tree with canvas-local pointer events, clipping, brush palette, and right-click context menu.

## Run

Build the native library for your platform using the [M3 build instructions](../m3/README.md), then run from the repository root:

```sh
avocet run examples/m7
```

## Headless smoke test (17 widget, pointer-coordinate & animation checks)

```sh
avocet check examples/m7
avocet run examples/m7 -- --smoke
```

In addition to keyed `testing.click_view` assertions, `--smoke` verifies real pointer-coordinate sequences (`Down → Up`, `Down → Move → Up`) for overlay occlusion over `canvas`, capture release, vertical/horizontal/virtualized scrollbar thumb dragging and track clicking, row selection persistence across scrolling and sorting, and single-click spring/timed animation pacing.

## 100,000-row virtual table scroll benchmark

```sh
avocet run examples/m7 -- --bench
```

Set `AVOCET_GUI_RENDERER=cpu` to benchmark the CPU Blend2D path alongside the default GPU path.

## Compiler note (`avocet 0.1.1`)

On `avocet 0.1.1`, cross-module generic functions that accept closure parameters and return recursive `ui.Node<M>` values hit `E4017`. Following the established M4/M5 pattern, the frozen `pub extern fn` signatures (`ui.tabs`, `ui.list`, `ui.table`, `ui.canvas`) remain intact in `api/gui.api`, while `ui.split`, `ui.tree`, `ui.menu_bar`, `ui.context_menu`, `ui.popover`, `ui.tooltip`, `ui.dialog`, `ui.toast`, and `ui.animate` are implemented directly in place, and `ui.tab_view`, `ui.virtual_list`, `ui.virtual_table`, `ui.list_row`, and `ui.canvas_view` provide value-based implementations for consuming packages.
