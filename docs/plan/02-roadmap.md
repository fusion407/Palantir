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

## M2 — Parameters and modulation (3 wks) · §5, §6, §7
- The param system from architecture §5, with a properties panel generated from param metadata.
- Effect chains (ISF effects) on clip, layer, and composition, using a dry/wet wrapper.
- BPM clock (tap, nudge, resync), Timeline and BPM phase sources, beat-snap launching.
- Audio input → FFT → bands → the FFT phase source.
- **Done when:** an effect parameter pulses on the beat and another reacts to bass.

## M3 — Live control (2–3 wks) · §12, §8
- MIDI learn (CC/note), feedback to controller LEDs, keyboard shortcuts, mapping presets.
- OSC in/out over the param path space.
- Transitions (clip and layer), autopilot, cue points, play modes (loop, bounce, once, random).
- **Done when:** a full set can be played from one MIDI controller without touching the mouse.

## M4 — Interop and persistence (2–3 wks) · §10, §11, §4
- Save and load compositions and presets (versioned JSON).
- Spout (Win) / Syphon (mac) in and out. NDI in and out.
- Output recorder (Hap or ProRes via FFmpeg).
- FFGL 2.x host (effect, source, mixer).
- **Done when:** Palantir slots into a show with OBS, TouchDesigner, or another VJ app over Spout/NDI.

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
