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
- **Done when:** you can fire columns of looping Hap clips across 4 blended layers at 1080p60. ✅ Verified in M16 (Release build): 4 layers of 1080p60 Hap / Hap Q / Hap Alpha / Hap Q Alpha, 0% of movie frames late, about 6.5 ms per frame.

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
  - ~~Modifier stack (envelope/LFO) on top of phase sources~~ (M19; expressions not done).
  - Audio device picker.
  - Ableton Link (M7).
  - ~~Per-clip transport time for Timeline sources~~ (M21: *restart with clip*).
  - ~~Modulation of Color/Point2D params~~ (M20).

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
  - ~~Clip-level transition override and transition blend modes~~ (M21).
  - ~~"Once & clear" play mode~~ (M21).
  - MIDI clock in.
  - ~~Relative / endless encoders~~ (M22).
  - ~~OSC query (OSCQuery) for discovery~~ (M22).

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
  - ~~FFGL sources~~ (M17). FFGL mixers are still not supported.
  - Syphon (macOS).
  - ~~"Relocate missing media" UI~~ (M15).
  - ~~Recording audio~~ (M18).

## M5 — Remote API (2 wks) · §13 — ✅ done 2026-12-01
- ✅ `api/http_server`: an HTTP/1.1 + WebSocket server (RFC 6455) built on its own sockets.
  - It is polled on the main thread, so handlers apply commands to the engine directly with no locking.
  - Listens on 127.0.0.1:8080 by default. `--http-host 0.0.0.0` lets a phone on the LAN connect.
- ✅ `api/rest_api`: about 36 routes covering the composition, params (by path, value or normalized), modulation sources, clips, columns, layers, transport, cues, effects, tempo, undo / redo, library, open / save, `output.jpg`, and clip `thumbnail.png`.
  - `GET /api/v1/openapi.json` serves an OpenAPI 3.1 spec.
  - The WebSocket at `/api/v1/ws` pushes the full state on every change (up to 10 Hz) and a message on every beat.
- ✅ Web remote (`web/index.html`), served at `/`:
  - Beat bar, BPM with Tap / Resync / Prev / Next, a clip grid with live thumbnails, layer opacity, master, and an output preview.
  - Works on phones (sticky layer names, horizontal scroll).
- ✅ `palantir_mcp.exe`: an MCP stdio server with 20 tools. They cover state, the library, triggering, assigning clips, layers, params, modulation, effects, tempo, undo, open / save, and an image snapshot.
- ✅ Verified:
  - 50 unit tests, including the SHA-1 and WebSocket-accept test vectors from the RFCs and REST routes driven without a socket.
  - End to end against the running app: REST changes, both image endpoints, a WebSocket that received state and beat messages, and MCP (initialize, tools/list, trigger, modulate, image snapshot, error path).
  - The web remote in a browser, desktop and phone width: tapping a column triggered it.
- ⏳ Follow-ups:
  - The MCP tools are hand-written next to the OpenAPI route table rather than generated from it.
  - ~~No authentication~~ (M22: access token).
  - ~~The WebSocket is push-only~~ (M22: it takes requests).

## M6 — Advanced output (4–6 wks) · §9 — ✅ done 2026-12-01 (masks added in M7d, the rest of the gaps in M13)
- ✅ Model (`core/output`):
  - Screens hold slices. Each slice has an input rect, a warp grid (1–8 × 1–8, straight or Catmull-Rom smooth), soft edges on each side with curve and gamma, and brightness.
  - LED fixtures: N pixels along a line, with universe, start channel, colour order and brightness.
  - The output setup lives in the composition, so it's saved with the show and editable through undo and the API (`GET/PUT /api/v1/output`).
- ✅ Rendering: warp meshes tessellated at 8 subdivisions per cell. Slices that overlap within one screen add up.
- ✅ Routing: a slice can show a single layer (after its effects, scaled by its opacity) instead of the whole composition.
- ✅ Windows: one output window per screen, each windowed or fullscreen on a chosen monitor. With no screens, the original single output is kept.
- ✅ LED: Art-Net (ArtDmx) and sACN/E1.31 packet builders (`control/dmx`) and a sender at ~40 Hz. Pixels never straddle universes (170 per universe).
- ✅ Editor (toolbar "Output setup"): lists and settings for screens, slices and fixtures, a 3-projector preset, drag handles for input rects and LED lines on the composition, and warp handles on the live screen preview.
- ✅ **Done-when verified:**
  - **3-projector blend:** capturing all three screens and summing them in linear light rebuilds the composition. The overlap zone comes out at 0.999 of the original light (unblended would be 2.0), with a mean error of 0.002.
  - **LED strips:** Art-Net universe 3 and sACN universes 7–8 were captured from the running app. A 200-pixel GRB strip split correctly across universes, with pixels within 6/255 of the frame.
  - 57 unit tests.
- ⏳ Not done:
  - ~~Polygon masks per slice~~ (M7d; feathered edges in M13).
  - ~~Black-level compensation~~ (M13).
  - Grouping layers for routing (single layers only).
  - ~~Matrix/2D LED fixtures~~ (M13).
  - ~~Art-Net discovery (ArtPoll)~~ (M14).

## M7+ — Pro features (ongoing) · §6, §14, §0
### M7a — ✅ done 2026-12-01
- ✅ A/B crossfader:
  - `composition/crossfader` is a param, so it can be mapped, modulated and set over OSC or the API.
  - Linear or constant-power curve.
  - Each layer has a side (–, A or B) on its panel.
- ✅ Layer solo (S): while any layer is solo, only solo layers show.
- ✅ Layer groups: the group's opacity (`groups/N/opacity`) and bypass apply to every member. Managed from layer properties or `POST/PUT/DELETE /api/v1/groups`.
- ✅ Follow MIDI clock (Control tab):
  - Tempo comes from a least-squares fit over 4 beats of 24-ppq pulses, so ±2 ms jitter still gives ±0.3 BPM.
  - MIDI Start resyncs the bar.
- ✅ Verified:
  - 62 unit tests.
  - A REST-driven crossfader sweep on the running app goes from layer A only, to a mix, to layer B only.
- ⏳ MIDI clock hasn't been tried with real hardware: there are no MIDI input ports on the dev machine.

### M7b — ✅ done 2026-12-01
- ✅ Decks: separate column and clip grids that share the composition's layers.
  - Deck tabs above the grid, with right-click to rename or remove. The `select-deck` mapping action works from MIDI.
  - Over OSC: `/palantir/decks/N/select`. Over REST: `/api/v1/decks…`.
- ✅ Clips keep playing across a deck switch and across undo. They become *held* (shown as `>` on the layer) until the layer is retriggered or cleared. This keeps the "undo never stops a clip mid-show" rule.
- ✅ Decks are saved in `.palantir` files. The active deck stays in the original fields, so older files still open.
- ✅ Verified:
  - 66 unit tests.
  - On the running app, switching to an empty deck kept all three layers playing, and the output stayed live.

### M7c — ✅ done 2026-12-01
- ✅ LTC timecode in (`core/ltc`): a clean-room SMPTE biphase-mark decoder and encoder, with no libltc / LGPL dependency.
  - Adaptive bit timing and noise hysteresis. Tolerates inverted, quiet and noisy signals.
  - Detects 24/25/30 fps.
  - Latency: half a bit cell.
- ✅ Timecode cues: trigger a column when incoming timecode passes a time. Cues fire only during forward play, not on jumps or dropouts.
  - Saved with the composition and undoable.
  - Edited in the Control tab (*+ Cue* uses the current timecode). Over REST: `GET /api/v1/timecode`, `PUT /api/v1/timecode/cues`.
