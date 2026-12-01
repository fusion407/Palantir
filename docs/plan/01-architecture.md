# Palantir — architecture plan (draft v0.1)

A clean-room design for a live VJ engine. It draws on what the [feature map](../research/01-resolume-arena-feature-map.md) shows about *what* a professional VJ tool must do. It does not copy *how* Resolume does it.

## 1. Design principles

1. **Everything is a parameter, and every parameter can move.** One param model (value, range, phase source, modifiers) powers manual control, BPM sync, audio reactivity, MIDI/OSC mapping, the remote API, and presets. *(Evidence: Arena's `Param → Behaviour → PhaseSource → Modifier` chain, which is the most reused pattern in its object model.)*
2. **One uniform node shape.** Composition, group, layer, and clip all get `video{opacity, blend, effects[]}`, `audio{volume, pan, effects[]}`, and `dashboard[8]`. Effects then work at any level for free.
3. **The GPU frame never stalls.** Decode, upload, analysis, and I/O run on worker threads. The render thread only consumes ready textures.
4. **The model is the API.** The internal object tree gets a stable path and ID per node (`/composition/layers/3/video/opacity`). The UI, OSC, MIDI, REST/WebSocket, and an MCP server are all *views* onto that same tree.
5. **Open standards over proprietary formats.** Hap (not DXV), ISF and FFGL (not a closed plugin API), Spout, Syphon, NDI, OSC, Art-Net/sACN, and Ableton Link.

## 2. Process and thread layout

```
┌──────────────── Main / UI thread ────────────────┐
│ UI (immediate-mode) ─ edits ─▶ Command bus ──┐   │
└──────────────────────────────────────────────┼───┘
                                               ▼
┌──────────── Engine (authoritative model) ───────────────────────┐
│ Composition tree · Param store · Undo stack · Preset I/O        │
│ Clock (BPM/Link/LTC) · Modulation evaluator (per frame)         │
└───────┬───────────────┬────────────────┬────────────────┬──────┘
        ▼               ▼                ▼                ▼
  Render thread    Media workers     Audio thread      Control I/O
  (GPU graph)      (decode → PBO/    (input → FFT →    (MIDI, OSC,
                    staging upload)   bands, onsets)    Art-Net, HTTP/WS)
        │
        ▼
  Outputs: windows/displays · Spout/Syphon · NDI · recorder · DMX pixel-map
```

- **Command bus:** all mutations (UI, MIDI, REST) become commands → the engine applies them between frames → changes are broadcast as diffs. This gives undo/redo, network sync, and thread safety from a single mechanism.
- **Per-frame order:** advance the clock, evaluate phase sources and modifiers, resolve clip states (trigger, transport, autopilot), build the render list, execute the GPU graph, present and send outputs.

## 3. Core modules

| Module | Responsibility | Notes / prior art |
|---|---|---|
| `core/model` | Composition, Deck, LayerGroup, Layer, Column, Clip, CrossFader, Tempo | Mirror the REST schema shape in [rest-api.md](../research/evidence/rest-api.md) |
| `core/param` | Typed params (Range, Int, Bool, Choice, Color, Text, Event, File, Points); ranges; IDs; paths | Each param holds `{value, min, max, default, phaseSource, modifiers[]}` |
| `core/modulation` | Phase sources: Static, Timeline(ms/beats), Transport, BPM, FFT band, Link-to-param, Dashboard dial, LTC. Modifiers: Envelope/ADSR, LFO, Expression, Jitter, Smooth | Expressions: [ExprTk](https://www.partow.net/programming/exprtk/) (MIT) or a tiny custom evaluator |
| `core/clock` | Master BPM, tap, nudge, resync; beat/bar phase; quantized launch (beat snap) | Ableton Link SDK (**GPLv2 or commercial**); MIDI clock in; LTC via libltc (LGPL) |
| `render/rhi` | Thin GPU abstraction: textures, render targets, pipelines, uniform buffers | Start on one API; keep the interface backend-neutral |
| `render/graph` | Per-frame DAG: clip source → clip FX → layer FX → blend into group → group FX → composition FX → outputs | Ping-pong render targets; texture pool |
| `render/mixers` | Blend modes (Normal, Add, Screen, Multiply, Overlay, Difference, Lighten/Darken, Luma/Alpha key, …) + transitions | Write them from public blend-mode math (W3C Compositing spec) |
| `render/fx` | Built-in effects and generators as shaders | **ISF** as the native shader format, so the existing library of ISF shaders is usable from day one |
| `plugins` | ISF loader, FFGL 2.x host (effect/source/mixer), later a node-graph | FFGL SDK is BSD-licensed |
| `media` | Demux/decode: Hap/HapQ/Hap Alpha (GPU-compressed, DXT/BC upload), H.264/HEVC/ProRes via FFmpeg, images, image sequences | Hap codec (FreeBSD licence); FFmpeg (LGPL, dynamic link) |
| `audio` | Device I/O, FFT, band energies, onset/BPM detection, clip audio playback | miniaudio (public domain) + KissFFT or pffft |
| `io/video` | Spout (Win), Syphon (mac), NDI send/recv, capture (webcam via MF/AVFoundation; DeckLink later) | NDI SDK has its own licence terms |
| `io/control` | MIDI in/out with feedback, OSC in/out, keyboard, Art-Net/sACN DMX in; mapping presets per controller | RtMidi (MIT), oscpack or liblo |
| `output` | Screens → slices (input rect → warped output mesh), masks, soft-edge blend, LED fixtures → Art-Net/sACN | Phase 3 |
| `api` | HTTP REST + WebSocket push over the model paths, OpenAPI spec, then an MCP server | Generate the OpenAPI spec and the MCP tools from the model schema |
| `persist` | Composition and preset files (JSON, versioned schema with migrations) | Use your *own* format; don't read or write `.avc` |
| `ui` | Clip grid, layer strip, properties panel, browser, preview/output monitors, mapping-learn mode | Dear ImGui for speed; reconsider later |

## 4. Render graph detail

```
for each layer (bottom → top):
    tex = clip.source.render()           # decode frame or run generator shader
    tex = clip.effects.apply(tex)        # DryWet wrapper: mix(in, fx(in), opacity)
    tex = layer.effects.apply(tex)
    if layer.transition.active: tex = mixer(prevClipTex, tex, t)
    groupAcc = layer.blend(groupAcc, tex, layer.opacity)
compAcc = composition.effects.apply(blend all groups)
compAcc = crossfader(A-side, B-side) if used
outputs: for each screen → for each slice → sample compAcc (or a routed layer) → warp mesh → target
```

Allocate textures at the composition resolution from a pool. Clips with a different native size get fitted (fit/fill/stretch) at the source stage.

## 5. Parameter and modulation spec (MVP subset)

```text
Param {
  id: u64 (stable), path: "/composition/layers/2/video/opacity",
  type: Range|Int|Bool|Choice|Color|Text|Event|File,
  value, default, range{min,max}, 
  phase: Static | Timeline{durationMs|beats, mode: loop|bounce|once, curve}
       | BPM{multiplier, pattern} | FFT{band, gain, threshold, attack, release}
       | Link{sourceParamId} | Dashboard{dial 1..8},
  modifiers: [Envelope|LFO|Expression|Smooth],
  mappings: [Midi{ch,cc|note,mode}|Osc{addr}|Key{code}|Dmx{univ,ch}]
}
evaluate(param, frameCtx) -> value   // pure function, runs once per frame on the engine thread
```

## 6. Tech stack

> **Decided 2026-11-30: Option A — C++20 + OpenGL 4.1 core baseline** (Windows first, MSVC + CMake; 4.1 keeps macOS possible, 4.6 features opt-in later). GPU calls stay behind `render/rhi` so a Vulkan/Metal backend can be added later. Deps fetched via CMake FetchContent: GLFW (zlib), nlohmann/json (MIT). GL functions loaded by a small in-repo loader.

| Option | Pros | Cons |
|---|---|---|
| **A. C++20 + OpenGL 4.6 → later Vulkan/Metal behind the RHI** *(recommended for v0)* | FFGL, ISF, Spout, and Syphon are all GL-native, so this is the shortest route to a working show tool. It is also the path Arena itself took. | macOS GL is deprecated (capped at 4.1); a second backend comes later |
| B. Rust + wgpu (D3D12/Vulkan/Metal) | Modern and safe, cross-platform from day one, WGSL via naga can translate ISF GLSL | Spout and FFGL interop is harder (GL plugins need a GL context plus shared-texture bridging); fewer VJ-specific crates |
| C. Engine embedded in Unreal or TouchDesigner | Huge feature set right away | Not really "your own" software; licensing constraints; hard to make a lean VJ UX |

Everything else is the same under A or B: FFmpeg + Hap, miniaudio, RtMidi, oscpack, NDI SDK, Ableton Link, Dear ImGui (or egui for B).

## 7. Open decisions

1. ~~Language and GPU API~~ — decided: C++20 + OpenGL (§6).
2. **Platforms:** defaulting to Windows-first (Spout, DX interop); macOS needs a Metal backend later.
3. **Licensing model** for Palantir. Ableton Link is GPLv2 unless you get a commercial licence, and FFmpeg must be dynamically linked (LGPL). These choices force the answer to open-source vs. closed.
4. **Plugin strategy:** ISF only for MVP (recommended), with FFGL hosting in v1.
5. **Node-graph editor (Wire-like):** postponed to after v1 in this plan, then built early as M8 (see the roadmap). Graphs are `.pgraph` files that run wherever ISF does.
