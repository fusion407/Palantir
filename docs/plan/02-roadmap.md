# Palantir — roadmap (draft v0.1)

Milestones are ordered so that each one leaves you with something you can perform with. The Arena feature each milestone covers is listed for traceability ([feature map](../research/01-resolume-arena-feature-map.md) § numbers).

## M0 — Skeleton (1–2 wks) — ✅ first cut done 2026-11-30
- ✅ CMake build, GL loader, output window (F = fullscreen, --monitor N). ⏳ CI, logging, crash handler.
- ✅ ISF single-pass generator loader with hot-reload; ⏳ image/audio inputs, multi-pass.
- Window plus GPU context, a texture pool, and one fullscreen output on a second display.
- An ISF shader loader: render one generator to the output.
- **Done when:** an ISF generator plays fullscreen at 60 fps.

## M1 — Clip grid MVP (3–4 wks) · §1, §2, §3 — 🟡 first cut done 2026-11-30
- ✅ Model: Composition → Layers × Columns → Clips. Command bus (`core::Engine::apply`), snapshot undo/redo that leaves play state alone and merges slider drags into one step.
- ✅ Hap / Hap Alpha / Hap Q playback with in-repo QuickTime reading/writing plus the Vidvox codec. Frames decode on a worker thread per clip and upload as compressed textures. Hap R (BC7) code path exists but is untested. ⏳ Hap Q Alpha, FFmpeg fallback for H.264.
- ✅ 9 blend modes, layer opacity / bypass / clear, master opacity, column trigger (keys 1–9), clear all.
- ✅ UI (Dear ImGui): clip grid with live thumbnails, preview, separate output window (fullscreen on a chosen monitor), library browser, drag from library or Explorer, drag-to-move, right-click remove.
- ✅ `hapgen` test-clip generator. Unit tests for the engine and for .mov/Hap round-trips.
- ⏳ Not yet: clip loop modes and speed UI, a shared decode pool (currently one thread per clip), ISF hot-reload inside the grid, save/load (M4), and a 4-layer 1080p60 Hap stress test.
- **Done when:** you can fire columns of looping Hap clips across 4 blended layers at 1080p60.

## M2 — Parameters and modulation (3 wks) · §5, §6, §7 — ✅ done 2026-11-30
- ✅ Param system (`core/param`):
  - Types: Float, Int, Bool, Color, Point2D.
  - Each param has a value, a range and a phase source: Manual, Timeline (seconds), BPM (beats) or Audio (band, gain, threshold).
  - 6 shapes, with a from/to output range.
  - Properties panel built automatically from param metadata. Live values show as progress bars.
- ✅ ISF effect chains on clip, layer and composition:
  - Each effect has dry/wet mix, bypass, move up/down and remove.
  - Effects are added from the library by drag or combo.
  - ISF image inputs (`inputImage`, `IMG_*` macros) supported. 5 bundled effects: zoom, rgb_split, brightness_contrast, kaleidoscope, flash.
- ✅ BPM clock (`core/clock`): tap (key T), BPM edit without a phase jump, nudge, bar resync, beat indicator. Launch quantize (Off / Beat / Bar) with pending cells blinking.
- ✅ Audio: miniaudio capture → 2048-point FFT → Bass / Low-mid / Mid / High / Level, with fast attack and smooth release. Spectrum and band meters in the UI. `--fake-audio` adds a synthetic kick for testing.
- ✅ **Done-when verified:**
  - Demo: layer-1 zoom pulses on every beat (BPM / Pulse), and the composition RGB split follows bass (Audio / Bass, threshold 0.3).
  - Captures just before and just after a kick show the difference. The `[mod]` log shows, e.g., zoom 1.00 → 1.05 and rgb amount 0.000 → 0.031.
- 27 unit tests (engine, clock, quantize, modulation, effects, FFT/bands, Hap round-trip).
- ⏳ Follow-ups:
  - Modifier stack (envelope/LFO/expression) on top of phase sources.
  - Audio device picker.
  - Ableton Link (M7).
  - Per-clip transport time for Timeline sources (currently global time).
  - Modulation of Color/Point2D params.

