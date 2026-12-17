# M3 rendering showcase (`v0.1.2`)

This example exercises the public `gfx.Scene`, `image`, and `text` value APIs against the M3 criteria in [the milestone plan](../../docs/milestone.md#m3-2d-그래픽과-텍스트-v012). It uses one window so each rendering path can be inspected independently.

## Build and run

Build the native library for the current OS from the repository root:

```sh
# Windows
vcpkg install freetype harfbuzz --triplet x64-windows-static

"%VS_CMAKE%" --fresh -S native -B native/build/windows ^
  -G "Visual Studio 18 2026" ^
  -A x64 ^
  "-DCMAKE_TOOLCHAIN_FILE=%VCPKG_ROOT%/scripts/buildsystems/vcpkg.cmake" ^
  -DVCPKG_TARGET_TRIPLET=x64-windows-static ^
  "-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded$<$<CONFIG:Debug>:Debug>" ^
  -DFETCHCONTENT_BASE_DIR=D:/dev/avocet-gui/native/build/windows/_deps-msvc

"%VS_CMAKE%" --build native/build/windows --config Release --target avogui

# Linux
cmake -S native -B native/build/linux
cmake --build native/build/linux --config Release
```

Then run from the repository root so the fixture paths resolve:

```sh
avocet check examples/m3
avocet run examples/m3 -- C:\Windows\Fonts\arial.ttf
```

To check loading an explicit font file, pass its path after `--`:

```sh
avocet run examples/m3 -- /path/to/font.ttf
```

## Modes

| Key | Area | Expected result |
| :--- | :--- | :--- |
| `1` | Vector renderer | Rounded rectangle, linear and radial gradients, even-odd path fill, dashed cubic stroke, clip, affine transform, and overlapping shapes inside an opacity layer. Resize the window to check logical coordinates and redraw. |
| `2` | Shadow | A cyan card with a soft shadow offset down and right. The blur and spread should have smooth edges and stay behind the card. |
| `3` | Text | Korean and Latin mixed with Arabic, emoji, and a combining mark in a constrained text box. Check fallback glyphs, shaping, bidirectional order, and line wrapping. |
| `4` | Images | Bundled alpha PNG, JPEG, and SVG fixtures decoded at startup, then scaled into three destinations. Startup logs the decoded dimensions. |
| `Esc` | Exit event loop | After the event loop ends, press Enter in the terminal to close the window. |

## Completion check

Run all four modes on Windows and Linux. The example keeps the window open until the event loop exits, then waits for Enter in the terminal before closing it. Capture and approve a reference frame for each OS, then compare subsequent output with the documented per-channel pixel tolerance. Mode 1's overlapping red and blue rectangles specifically distinguishes group opacity from applying opacity independently to each draw call. Mode 3 must show shaped Arabic and emoji fallback glyphs without tofu boxes and reflow when the window narrows. Mode 4 must report `96x64` for each fixture, show all three images, and blend the PNG's translucent pixels with the scene background.

An `Unsupported`/render error in modes 2 or 3 means the corresponding M3 command is not implemented. Successful `avocet check` only confirms the example's Avocet types; the native runtime and reference-image comparison are separate completion checks.