- ✅ Verified:
  - 72 unit tests, covering round-trips at 24/25/30 fps and 44.1/48 kHz, decoding through noise and inversion, and cue logic.
  - End to end with a synthesized LTC feed from 00:00:58:00 (`--fake-ltc`): cues fired at 00:01:00:00 → column 3 and 00:01:01:12 → column 5.
- ⏳ Not done:
  - LTC is read from the default input's mono mix: there's no per-channel picker yet.
  - No clip transport that chases timecode.
  - Not tested with a real timecode source.

### M7d — ✅ done 2026-12-01 (earlier milestones' leftover gaps)
- ✅ Multi-pass ISF: `PASSES` with named `TARGET` buffers sized by `$WIDTH`/`$HEIGHT` expressions, `PERSISTENT` (ping-pong) and `FLOAT` buffers, and `PASSINDEX`. `effects/trails.fs` is an original two-pass feedback effect.
- ✅ Shader hot-reload in the grid: ISF clips and effects reload within 0.5 s of saving. On a compile error the old program keeps running and the error is shown.
- ✅ Hap Q Alpha (`HapM`): a YCoCg DXT5 colour plane plus an RGTC1 alpha plane. `hapgen` writes `ring_hapqalpha.mov`.
- ✅ Shared decode pool (2–8 threads, sized to the CPU) instead of one thread per movie clip. It's safe to remove a clip while its frame is queued.
- ✅ Slice polygon masks: concave polygons (even-odd rule, up to 32 points), with an invert option. Points are dragged on the output canvas.
- ✅ Audio input device picker (Audio panel combo, `--audio-device NAME`).
- 🐞 Fixed: argument-dependent lookup made the multi-pass renderer call `std::bind` instead of `isf::bind`. MSVC only reported it as a discarded-value warning. Now visually verified.
- ✅ Verified:
  - 77 unit tests, covering decode-pool stress with 24 players, Hap Q Alpha plane equality, ISF size expressions, and polygon masks.
  - Renders: trails smearing scrolling bars, a Hap Q Alpha ring over bars, and an L-shaped mask clipping a screen.

### M8 — Node-graph editor — ✅ done 2026-12-01
Wire-equivalent, in an original design.
- ✅ `.pgraph` files (JSON): nodes, typed links (value or texture), and editor positions.
- ✅ 23 node types: 9 value nodes on the CPU and 14 texture nodes on the GPU, one render target per texture node.
- ✅ Cycles are refused, except through a Feedback node, whose input reads the previous frame.
- ✅ Param nodes become clip/effect parameters, so they work with modulation, MIDI, OSC and the API.
- ✅ Graphs work everywhere ISF does: as generator clips, and as effects on clips, layers and the composition. Saved compositions rebuild their params on load.
- ✅ Hot reload: a saved graph reloads in every clip and effect that uses it. `RefreshSourceParams` rebuilds their params and keeps values (and ids, so mappings survive) by name.
- ✅ Editor window: node canvas, pins, bezier links, an add-node menu, inline value and option editing, live per-node thumbnails and values, a preview, undo/redo, and auto-save. Library buttons create new graphs.
- ✅ Bundled examples: `graphs/pulse-rings.pgraph` (generator) and `graphs/fx-trails.pgraph` (effect).
- ✅ Verified:
  - 85 unit tests: connection rules, evaluation order with feedback, file round trip, value nodes, params on clips and effects, refresh and reload.
  - Renders of both example graphs, and a capture of the editor.
  - Live hot reload through the REST API: adding a Param node to a playing clip's file added the param and kept the edited value of the existing one.
- Not done yet: graph-in-graph (sub-graphs), image file nodes, and zoom on the editor canvas.

### M9 — Timecode chase — ✅ done 2026-12-01
- ✅ Per clip: *Chase timecode* with a start timecode. The playhead is the incoming LTC minus the start, so the clip follows timecode through jumps and rewinds; before the start it shows its first frame, and without a signal it holds.
- ✅ `TimecodeClock`: turns decoded frames into a smooth clock. It free-runs between frames, filters the jitter of audio buffers, relocks on jumps, and drops the lock after 0.5 s without a frame.
- ✅ The audio input opens every channel of the device. Analysis uses the mix; LTC can be read from one chosen channel (*LTC channel*, `--ltc-channel N`).
- ✅ Saved in composition files; REST `PUT /layers/{n}/clips/{m}/transport` takes `chaseTimecode` and `chaseStart`.
- ✅ Verified:
  - 87 unit tests, including the clock (free-run, filtering, dropout, relock) and chase through the engine, files and REST.
  - Live with synthesized LTC from 01:00:20:00: after chase was turned on over REST with start 01:00:00:00, layer 1's playhead read 29.30 s at timecode 01:00:29:06, while free-running layers read 9.48 s.
- Not verified: a real multi-channel interface carrying LTC on one channel (no such hardware here).