## M3 — Live control (2–3 wks) · §12, §8 — 🟡 built 2026-11-30; done-when needs hardware
- ✅ Param paths (`core/paths`): `layers/2/opacity`, `layers/1/clips/3/params/scale`, `composition/effects/1/mix`, …
- ✅ Mappings (`control/mapping`, `control/router`):
  - Inputs: MIDI note / CC, key, OSC address.
  - Actions: param, trigger clip / column, clear layer / all, tap, resync, next / previous column.
  - **Learn mode:** click a target, then move a control.
  - **LED feedback:** pad velocities for playing / pending (blinks) / loaded / empty, CC echo for faders.
  - Saved automatically to `%APPDATA%\Palantir\mappings.json`. Named presets go in `…\controllers\`.
  - 8×8 grid template (APC mini-style layout).
- ✅ MIDI I/O via RtMidi: pick in/out ports in the Control tab, or `--midi-in/--midi-out NAME`.
- ✅ OSC in/out (`control/osc`): own codec (messages + bundles) over UDP. Built-in address space `/palantir/...`. Feedback at 30 Hz, changed values only.
- ✅ Transport:
  - Play modes: Loop / Bounce / Once & hold / Random frame per beat.
  - Reverse. Speed is a modulatable param, and playheads are integrated so changing speed doesn't jump.
  - 4 cue points per clip (Set / Go).
- ✅ Layer crossfade transitions (seconds). Autopilot: next or random clip every N beats or seconds, landing exactly on the boundary.
- ✅ Verified:
  - 41 unit tests.
  - An OSC end-to-end script drove the running app over UDP (column trigger, layer clear, opacity, BPM, effect mix) and received 69 feedback addresses back.
  - A mid-crossfade capture shows both clips blended.
- ⏳ **Done-when not verified:** no MIDI controller (or virtual port) on the dev machine, so MIDI input and LED feedback are tested only with synthetic events. The grid template follows the APC mini's published layout but hasn't been tried on one.
- ⏳ Follow-ups:
  - Clip-level transition override and transition blend modes.
  - "Once & clear" play mode (needs clip-end events).
  - MIDI clock in.
  - Relative / endless encoders.
  - OSC query (OSCQuery) for discovery.

## M4 — Interop and persistence (2–3 wks) · §10, §11, §4 — 🟡 done 2026-12-01 except NDI
- ✅ Compositions (`core/serialize`):
  - Versioned JSON `.palantir` files.
  - Stores media paths both absolute and relative, so a project folder can be moved.
  - Params are rebuilt from the current shader or plugin, then saved values are applied by name.
  - Missing media is reported as a warning, not an error.
- ✅ File handling: New / Open / Save / Save As with native dialogs (Ctrl+N/O/S, Ctrl+Shift+S), an unsaved marker, and `palantir show.palantir` on the command line.
- ✅ Spout (`video/spout_io`, SpoutGL 2.007h built from source):
  - Output sender ("Palantir").
  - Live senders appear in the library and can be dragged onto the grid as Spout clips.
- ✅ Recorder (`media/recorder`):
  - REC / Ctrl+R records the output to Hap at 30 fps.
  - Multi-threaded DXT1 and Snappy encoding, with frames reordered for writing. Frames are dropped (and counted) instead of stalling the show.
  - Files go to `Videos\Palantir`, and play back in Palantir.
- ✅ FFGL 2 effect host (`core/ffgl_meta`, `render/ffgl_host`, `core/ffgl_abi.h`):
  - Loads `plugins/*.dll` and maps parameters by name, including ranges and types.
  - Passes time and beat info to plugins and restores GL state after each call.
  - `palantir_test_invert.dll` is a test plugin built with the project.
- ✅ Verified:
  - 46 unit tests.
  - End to end with the app: a composition opened from disk with the FFGL plugin gives the exact inverse (per-channel average sum = 255).
  - A second Palantir instance shows the first one's output over Spout, pixel-identical.
  - A 58-frame recording (0 dropped) plays back identically.
- ⏳ Not done:
  - **NDI**: needs the NDI SDK and accepting its licence, which you have to do.
  - FFGL sources and mixers (effects only).
  - Syphon (macOS).
  - "Relocate missing media" UI.
  - Recording audio.

## M5 — Remote API (2 wks) · §13
- HTTP REST + WebSocket mirroring the model, plus a generated OpenAPI spec.
- Thumbnail and snapshot endpoints. A small web remote.
- MCP server generated from the same schema.
- **Done when:** a phone browser can trigger clips, and an AI assistant can build a composition.

## M6 — Advanced output (4–6 wks) · §9
- Screens → slices (input crop → output quad/grid/bezier warp), masks, soft-edge blending.
- Layer/group routing into slices.
- LED fixtures → Art-Net and sACN pixel mapping.
- **Done when:** content maps onto a 3-projector blended surface plus an LED strip.

## M7+ — Pro features (ongoing) · §6, §14, §0
- Ableton Link, LTC/SMPTE, MIDI clock.
- Decks, groups, crossfader A/B.
- ML effects with ONNX Runtime (depth, person segmentation) using open models (Depth-Anything, MODNet — check each model's licence).
- A node-graph editor for user-built effects (Wire-equivalent).
- Capture cards (DeckLink), DJ-deck sync (TCNet/StageLinQ, where protocols are licensable).

## Immediate next steps
1. Decide the open questions in [01-architecture.md §7](01-architecture.md#7-open-decisions), above all the language/GPU API choice.
2. Scaffold M0 in this repo.
3. Collect a test-media kit: Hap-encoded loops (encode your *own* footage; the Arena demo media is licensed to Resolume) and a set of public ISF shaders.
