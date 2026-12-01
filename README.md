# Palantir

A live visual-jockey (VJ) engine: C++20 + OpenGL 4.1. Status: **M1 clip grid (first cut)**. See [docs/README.md](docs/README.md) for the research and the plan.

## Build (Windows, Visual Studio 2026 / MSVC)

```powershell
& "A:\Visual Studio\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe" -S . -B build
& "A:\Visual Studio\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe" --build build --config Release
```

The first configure step downloads these through FetchContent: GLFW 3.4, nlohmann/json 3.11.3, Dear ImGui 1.91.9b, Snappy 1.2.1, the Vidvox Hap reference codec, and stb.

Build targets:

| Target | What it is |
|---|---|
| `palantir` | The app |
| `hapgen` | Generates Hap test clips |
| `palantir_tests` | Unit tests for the engine and for the .mov/Hap reading and writing |

## Test media

Palantir plays **Hap**-family QuickTime files: Hap, Hap Alpha, Hap Q, and Hap R. Generate original test clips with:

```powershell
.\build\Release\hapgen.exe media\test
```

To use your own footage, encode it to Hap with any Hap-capable encoder, such as `ffmpeg -c:v hap`, or the Hap codec for Adobe and AVF. Put the files in `media/` or drag them onto the grid. `media/` is git-ignored.

## Run

```powershell
.\build\Release\palantir.exe
```

On startup Palantir opens two windows:
- **Control:** preview, library, and the clip grid.
- **Output:** shows the final composition. It goes fullscreen on the selected monitor.

If shaders or media are found, the grid starts filled with a demo:

| Layer | Contents |
|---|---|
| Layer 1 | Opaque movies |
| Layer 2 | ISF generators, Screen blend at 60% opacity |
| Layer 3 | Hap Alpha movies |

| Action | How |
|---|---|
| Play a clip / stop a layer | Click a clip / click an empty cell |
| Trigger a whole column | Column header button, or keys **1–9** |
| Clear all layers | **Space** or *Clear All* |
| Add clips | Drag from the library or from Explorer onto a cell |
| Move or swap clips | Drag a cell onto another cell |
| Remove a clip | Right-click → *Remove clip* |
| Layer controls | Opacity, blend mode (9 modes), **X** clear, **B** bypass |
| Undo / redo edits | Ctrl+Z / Ctrl+Y. Undo doesn't touch play state. |
| Output fullscreen | Pick a monitor in the toolbar, then *Output: fullscreen* |

| Option | Effect |
|---|---|
| `--shaders DIR` / `--media DIR` | Library folders. By default Palantir searches next to the exe, then up to 3 parent folders. |
| `--empty` | Start with an empty grid |
| `--output-monitor N` / `--fullscreen` | Pick the output monitor, or start fullscreen |
| `--trigger-column N` | Trigger column N (1-based) at startup |
| `--frames N --capture out.ppm [--capture-ui ui.ppm]` | Render N frames, save the output or the control window, then exit (for tests) |

## Tests

```powershell
.\build\Release\palantir_tests.exe
```