### M10 — Graph follow-ups — ✅ done 2026-12-01
- ✅ **Image file** node: PNG, JPEG, BMP, TGA and GIF (first frame) through stb_image, with fit, fill and stretch. It reloads when the file changes.
- ✅ **Sub-graph** node: runs another `.pgraph` inside a graph. Its params become slots p1..p6, labelled, ranged and defaulted by the inner params; an effect sub-graph receives the node's image input. Loops (a graph containing itself, directly or further down) and nesting deeper than 8 are refused with an error on the node. Editing an inner graph reloads every graph that uses it.
- ✅ Node files are stored relative to the graph file.
- ✅ Editor: mouse-wheel zoom (30–200%) around the cursor, a file button on image and sub-graph nodes (red with a tooltip when the file can't be used), *Open sub-graph*, and a *Graphs* menu.
- ✅ Bundled example: `graphs/card-mirror.pgraph` (a test card through the `graphs/parts/mirror-tint.pgraph` sub-graph, hue swept by an LFO), plus `graphs/images/test-card.png`.
- ✅ Verified:
  - 90 unit tests, including slot names, path resolution, the sub-graph info and connection rules, file round trip, and PNG decoding.
  - Editor captures at 100% and 60% zoom, and of a graph that contains itself, whose node shows the error.
  - The example played as a clip through the REST API, captured at 1920×1080.
- Not verified: editing by mouse (picking files, zooming with the wheel), and hot reload of an edited inner graph while it plays.

### M11a — Ableton Link — ✅ done 2026-12-01
Used under GPLv2+, as you decided: builds that are distributed must be GPL (README, "Licence").
- ✅ Link SDK 3.1.5 fetched by CMake. `sync::LinkSync` wraps the session; while it is on, the session sets the BPM clock's tempo and bar phase (quantum 4) every frame (`cmd::SyncClock`, which counts as a state change only when the tempo moves).
- ✅ Local tempo changes (typed, tapped, MIDI clock, REST) go to the session.
- ✅ UI: Control tab → *Ableton Link*, with the peer count. CLI `--link`. REST `GET /tempo` reports `link: {enabled, peers}`; `PUT /tempo {"link": true}` turns it on.
- ✅ Verified:
  - 94 unit tests, including clock alignment, the engine command, the wrapper and REST.
  - Live: two Palantir instances, started at 140 and 120 BPM, found each other (1 peer each). The second took the session's 140; setting 128 on the second moved both to 128, with bar phases within 0.013 beats of each other (two separate HTTP reads).
- Not verified: Link with a DAW or DJ app (none here). When a peer leaves, the others still count it for a few seconds until Link times it out.

### M11b — AI depth and segmentation nodes — ✅ done 2026-12-01
- ✅ `tools/fetch-ml.ps1` downloads ONNX Runtime 1.24.4 with DirectML (NuGet, MIT), MiDaS v2.1 small (MIT) and U²-Net-p (Apache 2.0) into `deps/ml`, checking SHA-256 hashes. CMake enables ML when they are there and copies the DLLs and models next to the executables.
- ✅ `ml::ModelRunner`: loads a model on a worker thread (DirectML first, else CPU), takes the newest frame without blocking (latest wins), and returns a normalized 0..1 map.
- ✅ Graph nodes *Depth (AI)* and *Segment (AI)* (mask or cut-out, threshold, softness). The input is shrunk to the model's size and read back only when the model is free.
- ✅ Examples: `graphs/ai-cutout.pgraph` and `graphs/ai-depth-fog.pgraph`.
- ✅ Verified:
  - 96 unit tests. The real models run: segmentation scores a bright disc 1.00 inside and 0.00 outside, depth returns a finite, normalized 256×256 map, and a missing model reports an error.
  - Both example effects on a test-card clip through the REST API, captured at 1920×1080.
- Measured on this machine (CPU): depth about 33 ms, segmentation about 200 ms per frame. **DirectML did not load:** Windows here has DirectML 1.0 (2020), which is too old for this ONNX Runtime. The DirectML redistributable is a separate 200 MB download under Microsoft's own licence, so it was left out.
- Not verified: a real person in front of a camera (no camera input yet; U²-Net-p finds the main subject, not people specifically), and the frame-rate cost of the readback.

### M11c — NDI® in/out — ✅ done 2026-12-01
NDI® is a registered trademark of Vizrt NDI AB (https://ndi.video/).
- ✅ Built against the NDI 6 SDK when it is found (`NDI_SDK_DIR`, the default install path, or `PALANTIR_NDI_SDK`). The runtime is loaded at run time from the user's NDI install (`NDI_RUNTIME_DIR_V6`) and not shipped, which keeps GPL builds clean; without it, NDI is disabled and nothing else changes.
- ✅ Output sender (toolbar *NDI®*, `--ndi-out`, `--ndi-name`), with the receiver count in its tooltip.
- ✅ NDI sources as clips: a new source kind (`ndi`, saved with the sender name), **[NDI]** items in the library to drag onto the grid, and `kind: "ndi"` in the REST API.
- ✅ A link to https://ndi.video/ next to the NDI controls and the source list, and the trademark notice, as the NDI SDK licence requires.
- ✅ Receiving asks NDI for BGRA and swaps red and blue: with this runtime, NDI's RGBA conversion returned the bytes rotated (B,A,R,G).
- ✅ Verified:
  - 98 unit tests. A loopback test sends a 320×180 gradient, finds it on the network (0.3 s) and receives it within 5 levels per channel.
  - Live: instance A played `card-mirror` and sent it over NDI. Instance B found "BRADY-DESKTOP (Palantir A)" in its library, played it as a clip, and its 1920×1080 capture matches A's output.
- ✅ Fast sending (follow-up the same day). The output is flipped by a framebuffer blit and read into a ring of three pixel-pack buffers without waiting. A buffer is mapped only once its fence has signalled, a few frames later. Frames go to NDI's async send, so compression runs on NDI's thread, and sending is capped at 60 fps whatever the render rate. Measured at 1080p with the same clip: 165 fps without NDI, about 90 fps with the first, synchronous version, and 163 fps (minimum 157) now. Picture checked end to end with the asymmetric test card: orientation and colours match.
- Costs: the sent picture trails the output by about 2–3 frames. B stalled for about 0.4 s once when its receiver connected.
- Not done: NDI audio, a setting for the send rate (fixed at 60 fps), and testing with NDI hardware or other NDI apps (Studio Monitor, Test Patterns).

### M12 — Camera and capture-device input — ✅ done 2026-12-01
- ✅ `video::CameraReceiver` (Windows Media Foundation, part of Windows: no extra licence). Each device is captured on its own detached thread, so closing never waits on a camera that stopped sending, and clips using the same device share one capture. The source reader converts YUV/MJPG to RGB. It picks the largest native mode up to 1920×1080, then the highest frame rate. A device that fails (busy, unplugged) is retried every few seconds.
- ✅ New clip source kind `camera` (device name), saved in compositions. **[CAM]** items in the library to drag onto the grid; REST `kind: "camera"`; the device list refreshes in the background.
- ✅ Verified:
  - 100 unit tests: the camera kind through the engine, files and REST, device listing, and an unknown device reporting an error.
  - Opt-in capture test (`PALANTIR_TEST_CAMERA`), numbers only, no images kept: the USB "SD webcam 5160" delivered 1280×720 at about 20 fps, and "Iriun Webcam" 1920×1080 at 27 fps (black: no phone connected).
  - In the app: the webcam as a clip rendered at 165 fps, and the output's average brightness matched the camera's (157 vs 161/255). The capture was deleted without being looked at.
- Not done: picking a resolution or frame rate per clip; DeckLink, AJA and Datapath SDK capture; audio from capture devices. The NDI Webcam virtual camera delivers no frames until it is pointed at an NDI source in NDI Tools.

### M13 — Advanced-output follow-ups — ✅ done 2026-12-01
- ✅ **Feathered masks:** a per-slice *Mask feather* (fraction of the screen height). The fade is measured from the polygon outline on the visible side, so inverted masks feather too, and it's aspect-correct. `core::maskFactor` mirrors the shader for tests.
- ✅ **Black-level compensation:** a per-slice *Black level* lift, applied only outside that slice's soft-edge blend zones and never inside the mask, as `c + lift·(1 − c)`, so whites are untouched. `core::blackLift` mirrors it.
- ✅ **LED matrices:** fixtures have a *Layout* (line or matrix). A matrix is columns × rows over a rectangle, with a first-pixel corner, rows or columns first, and zig-zag wiring. DMX splits across universes as before (170 pixels each). The editor draws the rectangle, the wiring path and pixel 0.
- ✅ Saved in compositions and through REST `/output` (`maskFeather`, `blackLevel`, `layout`, `cols`, `rows`, `start`, `vertical`, `snake`).
- ✅ The test runner now reports Debug-CRT assertions as text instead of a blocking dialog.
- ✅ Verified:
  - 103 unit tests, covering feather profile, inversion, aspect, the black-level zones, matrix wiring for four layouts, a 16×16 matrix over two universes, and the file round trip.
  - Rendered screens, measured from the output: a mask with feather 0.05 on an 800×400 screen ramps 0→255 over 20 px, the same horizontally and vertically. A black layer with black level 0.1 reads 25/255 outside the blend zone and 0 inside it.
- Not verified: a matrix on real LED hardware (packets are covered by the unit tests), and black-level matching by eye on real overlapping projectors.

### M14 — Art-Net discovery — ✅ done 2026-12-01
- ✅ ArtPoll / ArtPollReply (Art-Net 4 layout): encode and parse, including Net/Sub-Net/port universes, input and output ports, names, node report, MAC and bind index. Older, shorter replies are accepted.
- ✅ `control::ArtNetDiscovery` listens on UDP 6454 (shared with other Art-Net programs), polls every 3 s, and forgets nodes after 10 s. Nodes are keyed by IP, bind index and MAC, so several programs on one IP stay separate. It also answers polls as a controller with no ports, as the spec requires.
- ✅ Replies are broadcast, not unicast: every Art-Net program shares port 6454, and Windows hands a unicast datagram to only one socket per machine, so a unicast reply can miss a poller on the same PC.
- ✅ Off until asked: output editor → *Art-Net nodes* → *Find nodes* (or `--artnet-discover`, or REST `PUT /output/artnet {"discover":true}`). Each node lists its output universes with *Use N* buttons, which point the selected fixture at that node and universe. `GET /output/artnet` lists the nodes.
- ✅ `localIPv4()` asks for the default route (via a documentation-only address; nothing is sent), so the right adapter is chosen on machines with several.
- ✅ Verified:
  - 107 unit tests: packet layout, round trip with a Net 1 / Sub-Net 2 node, truncated and foreign packets, loopback discovery between two discoverers (0.02 s), timeout, and REST.
  - Live: two Palantir instances on this PC (five IPv4 adapters) listed each other, with the right IP (192.168.40.201) and distinct MACs. The output editor shows the node.
- Not verified: real Art-Net hardware (no LED controller here); ArtPoll targeted mode and ArtAddress (remote configuration of nodes) are not implemented.
- ✅ Follow-up: the main toolbar had grown wide enough to clip the *ndi.video* link at 1500 px. It is now laid out as eight groups (file, edit, grid, crossfader, output setup, display, sharing and record, status) that move to a new row when they no longer fit, using widths measured the frame before. Checked at 1920, 1500 and 1100 px wide; `--control-size WxH` sets the control window size.

### M15 — Relink missing media — ✅ done 2026-12-01
- ✅ `core::findMissingMedia`: every clip (generator, movie) and effect (ISF, FFGL, graph) file that is not on disk, across all decks, held clips and effect chains, with usage counts. Live sources (Spout, NDI, cameras) never count as missing.
- ✅ `core::searchFolder`: finds missing files by name under a folder (recursive, case-insensitive). With duplicates, the candidate sharing the most parent-folder names with the old path wins. Once one file is found, files from the same old folder are tried next to its new location first.
- ✅ `cmd::RelinkMedia` (undoable) rewrites the paths. The compositor now notices a clip or effect whose path changed and reloads it, and when missing files reappear (a drive plugged back in), failed clips and effects are retried.
- ✅ UI: a red *Missing media (N)* toolbar button, and a *Missing media* window that opens by itself when a composition with missing files is opened. It has *Locate…* per file (which also searches the chosen file's folder for the rest) and *Search folder*. REST: `GET /media/missing`, `POST /media/relink {"folder": …, "map": [{"from","to"}]}`.
- ✅ Verified:
  - 108 unit tests: a moved show with a same-named decoy, case differences, an inactive deck and an effect; undo; and REST.
  - Live: a saved show whose media folder was renamed opened with the window showing the file. Relinking over REST made the clip play in the running app (output went from black to 149/255 average) with nothing left missing.
- Not done: relinking files used inside graphs (image and sub-graph nodes) and FFGL plugin folders; a folder picker (paths are typed, or found through *Locate…*).

### M16 — Performance: 4 × 1080p60 Hap — ✅ done 2026-12-01
- ✅ `render::FrameTimer`: per-stage CPU time (steady clock) and GPU time (GL timestamp queries, read four frames later so measuring never stalls), for clips, layer effects, blend, composition effects, outputs, UI and present. Output windows are other GL contexts, so present is CPU-only.
- ✅ Movie health: frames decoded per second, read and decode time per frame (from the decode pool), and the share of movie frames drawn late (an older frame than the playhead asked for).
- ✅ In the app: hover the fps readout for the per-stage table. Headless runs (`--frames`) print a `[perf]` line every second.
- ✅ **Fix: read-ahead decoding.** Measured first: 40% of movie frames were drawn late, because a frame was only decoded once the renderer asked for it. Each player now decodes the wanted frame, then the next 4 in the direction of play (wrapping at loop ends, and backwards in reverse), into a small cache. Delivering a frame swaps buffers instead of copying (the renderer's buffer holds the previous frame, which the cache takes back), and the frame on screen counts as cached, so nothing is decoded twice. Thumbnails don't read ahead, and a movie not drawn for about 2 s releases its cache (about 12 MB at 1080p).
- ✅ Results, Release build, 4 layers of 1080p60 (Hap, Hap Q, Hap Alpha, Hap Q Alpha; normal/add/screen blends) on this PC (165 Hz display):

  | | Before | After |
  |---|---|---|
  | Movie frames drawn late | ~40% | **0%** (6+ s windows) |
  | Frames decoded / s | 240 | 240 (one decode per frame) |
  | Frame time | 6.2 ms | 6.4 ms (vsync-bound) |
  | GPU work per frame | ~1.3 ms | ~1.4 ms |

  Switching columns every 0.5 s: 1–2% late (the first frame of each newly started clip). The very first switch to never-opened files showed 41% late for one second (cold disk reads).
- ✅ Also fixed: the NDI loopback test used a fixed sender name and could find a dead sender from the previous run. It now uses a unique name.
- Verified: 110 unit tests, including read-ahead forward, across the loop wrap and in reverse, no read-ahead for thumbnails (exactly 1 decode), and trim.
- ✅ Follow-up: **preloading.** Every idle movie clip in the current deck keeps its start frame decoded and pinned (`HapPlayer::prime`; frame 0, or the last frame in reverse; skipped for random-beat and timecode-chasing clips). The read-ahead cache never evicts it and idle trimming keeps it, so firing a column shows the right frame at once. Memory: one frame per idle movie clip (about 2 MB at 1080p).
  - Measured: switching 4 × 1080p columns every 0.5 s, 24 switches. Late frames went from 1–2% to **0 of 12,524**, including the first switch, 0.5 s after the clips were loaded.
  - Tried and dropped: warming files (reading each newly opened movie once in the background). At background priority it was still running mid-show and made things worse (21% late on cold copies versus 3.8% without it). At normal priority it showed no gain, and it risks starving playback reads on a hard drive. A first pass over a never-read file can still be slow while Windows (and Defender) first reads it; a genuinely cold run could not be reproduced reliably for a better measurement.
- Not done: the perf tooltip was not checked by hovering (the same numbers are printed in `[perf]`); cue-point starts are not preloaded (only the clip's start frame; done in M21).

### M17 — FFGL source plugins — ✅ done 2026-12-01
- ✅ FFGL 2 *source* (generator) plugins play as clips: the host instantiates them with no input textures, passes clip time (like ISF and graph generators), and maps their parameters by name, so they work with modulation, MIDI, OSC and the API. Mixers are refused with a clear error.
- ✅ The library tags them **[FFGL GEN]** (effects stay [FFGL]). A source can't be added as an effect, and an effect can't be played as a clip; both say why.
- ✅ A second test plugin, `palantir_test_gradient.dll` (built into `plugins/` with the app), with predictable output: red = its *Red* param, green = horizontal position, blue = fract(time / 10).
- ✅ Verified:
  - 112 unit tests: metadata, assigning as a clip with params, refusal as an effect, and the composition round trip.
  - Live, measured from the output: with *Red* set to 0.5 over REST, red = 127, green ramps 0 / 64 / 127 / 191 / 255 across the frame, and blue follows clip time. With the *Test Invert* FFGL effect on the same clip, red = 128 and green ramps 255 → 0, exactly inverted.
- Not verified: third-party FFGL sources (none installed here); FFGL mixers.

### M18 — Recording with sound — ✅ done 2026-12-01
- ✅ Recordings get a PCM sound track (16-bit, 48 kHz, mono: the audio input's channel mix; the synthetic kick under `--fake-audio`) whenever an audio input is running. `MovWriter` writes a QuickTime `soun` track (`sowt`) in chunks alongside the video, and `MovReader` reads it back.
- ✅ The picture keeps time: frames sit on the 30 fps time grid, and a slot that was skipped or dropped repeats the previous frame (a sample-table entry pointing at the same data: no extra bytes). Before, missing frames shortened the video, which would push the sound out of sync.
- ✅ One time zero for picture and sound: the frame time when recording starts. The microphone's read position is rewound by the time elapsed since then. The recorder has its own read position on the input (LTC decoding keeps its own), and if it ever falls behind the input ring, the lost span is filled with silence so time stays continuous.
- ✅ Fixed while here: `MovWriter::open` never cleared the previous file's sample tables, so a second recording in one session carried the first one's frame index.
- ✅ New tool `recinfo FILE.mov [--beats]`: tracks and durations; with `--beats` it measures A/V sync by pairing brightness jumps in the picture with sound onsets.
- ✅ Verified:
  - 114 unit tests: sound track round trip (exact samples), repeated frames, the recorder's gap filling, and writer reuse.
  - Live A/V sync, 1080p, 120 BPM, a white flash and a kick on every beat: picture − sound = **+5 ms on every beat** (one frame = 33 ms), with lengths within 25 ms. The first run showed a constant +70 ms: the sound's start had been taken later in the start frame than the picture's (fixed by sharing the frame's time).
  - Real input path: a 5.9 s recording with sound and video lengths within 15 ms (the file was deleted without listening).
- Not done: stereo / multichannel (the mix is recorded as mono); correcting long-term drift between the audio device's clock and the system clock (typically well under 0.1%); recording a chosen device separately from the analysis input.
- Noticed: this PC's default audio input is now "NDI Webcam Audio" (probably set by the NDI Tools install), so audio analysis uses it unless another input is picked.

### M19 — Parameter modifiers — ✅ done 2026-12-01
- ✅ Every float, int and bool parameter has an ordered modifier stack, applied after its source (and also under manual control, e.g. to smooth a MIDI fader). The kinds:
  - **Smooth** (time constant).
  - **Envelope** (attack and release).
  - **LFO** (shape, depth, period in beats, added around the value).
  - **Curve** (gamma).
  - **Steps** (N levels).
  - **Invert**.
  - **Jitter** (random sample-and-hold: amount, rate).

  They work in the parameter's normalised range, so the same settings fit any parameter. Up to 8 per parameter.
- ✅ Smooth and Envelope keep state in a `ModState` keyed by parameter. A parameter evaluated several times in a frame (UI, renderer, LED, API) advances once: an entry moves only when the clock does. They run on `ModContext::clock` (engine time), which the clip-time override of generators doesn't touch. Jitter is deterministic per step.
- ✅ UI: the source dropdown has an *Add modifier* submenu and shows the count ("Audio +3"). Each modifier gets a line with on/off, its settings, move up and remove; manual parameters with modifiers also show the live value.
- ✅ Undoable (`cmd::SetModifiers`, slider drags merge), saved in compositions (kinds by name), and REST `GET/PUT /params/{path}/modifiers`. Single-parameter reads now include `live` (the value after source and modifiers).
- ✅ Verified:
  - 118 unit tests: smoothing reaches 1 − 1/e after one time constant, re-evaluation within a frame changes nothing, the envelope's attack and release are exact, LFO swing, curve, steps, invert, order dependence, disabled modifiers, non-0..1 ranges, int rounding, jitter, the engine command with undo, the file round trip and REST.
  - Live: a 60 BPM square wave on layer opacity, sampled every 40 ms over REST. Raw: 0 of 50 samples between 0.05 and 0.95. With Smooth 0.3 s: 45 of 50, gliding 1.00 → 0.83 → 0.72 → 0.63 → 0.52…
  - A UI capture shows the modifier lines on the master (Audio + Envelope, Curve, LFO) and crossfader (Manual + Smooth, Steps; live 0.667).
- Not done: expression modifiers; drag-to-reorder (move-up buttons instead). (Colour / 2D: M20.)

### M20 — Colour and 2D-point modulation — ✅ done 2026-12-01
- ✅ Colour and 2D parameters (ISF `color` / `point2D` inputs) can be driven by Timeline, BPM or Audio like numbers. The source's 0..1 position blends component-wise from `fromV` to `toV` (colours clamped to 0..1). Modifiers apply to the blend amount, so Smooth glides between the colours and Steps snaps between them. Under manual control the value is used as is.
- ✅ `Param::animatable()` (numbers, colours, points) is used where colours and points are now allowed; `modulatable()` still means "number".
- ✅ UI: colour parameters get the source dropdown. While driven, they show a live swatch and numbers, with *from* and *to* colour pickers (points get from/to sliders). Switching from Manual starts at the current value towards a clearly different one (inverted colour, mirrored point).
- ✅ Saved in compositions; REST phase takes `fromValue` / `toValue` (`[r,g,b,a]` or `[x,y]`), and single-parameter reads return a vector `live`.
- ✅ Verified:
  - 120 unit tests: exact blends (a quarter of a red→blue ramp = 0.75 / 0 / 0.25), Steps snapping, Smooth on the blend, manual ignoring modifiers, clamping, 2D blends, REST with a real ISF colour input, and the composition round trip.
  - Live render: an ISF generator's `color` driven to (0.1, 0.3, 0.9) rendered as (25, 76, 229), i.e. 0.1 / 0.3 / 0.9 × 255 within rounding.
  - A UI capture shows the colour row (live swatch, from/to, modifier) and a driven point.
- Not done: blending in HSV (hue rotation) rather than RGB; colours from graph Param nodes (graph params are numbers only).

### M21 — Live transport — ✅ done 2026-12-01
- ✅ **Transition styles** per layer: crossfade, additive (both at full strength mid-way, then the old one fades), dip to black, and a left-to-right wipe with a soft edge.
- ✅ **Per-clip transition:** a clip can have its own time and style (*Own transition*), used when it is fired instead of its layer's; a time of 0 makes it a cut. The running transition's time and style are kept with the play state, so undo doesn't change a fade in progress.
- ✅ **Play once & clear:** a movie plays once, then its layer is cleared (also in reverse, from its end to the start).
- ✅ **Restart with clip:** a Timeline or BPM source on a clip's parameter or effect can count from when the clip was fired (seconds or beats) instead of the global clock. Layer and composition parameters keep the global clock.
- ✅ **Cue preloading:** idle movie clips keep their cue-point frames decoded as well as the start frame (up to 5 pinned frames per clip). A pinned frame far from the playhead (more than 8 frames behind) is never shown as a stand-in for a frame still decoding.
- ✅ Saved in compositions. REST: layer `transitionStyle`, clip transport `transition` (`null` or `{"seconds","style"}`), play mode `once-clear`, phase `restartWithClip`.
- ✅ Verified:
  - 125 unit tests: which transition a trigger uses (clip's own, layer's, a cut), undo during a fade, once & clear frame mapping, clip-relative time and beats, cue frames answered at once after trim, file and REST round trips.
  - Live renders, red clip into blue over 30 s, captured about a quarter of the way in: crossfade (193, 0, 62); additive (255, 0, 126), the old clip still at full strength; dip (66, 0, 0), fading to black with no blue yet; wipe blue at the left edge, red in the centre and right.
  - Once & clear on a 3.0 s Hap movie: the layer cleared 3.08 s after the trigger.
  - Restart with clip, a 60 s colour ramp: 6.1 s along on the global clock, 1.4 s along on the clip's clock (fired about 1.5 s before the capture).
- Not done: the UI controls were not checked in a capture; the dip and wipe captures checked one point of the transition, not the whole curve.

### M22 — Control and API extras — ✅ done 2026-12-01
- ✅ **Endless encoders:** a MIDI CC mapping can be read as absolute (knobs, faders) or as one of the three relative encodings (2's complement, 64 = centre, sign bit), chosen per mapping in the Control tab, with the number of ticks for the full range. Several ticks arriving in one frame all count; if the value is changed elsewhere, the encoder continues from there. On *next / previous column*, turning right goes forward. Relearning a control keeps its encoding.
- ✅ **API access token:** `--api-token TOKEN` (or `PALANTIR_API_TOKEN`). Everything under `/api/` (including the WebSocket) then needs `Authorization: Bearer TOKEN` or `?token=TOKEN`; the token is compared in constant time. The web remote page loads without it and takes it from its own address (`/?token=…`). `palantir_mcp` takes `--token` or the same variable. A warning is printed when the API is open to the network without a token.
- ✅ **Two-way WebSocket:** a client can send `{"id":1,"method":"PUT","path":"layers/1/…","body":{…}}` and gets `{"type":"response","id":1,"status":200,"body":…}` back, on the same socket that pushes state and beats.
- ✅ **OSCQuery:** the `/palantir/...` OSC address space is served as an OSCQuery tree on TCP (same port number as OSC in, 7000 by default), with type, access, value, range and description per address, single attributes (`?VALUE`) and `?HOST_INFO`. It is advertised over DNS-SD as `Palantir._oscjson._tcp` and `Palantir._osc._udp` (Windows' own DnsServiceRegister, Windows 10 1809+).
- ✅ Verified:
  - 130 unit tests: the three relative encodings, several ticks in one frame, continuing after an outside change, clamping, encoder next/previous, relearn keeping the mode, saving; the token check (header, query, wrong, prefix of the token, static pages); WebSocket requests (PUT, GET, trigger, 404, bad JSON); the OSCQuery tree, attributes, HOST_INFO and errors.
  - Against the running app with a token: 401 without it or with a wrong one, 200 with the header or `?token=`, the web remote page 200; the WebSocket refused without the token and answering requests with it (a master change read back as 0.4); `palantir_mcp --token` reading the state, and a clear message without it; OSCQuery HOST_INFO, a single VALUE and the tree over HTTP; both DNS-SD names answered a multicast mDNS query.
- Not done: no hardware encoder to try (the encodings follow the common controller conventions); the web remote with a token and the encoder controls in the Control tab were not checked in a browser or capture; OSCQuery LISTEN (pushing value changes over its WebSocket) is not offered, as OSC feedback already sends them.

### M23 — Audio — ✅ done 2026-12-02
- ✅ **Stereo:** the audio input keeps channels 1 and 2 as well as the mix (a mono input gives the same signal on both). Recordings are stereo when the input is; the channel count is fixed when a recording starts.
- ✅ **ISF audio inputs:** `"TYPE": "audio"` gets the waveform as a texture (512 samples, row 0 = left, row 1 = right, 0.5 = silence) and `"TYPE": "audioFFT"` the spectrum (1024 linear bins from 0 Hz to Nyquist, 0..1 on the bands' dB scale). They are wired by the renderer, not shown as parameters. The analyzer now keeps the full spectrum (`BandAnalyzer::bins()`), cleared to silence when there is no input. New generator `shaders/audio_scope.fs`.
- ✅ **NDI® with sound:** the NDI output sends the audio input as interleaved 32-bit float stereo (or the synthetic kick with `--fake-audio`) with each frame, starting from the moment it is switched on. A *sound* checkbox next to NDI® turns it off. The NDI receiver now counts incoming sound (channels, rate, frames, peaks) for tests; it is not played or used yet.
- ✅ Verified:
  - 137 unit tests: the audio input types parse and are not user parameters; the full spectrum puts a 3 kHz tone at bin 128 at about −6 dB and falls to silence without input; a stereo recording reads back left 0.5 / right −0.25 exactly. The NDI loopback test now also sends a stereo tone and receives 2 channels at 48 kHz with peaks 0.500 / 0.250, as sent.
  - Live, Release: `audio_scope` with the synthetic kick drew both waveforms moving (8 px spread) and a peak at the low end of the spectrum; with `--no-audio`, two flat lines at exactly a quarter and three quarters of the height and no spectrum. A recording from this machine's real 2-channel input was stereo, 48 kHz, with sound and picture 3.7 ms apart.
- Not done: sound from NDI sources and from capture devices (cameras, capture cards) is not used yet; NDI sound was checked with Palantir's own receiver, not with NDI Studio Monitor.

### M24 — Robustness — ✅ done 2026-12-02
- ✅ **Log files:** everything written to stdout and stderr (Palantir's own messages and the libraries') still reaches the console and is copied, with a timestamp per line, to `<config>/logs/palantir-<time>.log`. Each stream is collected into whole lines, so stdout and stderr never mix mid-line. The newest 10 logs are kept. `--no-log` turns it off.
- ✅ **Crash handler:** access violations, stack overflows, uncaught C++ exceptions (with their `what()` message), `abort`, pure virtual calls and bad CRT arguments all go through one handler. It runs on its own thread (so a stack overflow is handled too). It writes `[crash] …` to the log and a minidump to `<config>/crashes/` (newest 5 kept), saves the composition to `<config>/recovery/crash-<pid>-<time>.palantir`, flushes the log and exits. `--crash-test access|abort|throw|stack` (with `--crash-at-frame N`) exists to test it.
- ✅ **Recovery:** each run keeps a session file, and the composition is autosaved every 60 s while there are unsaved edits. A clean exit removes both. At the next start, a session whose process is gone (checked by process id and start time, so a reused id doesn't count) has its newest save offered in a *Recover composition* window. Opening it makes an unsaved composition and never overwrites the original. Settling one recovery closes any older ended sessions too. `--recover` opens it without asking.
- ✅ **CI:** `.github/workflows/ci.yml` builds Release on `windows-latest` and runs the unit tests, with NDI and ONNX Runtime switched off (new CMake options `PALANTIR_WITH_NDI` and `PALANTIR_WITH_ML`). `PALANTIR_CONFIG_DIR` points the app and the tests at another settings folder.
- ✅ Verified:
  - 134 unit tests: log names and pruning; stdout and stderr copied with a timestamp per line (including a line printed in pieces); process liveness (including a reused id); which save is offered (crash save over autosave, the newest of several sessions, never our own or a live session); clean-up of empty and older sessions; crash-save pruning; a clean exit.
  - Live, Release: each crash kind (access violation, abort, uncaught exception with its message, stack overflow) produced the log line, a 1–2 MB minidump and a crash save. The next start offered the newest save, and `--recover` opened it with the clip that had been loaded before the crash. A process killed after an edit had its autosave offered. Dumps and crash saves were pruned to 5. A capture shows the *Recover composition* window.
  - The CI build, reproduced locally: a fresh configure of exactly the files git tracks, with NDI and ONNX Runtime off, fetched every dependency, built Release with no errors, and passed all 134 tests (the ML and NDI tests skipped themselves).
- Not done: the workflow has not run on GitHub (this repository has no remote yet); the dumps were not opened in a debugger; a hang (as opposed to a crash) is not detected.

### M25 — Polish — ✅ done 2026-12-02
- ✅ **Expression modifier:** a formula as a modifier (`core/expr`): numbers, `+ - * / % ^`, comparisons, `&& || !`, `a ? b : c`, 24 functions (`sin`, `clamp`, `mix`, `smoothstep`, …), and the names `x` (the value so far, 0..1), `t`, `beat`, `bpm`, the five audio bands and `pi`. Compiled once to a small stack program (cached by text) and never giving NaN or infinity; a mistake is reported with its position, shown in red under the field, and the value passes through. Saved in compositions; the REST API refuses a broken formula with the reason.
- ✅ **Hue blending:** a colour driven by a source can blend round the colour wheel (*via hue*, REST `"blend":"hue"`), the shorter way; a grey end takes the other end's hue so only saturation and brightness change.
- ✅ **NDI® frame rate:** 24, 25, 30, 50 or 60 frames a second next to the NDI® toggle, or `--ndi-fps N`.
- ✅ **Relinking:** a *Browse…* folder picker in the *Missing media* window. Pictures and sub-graphs used inside node graphs (recursively) are listed with the graphs that use them, and relinking rewrites those `.pgraph` files with paths relative to each graph (not undoable: they are files on disk). REST `/media/missing` lists the graphs and `/media/relink` reports `graphReferences`.
- ✅ **Camera modes:** a capture device's native modes are listed once it is open; choosing one (per device, shared by its clips, saved in `cameras.json`) restarts the capture in it, waiting for the old capture to release the device.
- ✅ Verified:
  - 142 unit tests: the expression language (precedence, right-associative `^`, the ternary, functions, errors with their messages, no NaN), the modifier on a param (clamping, a broken formula passing the value through, saving, REST refusing a broken one); RGB↔HSV and hue blends (red→blue through magenta, red→green through yellow, grey ends); missing pictures and sub-graphs inside a graph found, searched for and relinked in the file; camera mode bookkeeping.
  - Opt-in camera test on the USB webcam (frame sizes only): 48 modes listed, and choosing 1184×656 reopened it at 1184×656.
  - Live, Release: a layer opacity driven by the expression `0.25` read back as 0.25 and drew a quarter-strength picture; a red→blue colour ramp 40% of the way along rendered (37, 0, 27) blended in RGB and (64, 0, 54) via hue, i.e. full strength on the magenta side.
- Not done: the NDI frame rate was not measured at a receiver; the folder picker and camera mode list were not checked in a capture.
- ✅ Follow-up, **FFGL mixers:** an FFGL 2 mixer plugin (two inputs) can be a layer's blend mode (`Layer::blendPlugin`, `SetLayerBlendPlugin`). It is given the layers below and the layer; the layer's opacity then fades its result in over the layers below. Its parameters are layer parameters (`layers/N/blend/<name>`: modulation, OSC, MIDI learn, REST), kept by name when the plugin is swapped, and saved with the composition. The library lists mixers as **[FFGL MIX]** and the layer blend list offers them; a plugin that is not a mixer is refused (REST 400). A test mixer plugin (`palantir_test_mixer`, a crossfade by *Balance*) is built for the tests.
- ✅ Follow-up, **group routing:** an output slice can show one layer group (`Slice::sourceGroup`): the group's layers are blended into their own composite, with the same blend modes and opacities as in the full mix. Saved by group (group ids are remapped on load).
  - Verified: 144 unit tests (the mixer's metadata, the command, its parameter by path and id, refusing an effect or a missing file, undo, saving, REST; a slice's group surviving save and load). Live, Release: blue over red rendered (0, 0, 255) in Normal, (127, 0, 127) through the test mixer at Balance 0.5 and (191, 0, 64) at 0.25; a screen routed to a group holding a half-transparent green layer showed (0, 127, 0) while the composition showed all three layers (0, 127, 128).
  - Not done: tested only with the test mixer, not third-party FFGL mixers; a mixer's own alpha replaces the layer's (transparent parts of the layer don't show the layers below unless the mixer keeps them).

### M26 — Window, library and ordinary video — ✅ done 2026-12-02
- ✅ **Ordinary video files:** `.mp4`, `.m4v`, `.mkv`, `.avi`, `.wmv`, `.webm`, `.mpg`, `.ts` and non-Hap `.mov` play as movie clips through Windows Media Foundation (part of Windows, no extra licence; not FFmpeg). `media::VideoFilePlayer` decodes on its own thread to BGRA, keeps 3 frames ahead and seeks only on jumps (loops, cues, reverse); the frame is uploaded with `glTexSubImage2D`. A `.mov` is tried as Hap first.
- ✅ **One window:** the output is shown in the Palantir window. The output window is hidden until *Fullscreen output* sends it to a monitor (and hidden again on *Exit fullscreen*); extra screens open only when given a monitor (*Palantir window only* otherwise). Vsync paces the app on the Palantir window while no output window is open.
- ✅ **Preview vs output:** *Preview* plays the clicked library file or the selected grid clip (with its clip effects) on its own decoder (`Compositor::renderPreview`, half size), restarting when the choice changes; *Output* shows the live composition or a chosen screen. `--preview FILE` for tests.
- ✅ **Library:** sections Media / Generators / Effects / Mixers / Live inputs with counts, a type tag per row, search, subfolder names in labels. Files dropped on the library are copied into the folder for their kind (`core::importIntoFolder`: a `.part` copy renamed when complete, same file not copied twice, a clash gets " (2)") in the background; the folders are checked every 2 s, so files added in Explorer appear by themselves.
- ✅ **FFGL mixers as transitions:** `Layer::transitionPlugin` and `Clip::transitionPlugin` (with *Own transition*) choose a mixer instead of a built-in style; the running one is `Layer::fadePlugin`. The mixer gets the outgoing and incoming clips; the parameter named like progress/transition/mix/fade/balance/amount (else the first) runs 0→1. Only mixers are accepted (REST 400 otherwise); saved; undoable.
- ✅ Verified:
  - 147 unit tests: an H.264 `.mp4` written with Windows' own encoder (red second, blue second) read back at 320×240, 30 fps, 60 frames, with frames in order, a jump forward and seeks back showing the right colour; a non-video `.mp4` refused with a message; importing (copy, same file again, a name clash, a missing file, no `.part` left); mixer transitions (layer and clip, refusing non-mixers, which one runs, save/load, REST, undo).
  - Live, Release: the user's `.mp4` (`media/test`) listed under Media as MP4, assigned over REST as a movie clip and played (playhead 1.25 s after 240 frames; the captured frame is the video, upright and in colour). Red→blue over 8 s through the test mixer read (196, 0, 59) about 2 s in (a quarter would be 191, 0, 64). UI captures: the preview playing the `.mp4` from `--preview` next to the live output; a copy of the `.mp4` put in `media/test` while running appeared under Media within the 10 s wait.
- Not done: dropping files on the library from Explorer was not tried by hand (the copy itself is tested); fullscreen output on a real second monitor was not tried; sound from ordinary video files is not played; decoding is on the CPU (no hardware decode), so many 4K H.264 clips at once will not keep up: Hap is still the codec for heavy shows.

### M27 — Sound, layout, folders, look and icon — ✅ done 2026-12-02
- ✅ **Movie sound:** `media::loadAudioTrack` decodes a file's sound track to 16-bit PCM in memory (Media Foundation; Hap `.mov` PCM through the in-repo reader), in the background and shared by clips of the same file. `audio::AudioOutput` (miniaudio playback, 48 kHz stereo) mixes voices that the compositor lists each frame: one per playing movie clip with its position (following loop, bounce, once and cue jumps), speed and gain (layer opacity × clip *Volume*, crossfaded across transitions), with the master × the sound volume on top. Small drift is pulled in by changing the rate by up to 2 %; jumps over 0.15 s restart from the new place, with 10 ms fades so nothing clicks. New clip parameter *Volume*.
- ✅ **Audio devices:** every output is offered as an input too (*"<output> - what's playing"*, WASAPI loopback), which is how the Realtek speakers now appear; the lists are read again when opened; the input, output and volume are remembered in `audio.json`.
- ✅ **Layout:** three resizable columns: library | grid and properties | preview over output (each as wide as the column), tempo and audio.
- ✅ **Library folders:** a folder tree per section, *+ New → Folder*, right-click *New folder / Show in Explorer / Remove (if empty)*, drag files onto folders to move them (`core::createLibraryFolder`, `moveIntoFolder`, `removeEmptyFolder`). A file that is open (in the grid or preview) is copied, clips are relinked to the copy, and the original is removed once let go.
- ✅ **Look:** `ui/theme`: Segoe UI 16 px (Segoe UI Symbol for arrows and shapes), blue-grey panels with the grid's blue as the accent, rounded frames, more spacing, Windows display scaling followed; compact layer panels; 16:9 clip cells; framed preview and output (the output's frame is warm: it is live).
- ✅ **Icon:** `resources/palantir.ico` (a glowing seeing-stone orb, 16-256 px, drawn by `tools/make_icon.ps1`) and version info embedded through `resources/palantir.rc`; GLFW uses the same icon for its windows.
- ✅ Verified:
  - 149 unit tests: an `.mp4` with an AAC track written with Windows' encoders (a 440 Hz tone, then silence) decodes at 48 kHz stereo for 2 s with the tone and silence where they belong; a video without sound says so; the mixer's level, gain ramp, drift handling, a jump into the silent part, mute with the meter still reading, fading out when a clip stops, silence in reverse; folders (names checked, nested, moving in, refusing to overwrite, removing only when empty).
  - Live, Release: the user's `.mp4` fired over REST played one voice at level 0.25 on "Speakers (Realtek High Definition Audio)" (sound volume 0 for the test, so nothing was heard). `--audio-device "...Realtek High Definition Audio) - what"` opened the speakers' loopback at 48 kHz stereo. UI captures of the new layout, theme and grid. The exe's icon read back from the file by Windows.
- Not done: the sound was not listened to by ear here; preview sound (a separate cue output) is not offered; the recorder and NDI® still carry the audio input, not the clips' sound; moving folders themselves is not offered (only files); a taskbar shortcut pinned before may need unpinning and pinning again to pick up the icon.

- ✅ Follow-up: **layer volume** (`Layer::volume`, `layers/N/volume`, a *Vol* slider beside *Opacity* in each layer panel). Sound no longer follows opacity or the master: gain = layer volume × clip volume × sound volume; bypassed layers and non-solo layers (while any is solo) are silent. The clip grid's image buttons now pin their padding, so cells are exactly as wide as the column buttons whatever the theme's spacing.
  - Verified: 150 unit tests (the volume is its own parameter by path and id, untouched by opacity, saved and loaded). Live, Release: the `.mp4` with layer opacity 0 still played (1 voice, level 0.46); with layer volume 0 it was silent (0 voices). A capture shows the columns lined up with the cells.

### M28 — Preview sound and smooth playback — ✅ done 2026-12-02
- ✅ **Preview sound:** the previewed clip's sound plays through *Sound out* with its own volume (under the preview). *Mute while output plays* (on by default) keeps it silent while any output clip is playing sound, so the two never mix. Saved in `audio.json`.
- ✅ **Performance review** (measured with `--frames`, REST and the per-second `[perf]` line, which now has the worst frame and video decoding):
  - **Movie frames shown a frame late (15 % of them):** a frame decoded ahead waited for the decoder thread to hand it over. `request()` now hands it over itself: 0 % late in steady playback.
  - **An 18 ms stall every 2 s:** listing Spout senders built a whole Spout object (DirectX/OpenGL set-up) on the render thread. It now reads only the shared name list (0.1 ms).
  - **Hitches of 20-70 ms when clips started:** software decoders each started a thread per core and crowded out the render thread. The render thread is now above normal priority, decoders and the Hap pool below normal, and each software decoder gets cores/4 threads (1-4). Worst frame after start-up: 6-7 ms (one refresh at 165 Hz).
  - **A decode loop for files whose first frame isn't at time 0** (the user's `.mp4` starts at 0.17 s): frame numbers counted from time 0, so frame 0 never matched and the decoder kept seeking. Frames now count from the first frame's time stamp, and the sound is placed by the same offset (lip sync).
  - **Opening a video file on the render thread** (tens of ms, more with a GPU decoder): files now open on their decoder thread; textures are made once the size is known.
  - **Colour conversion on the CPU and 4 bytes a pixel to upload:** decoders now give NV12 (1.5 bytes a pixel), converted on the GPU (BT.709 / BT.601, limited / full range); Full HD and larger use the GPU decoder (Direct3D 11 device manager), smaller files software (0.8 ms a frame at 720p vs 8 ms through the GPU round trip).
  - **Memory of idle clips** (about 50 MB each at 4K): a clip not drawn for ~2 s keeps only the frame it starts on; **loops:** at the end the first frames are decoded in advance and handed over at once.
  - **Disk work on the render thread every 2-3 s:** the library folder check and the missing-media check (which also reads node-graph files) now run on background threads.
  - The *ui* timing no longer includes waiting for vsync; a `[hitch]` log line names where a frame over 25 ms spent its time.
  - Verified: 152 unit tests (NV12 → RGB maths; hardware and software decoding; instant hand-over of a loop's first frame; trimming and priming the start frame; a file whose first frame is stamped 1/6 s in, with no decode loop). Live, Release, the demo composition with the user's 720p `.mp4` on 3 layers plus the preview, switching columns: worst frame 6.2-7.4 ms every second after start-up (was up to 70 ms), 0 % late frames in steady playback (was 15 %), no `[hitch]` lines; the preview muted itself while the output played the clip's sound and was audible while the output showed generators.
- Not done: the first second after start-up still has one long frame (loading); 4K uploads are still synchronous `glTexSubImage2D` calls on the render thread (PBOs would hide them); the GPU decoder hands frames back through system memory rather than sharing the texture with OpenGL.

### Still open
| Item | Status |
|---|---|
| **ML on the GPU** | DirectML needs the DirectML redistributable (Microsoft licence, 200 MB) on this machine. Needs your OK. A person-specific segmentation model (U²-Net human-seg, Apache 2.0, 176 MB) is another option. |
| **Pro capture cards** (DeckLink, AJA, Datapath SDKs) and **DJ-deck sync** (TCNet / StageLinQ) | Not started. Need vendor SDKs or protocol licences. USB and UVC capture devices work through M12. |

## Immediate next steps
1. Try NDI with NDI Studio Monitor and Test Patterns, and MIDI control, MIDI clock and LTC on real hardware.
2. Collect a test-media kit: Hap-encoded loops (encode your *own* footage; the Arena demo media is licensed to Resolume) and a set of public ISF shaders.
