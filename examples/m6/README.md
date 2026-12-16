# M6 GPU rendering and performance (`v0.1.5`)

This example exercises the M6 GPU rendering and performance goals in [the milestone plan](../../docs/milestone.md#m6-gpu-렌더링과-성능-v015): Direct3D 11 (hardware with WARP fallback), Vulkan 1.1 (with Blend2D CPU fallback), `AVOCET_GUI_RENDERER` selection, batched solid rectangle drawing, dirty-region redraw, and text/layout caching across 1,000 declarative nodes.

## Run

Build the native library for your platform using the [M3 build instructions](../m3/README.md), then run from the repository root:

```sh
avocet run examples/m6
```

Press `Space` (or click **Mutate 1 node**) to update one node out of 1,000 and display the measured frame CPU time. Press `Ctrl+D` (or click **Dark** / **Light**) to toggle the theme.

### Force CPU or GPU renderer

```sh
# Windows (PowerShell)
$env:AVOCET_GUI_RENDERER = "gpu"; avocet run examples/m6
$env:AVOCET_GUI_RENDERER = "cpu"; avocet run examples/m6

# Linux
AVOCET_GUI_RENDERER=gpu avocet run examples/m6
AVOCET_GUI_RENDERER=cpu avocet run examples/m6
```

## Headless smoke test and benchmark

```sh
avocet check examples/m6
avocet run examples/m6 -- --smoke
avocet run examples/m6 -- --bench
```

- `--smoke` renders a multi-primitive scene (solid & rounded rectangles, linear & radial gradients, clip, opacity layer, image, and multilingual text) and checks that updating 1 of 1,000 nodes recomputes at most 2 text measurements (the changed row and status label).
- `--bench` measures minimal README-scene first-frame latency, 100 iterations of single-node mutation across 1,000 nodes (split into `layout` and `present`), and idle redraw count (`0`).

See [the M6 performance report](../../docs/reports/m6-performance.md) for measured Windows D3D11 vs CPU results and Linux Vulkan verification notes.
