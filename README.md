# Palantir

A live visual-jockey (VJ) engine: C++20 + OpenGL 4.1. Status: **M2 done**: clip grid, Hap playback, effect chains, and BPM- and audio-driven modulation. See [docs/README.md](docs/README.md) for the research and the plan.

## Build (Windows, Visual Studio 2026 / MSVC)

```powershell
& "A:\Visual Studio\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe" -S . -B build
& "A:\Visual Studio\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe" --build build --config Release
```

The first configure step downloads these through FetchContent: GLFW 3.4, nlohmann/json 3.11.3, Dear ImGui 1.91.9b, Snappy 1.2.1, the Vidvox Hap reference codec, stb, and miniaudio 0.11.21.

Build targets:

| Target | What it is |
|---|---|
| `palantir` | The app |
| `hapgen` | Generates Hap test clips |
| `palantir_tests` | 27 unit tests |

## Test media

Palantir plays **Hap**-family QuickTime files: Hap, Hap Alpha, Hap Q, and Hap R. Generate original test clips with:

```powershell
.\build\Release\hapgen.exe media\test
```

To use your own footage, encode it to Hap with any Hap-capable encoder, such as `ffmpeg -c:v hap`. Put the files in `media/` or drag them onto the grid. `media/` is git-ignored.

## Library

The library panel lists three kinds of item:

| Tag | What it is | Folder |
|---|---|---|
| **[GEN]** | ISF generator | `shaders/` |
| **[FX]** | ISF effect, i.e. an ISF file with an `inputImage` input | `effects/` |
| **[MOV]** | Hap movie | `media/` |

Any standard single-pass ISF file works. Image inputs other than `inputImage` aren't supported yet.

## Run

```powershell
.\build\Release\palantir.exe
```

On startup Palantir opens two windows:
- **Control:** preview, tempo, audio, library, clip grid, and properties.
- **Output:** shows the final composition. It goes fullscreen on the selected monitor.

The demo grid shows off modulation:

| Where | What it does |
|---|---|
| Layer 1 | Opaque movies, plus a **zoom** effect that pulses on every beat |
| Layer 2 | ISF generators in Screen blend. Opacity swells over 4 beats. |
| Layer 3 | Hap Alpha movies |
| Composition | An **rgb_split** effect driven by the **bass** of the audio input |

### Performing

| Action | How |
|---|---|
| Play a clip / stop a layer | Click a clip / click an empty cell |
| Trigger a whole column | Column header button, or keys **1–9** |
| Clear all layers | **Space** or *Clear All* |
| Tap tempo | **T** or *TAP*. Use ◀ ▶ to nudge and *Resync* to set the bar start. |
| Launch on the beat or bar | *Launch quantize*: Off, Beat, or Bar. Pending cells blink until they fire. |

### Editing

| Action | How |
|---|---|
| Select what to edit | Click a clip, a layer name, the preview, or *Composition* |
| Add clips | Drag from the library or from Explorer onto a cell |
| Move or swap clips | Drag a cell onto another cell |
| Remove a clip | Right-click → *Remove clip* |
| Add an effect | Drag an [FX] item onto a clip, a layer panel, or the preview. Or use *+ Add effect* in Properties. |
| Edit effects | Checkbox to enable or bypass. ▲▼ to reorder. **X** to remove. *Mix* sets dry/wet. |
| Modulate a parameter | In Properties, set its source to **Timeline**, **BPM**, or **Audio**. Then pick the shape and period, or the band, gain, and threshold, and the from/to range. |
| Undo / redo edits | Ctrl+Z / Ctrl+Y. Undo doesn't touch play state or tempo. |

### Command-line options

| Option | Effect |
|---|---|
| `--shaders DIR` / `--effects DIR` / `--media DIR` | Library folders. By default Palantir searches next to the exe, then up to 3 parent folders. |
| `--empty` | Start with an empty grid |
| `--no-audio` / `--fake-audio` | No audio input / a synthetic kick drum on every beat |
| `--bpm N` | Starting tempo |
| `--output-monitor N` / `--fullscreen` | Pick the output monitor, or start fullscreen |
| `--trigger-column N` | Trigger column N (1-based) at startup |
| `--frames N --capture out.ppm [--capture-ui ui.ppm]` | Render N frames, save images, print live modulated values, then exit (for tests) |

## Tests

```powershell
.\build\Release\palantir_tests.exe
```
