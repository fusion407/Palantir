# Resolume Arena 7.29 — core feature map with evidence

Each feature lists **what it does**, **how Arena appears to implement it**, and **evidence** that points into `evidence/`.
Shorthand: `help#N` = row N in [help-topics.md](evidence/help-topics.md). `RTTI ns::Class` = [rtti-classes.md](evidence/rtti-classes.md). `REST /path` = [rest-api.md](evidence/rest-api.md). `str /x/` = [strings-highlights.md](evidence/strings-highlights.md).

---

## 0. Technology stack (the big picture)

| Concern | Arena uses | Evidence |
|---|---|---|
| Language/toolchain | C++ (MSVC, VC++ 2015-22 runtime) | `MSVCP140.dll`, `VCRUNTIME140*.dll` in [pe-imports](evidence/pe-imports.md) |
| UI framework | **JUCE** (246 juce classes), custom LookAndFeel | RTTI `juce::*`, `rj::ResolumeLookAndFeel`, `rj::FlatLookAndFeel` |
| GPU render API | **OpenGL** (GLSL `#version 410 core`) and **D3D11** (DXGI only, for texture-sharing interop) | `OPENGL32.dll`, `d3d11.dll!D3D11CreateDevice`, `str /#version/` → `#version 410 core`, `spoutGL::GLDXready … GL/DX interop` |
| Vulkan | Present only as a sub-system (`ravk::Shaper`, `ravk::RenderPass`) and GL→VK NV interop strings; MoltenVK/SPIRV-Cross licences point to **macOS Metal via Vulkan** | RTTI `ravk`, `licenses/moltenvk.md`, `spirv-cross.md`, `glslang.md` |
| Media decode/encode | **FFmpeg 7** (avcodec-61, avformat-61, avutil-59, swscale-8), Windows **Media Foundation**, DirectShow, plus native codecs **DXV3/DXV4, HAP, ProRes, TurboJPEG, GIF** | PE imports; RTTI `ra::DXV4Decompressor`, `ra::HAPDecompressor`, `ra::ProResCompressorFFmpeg`, `ra::VideoFormatReaderMF/DS/FFMPEG`, `ra::VideoCodecInfo*` |
| Texture compression | Snappy / LZ4 / LZF / Density / squish / YCoCg (DXT-style GPU codecs, as in Hap and DXV) | `licenses/` list in [install-inventory](evidence/install-inventory.md) |
| Audio | JUCE audio (ASIO, DirectSound), FFmpeg audio reader, VST plugins, zPlane onset/BPM tracking, parametric EQ | RTTI `juce::ASIOAudioIODevice`, `rj::AudioFFT`, `zplOnsetTracking::CFIRFilter`, `zParamEQ::CParametricEq`, `rj::PluginAudioEffect` |
| ML / AI | **ONNX Runtime + DirectML** running Depth-Anything v1/v2, MiDaS, PP-HumanSeg, MODNet, PP-Matting, YOLO-seg | `onnxruntime.dll`, `DirectML.dll`, `ai-models/**` (11 .onnx files); Wire node `Depth Estimation`, `Model Quality` |
| Node-graph engine | **Wire** (`WireLib.dll` 52 MB, `WireNodes.dll` 34 MB), embedded as effect/source/mixer plugins | RTTI `rj::WireEffect/WireGenerator/WireMixer`, [wire-patches](evidence/wire-patches.md) |
| Serialization | XML (rapidxml, tinyxml2) for compositions/presets/prefs; JSON for Wire | `licenses/rapidxml.md`, `tinyxml.md`; `Example.avc` = XML |
| Expression engine | **ExprTk** (math expressions on parameters) | `licenses/exprtk.md`; RTTI `ra::ModifierExpression`, `rj::ParamExpressionComponent` |
| Text rendering | FreeType + glyph atlas | `licenses/freetype.txt`; RTTI `ra::GlyphAtlas`, `ra::TextGenerator` |
| Crash/update | BugSplat crash reporting, WinSparkle auto-update | `BugSplat*.dll`, `WinSparkle.dll` imports `win_sparkle_set_appcast_url` |
| Polygon clipping | Clipper (ClipperLib) for masks and slices | RTTI `ClipperLib::*` |

---

## 1. Composition model (the core data structure)

**What:** A **Composition** is a grid. **Layers** are rows and stack bottom-to-top with blend modes. **Columns** are scenes you fire all at once. **Clips** sit at layer×column cells. **Layer Groups** nest layers. **Decks** are tabs that each hold a different clip grid. A **Crossfader** sets A/B layers against each other.

**Evidence:**
- REST schema `Composition → layers, columns, layergroups, decks, crossfader, tempocontroller, dashboard, audio, video` ([rest-api](evidence/rest-api.md)).
- `Layer → bypassed, solo, crossfadergroup, master, maskmode, transition, clips, active_clip, autopilot`.
- `Clip → triggerstyle, beatsnap, transporttype, transport, transition, faderstart, ignorecolumntrigger`.
- help#1–#16: *Clear All Layers*, *Master Bypass*, *Master Opacity*, *Master Speed*, *Column Trigger* ("Start all clips in this column at once"), *Layer Solo*, *Bypass Layer*.
- help#33–#47: Group Solo / Bypass / Speed / Group Column Trigger; *Decks*, *Select Next Deck*.
- XML: `<Composition> <Deck> <Layer> <Column> <Clip> <CrossFader> <TempoController>` ([preset-xml-vocabulary](evidence/preset-xml-vocabulary.md)).

**Key design insight:** Every object (composition, group, layer, clip) has the same three parameter blocks: **dashboard** (8 assignable dials), **audio** (volume, pan, audio effect chain), and **video** (opacity, blend, video effect chain). That uniform node model is what lets effects be dropped at *any* level.

---

## 2. Clip triggering and transport

**What:** Clips play video, audio, or generators. Transport modes are timeline, BPM-sync, SMPTE, and DJ-linked. Play directions are forward, backward, pause, and random. Loop modes are Loop, Bounce, Play Once, and Play Once and Hold. Trigger styles are normal, piano (play while held), and toggle. Clips support cue points, a beat looper, **beat snap** (quantized launch), fader-start, and per-clip transitions.

**Evidence:**
- help: *Transport Mode*, *Play Forwards/Backwards/Pause/Random*, *Loop*, *Bounce*, *Play Once*, *Play Once and Hold*, *Restart*, *Continue*, *Relative*, *Set Cue Point*, *Jump to Cue Point*, *Piano Mode*, *Trigger mode*, `beatLooperComponent`, `clipTransportSMPTEComponent`.
- REST `TransportTimeline`, `TransportBPMSync`; `Clip.transporttype`, `Clip.beatsnap`.
- RTTI `ra::Transport`, `ra::PhaseSourceTransportTimeline`, `rj::ParamCuePointsComponent`, `resolume::ClipTriggerComponent`.
- Strings `LayerTransportStageLinQComponent`, `clipTransportStageLinQComponent` (DJ-driven transport).

## 3. Layer mixing and blend modes

**What:** Layers composite with **Photoshop-style blend modes**, many of which come in "50%" variants, plus transition mixers. Layer and clip transitions have a duration and a blend mode. Blend modes are themselves pluggable (built-in, FFGL mixer, or Wire mixer: *Create/Edit/Fork Patch*).

**Evidence:**
- str `/blend ?mode/`: `* library of photoshop blend modes`, `* math taken from https://dunnbypaul.net/blends/ and http://www.pegtop.net/delphi/articles/blendmodes/`.
- RTTI `ra::` mixers: Add, Add50, Burn, Darken, Difference, Dodge, Exclusion, HardLight, Lighten, Multiply, Overlay, SoftLight, Screen, Subtract, Mask, LumaKey, Dissolve, CubeMixer, DisplaceMixer, PushLeft/Right/Up/Down, WipeEllipse, ZoomIn/Out, SideBySide, MixToBlack/White/Color, StaticMixer, TwitchMixer, ShiftRGBMixer, …
- REST `LayerTransition → duration, blend_mode`; help *Select Layer Blend Mode*, *Override Layer Blend Mode*, *Clip Blend Mode*, *Crossfader Blend Mode*, *Crossfader Curve*, *Crossfader Behaviour*.
- `resolume::BlendModeComboComponent::CreateMixerClicked / ForkClicked / EditClicked` show user-authored mixers.

## 4. Effects and sources (generators)

**What:** There are roughly 100 built-in GPU video effects and generators, VST audio effects, and **FFGL 2.0** plugins (effect, source, mixer), along with **Wire** patches. Each effect is a `RenderPass` wrapped in a `DryWetEffect` (bypass plus opacity/mix). Effects form **ordered chains** on composition, group, layer, and clip, and each can carry presets.

**Evidence:**
- XML preset: `<RenderPass type="DryWetEffect"> … <RenderPass type="AddSubtract" baseType="Effect">` ([preset-xml-vocabulary](evidence/preset-xml-vocabulary.md)).
- Bundled presets: 116 video-effect presets across 32 effects, and 70 source presets across 13 generators (`Sine Wave`, `Rings`, `Text Animator`, `Spiral`, `Line Scape`, `Gradient`, `Metaballs`, `Stroboscope`, `Checkered`, …).
- RTTI `ra::` effects: Bloom, Blur, ChromaKey, Colorize, EdgeDetect, FishEye, Kaleidoscope, PolarKaleido, Kuwahara, Levels, LinearCloner, RadialCloner, ParticleSystem, Ripples, ShiftGlitch, Strobe, Trails, Tunnel, VideoWall, WaveWarp, Vignette, LUT (`ParamLUT3DFile`), …
- FFGL: str `minimum supported ffgl version is 2.0`; RTTI `ra::FFGLEffect/FFGLGenerator/FFGLMixer/FFGLPluginInstance`; help *FreeFrame (FFGL) Plugin Directories*.
- Audio FX: `plugins/afx/{Bitcrusher,Distortion,EQ-3,Flanger,HighPass,LowPass}.dll`; help *VST*, *Add a VST Directory*.
- REST: `/effects`, `/effects/audio`, `/sources`, `…/effects/video/add|move|{offset}` on every level; `Effect → idstring, name, category, presets`.
- LUTs: `luts/*.cube` (10).

## 5. Parameter system and modulation ⭐ (the heart of the app)

**What:** Every control is a typed **Param** (Range, Choice, Boolean, Color, Text, Event, File, Points, Pixels, …). Each Param has a **Behaviour** and a pluggable **PhaseSource** that drives it over time:

| PhaseSource | Drives the value from |
|---|---|
| `PhaseSourceStatic` | Manual value |
| `PhaseSourceTimeline` | Free-running animation over N ms or N beats (`hardSynced`) |
| `PhaseSourceTransportTimeline` | The clip's own playhead |
| `PhaseSourceFFT` | Audio spectrum band plus threshold |
| `PhaseSourceDashboardLink` | One of 8 dashboard dials |
| `PhaseSourceLink` / `ParamParamLink` | Another parameter |
| `PhaseSourceSMPTE` | Timecode |
| `PhaseSourceTCNet(Bpm)` / `PhaseSourceStageLinQ(Bpm)` | Pioneer / Denon DJ decks |

Modifiers stack on top: **Envelope** (ADSR, LFO, Saw, Noise, …), **LFO**, **Expression** (ExprTk math), Jitter, Morph, ListAnimation, Countdown. Value ranges carry `defaultRange`, `minMax`, and `startStop`.

**Evidence:**
- XML: `<ParamRange> <BehaviourDouble> <PhaseSourceStatic/> <ValueRange name="defaultRange" min max/>`; `<PhaseSourceTimeline phase defaultMillisecondsDuration defaultBeatsDuration hardSynced>`; `<DurationSource defaultDuration="4b">`; `<ModifierEnvelope>`, `<PhaseSourceFFT>`, `<AdaptiveDuration>`.
- Bundled animation presets: `BPM - 4 to the Floor`, `BPM - Random`, `Ex FFT - Bass with Threshold`, `Glitchy`, `Jittery`, `Wavey`. Envelope presets: `ADSR`, `ASR`, `LFO`, `Noise`, `Saw`, `Up N Down`, `EasyEase`.
- RTTI `ra::PhaseSource*` (10 types), `ra::ModifierLFO`, `ra::ModifierExpression`, `ra::AnimationJitter`, `ra::MorphAnimation`, `ra::Envelope`, `ra::KeyFrame`, `rj::EnvelopeEditorComponent`, `rj::KeyFrameEditorComponent`.
- REST `/parameter/by-id/{id}/phase-source` ("Dashboard dial index (1-8)…").
- help: `ParamLinkBPMComponent`, `ParamLinkFFTBasicComponent`, `paramEnvelopeComponent`, *Loop Parameter Value*.

> **Takeaway:** Replicate this model early. A param that is *value + range + phase source + modifier stack* is what makes "everything is automatable / audio-reactive / BPM-synced" possible.

## 6. Tempo, BPM, and sync

**What:** There is a global BPM clock with tap, nudge (push/pull), resync, pause, metronome, and multiplier/divider. It syncs to **Ableton Link**, **MIDI clock**, **SMPTE/LTC** (audio input, OSC, AJA SDI timecode), **Pioneer TCNet**, and **Denon StageLinQ**. Audio onset detection supports auto-BPM.

**Evidence:**
- REST `TempoController → tempo, play_state, tempo_pull, tempo_push, tempo_tap, resync`.
- help: *BPM Clock*, *BPM Tapper*, *Re-Synchronize*, *Pause BPM clock*, *Metronome*, *SMPTE Input*, `smpteDelayCompensationSlider`.
- RTTI `ableton::BasicLink`, `link_asio_1_28_0`, `rj::LinkEngine`; str *Show Ableton Link*; `tcnet::*` (25 classes); str *Show Denon DJ StageLinQ*; `libltc.dll` (`ltc_decoder_*`); `rj::AudioSMPTE`; `rj::MidiSyncListener`; `zplOnsetTracking`.

## 7. Audio analysis and audio-reactivity

**What:** FFT of the audio input (with gain and channel selection) drives any param through `PhaseSourceFFT`. Bands are Bass, Low-Mid, Mid, and so on, each with a threshold. Clips carry their own audio tracks (waveform display, scrubbing).

**Evidence:** help *Equalizer* (`fftBarsComponent`), `fftInputGainSlider`, `fftInputChannelsComboBoxLabel`; RTTI `rj::AudioFFT`, `ra::ParamFFT`, `ra::AffectableFFT`, `rj::AudioWaveformImager`, `rj::AudioScrubbingSource`; presets `Ex FFT - Bass ON OFF`. Wire port types `spectrum`, `spectrum_bin`.

## 8. Autopilot

**What:** A layer can advance to the next or a random clip after N beats, N seconds, or N loops.
**Evidence:** REST `AutoPilot → target, duration_type, beats, seconds, loop_count, random_type, loop, compensate_transition`; help *Autopilot*, *Autopilot Action*, *Loops*.

## 9. Output: Advanced Output (projection mapping and LED)

**What:** The composition texture gets routed into **Screens**, each bound to a display, Spout, NDI, a capture card, or DMX. Each screen contains **Slices** (input rect → output quad with **bezier/grid warp**, perspective, rotation, flip), **Polygons**, **Masks**, **soft-edge blending** (power, luminance, gamma), black-level compensation, and **per-screen delay**. Slices can take their input from a specific layer or group (**Video Router**). **Lumiverses and Fixtures** sample pixels and send them as **DMX over Art-Net** for LED pixel mapping.

**Evidence:**
- help (~80 topics): *Add Screen*, *Add Slice*, *Add Polygon*, *Draw Mask*, *Add Lumiverse*, *Add Fixture*, *Input Mask*, *Edit Points Mode*, *Horizontal/Vertical Slice Warp Points*, *Enable Soft Edge*, *Soft Edge Power/Luminance/Gamma*, *Black Level Compensation*, *Screen Delay*, *Target IP*, *DMX Framerate*, *Show LED Grid*, *Open Fixture Editor*, *Color Space*, *Distribution*.
- RTTI `ra::BezierWarper`, `ra::Warper`, `ra::Keystone`, `ra::KeystoneMask`, `ra::Screen`, `ra::ScreenLayerTransform`, `ra::ParamScreenLayers`, `ra::Triangulate`, `rj::LumiverseCollection`, `rj::Fixture`, `rj::FixtureInstance`, `rj::DmxOutputArtNet`, `res::Transformer/Widget`.
- str: `//Soft Edge Texture Uniforms`, *Load Advanced Output Presets*.
- `default/Fixture Library/LED 16.xml` → `<ParamFixturePixels> Width/Height/Color Space/Distribution`.
- `artnet.dll` exports `artnet_raw_send_dmx`, `artnet_send_sync`, `artnet_send_poll_reply_resolume`.

## 10. Video I/O and inter-app sharing

| Direction | Tech | Evidence |
|---|---|---|
| In/out between apps (Win) | **Spout** (GL/DX11 interop shared textures) | `ra::SpoutVideoSource`, `rj::SpoutOutputDevice`, `spoutGL::GLDXready` strings, `licenses/spout.md` |
| In/out between apps (mac) | **Syphon** | `SyphonVideoSource`, `licenses/syphon.md` |
| Network video | **NDI** (send and receive, PTZ) | `Processing.NDI.Lib.x64.dll` imports `NDIlib_send_create`, `NDIlib_recv_ptz_pan_tilt`; `rj::NDIOutputDevice` |
| Capture cards | **AJA** (NTV2, quad-stream), **Blackmagic DeckLink**, **Datapath**, DirectShow webcams | `ra::CaptureDeviceAJA*`, `ra::CaptureDeviceDeckLink*`, `ra::CaptureDeviceDataPath*`, `ra::CaptureDeviceDirectShow*` |
| Pixel formats | V210 / P216 / YUV conversion for SDI | `ra::RGBtoV210`, `ra::V210Conversion`, `ra::P216Conversion` |
| Displays | Fullscreen outputs, display change detection | `rj::DisplayOutputDevice`, `ra::DisplayChangeDetectorWindows` |
| Virtual / API | Snapshot output for REST thumbnails | `rj::VirtualOutputDevice`, `rj::ApiSnapshotOutputDevice`, REST `/composition/monitors/{id}/snapshot.png` |

## 11. Recording and the render queue

**What:** Record the live output to a file (video and audio), and batch-render clips through a queue. Codecs: DXV3 (with or without alpha), H.264, ProRes 422/4444, MJPEG, and more.
**Evidence:** `default/Presets/Render and Record/*.xml` (11 presets); help *Record*, *Record Directory*, *Render Queue*, *Rendered Clip*; RTTI `ra::DXV3Compressor`, `ra::DXV4Compressor`, `ra::FFMPEGEncoder`, `ra::ProResCompressor`, `RenderQueueComponent::*`.

## 12. External control: MIDI, OSC, DMX, keyboard

**What:** Any parameter can be mapped from **keyboard, MIDI (notes, CC, pitch-bend, relative), OSC, or DMX (Art-Net input)**, with feedback output to MIDI LEDs and OSC. Mappings save as presets (APC40 MK II, APC Mini, nanoKONTROL2 included). A built-in OSC address space mirrors the composition tree.
**Evidence:** `default/Shortcuts/MIDI/*.xml`; help *Keyboard, MIDI, OSC and DMX Shortcuts*, *MIDI Out Velocity*, *OSC Output Wildcard*, *Add Art-Net Input*, *Universe*, *Subnet Number*; RTTI `rj::MidiShortcutManager`, `rj::OSCShortcutManager`, `rj::DMXShortcutManager`, `rj::APC`, `rj::ControlSurface`, `osc::ZeroConfigOSCTarget`; `oscpack` licence; `WINMM` imports `midiInOpen…`.

## 13. Remote control: Webserver, REST, WebSocket, MCP

**What:** An embedded HTTP server exposes an **OpenAPI 3.1 REST API** (258 endpoints) plus WebSocket push, Swagger docs, and two bundled React web apps (`rest/example`, `rest/triggered`). An official **MCP server** lets AI assistants drive Arena through that API.
**Evidence:** `rest/docs/swagger.yaml`; str *Enable Webserver & REST API*, `Sec-WebSocket-Accept`; `mcp/resolume_arena_mcp_server.mcpb` manifest ("Control Resolume Arena using natural language … Requires Resolume Arena 7.26+", `tools_generated: true`, so its tools are likely generated from the OpenAPI spec).

## 14. Wire — the node-based patching environment

**What:** A visual dataflow language for building your own effects, sources, and mixers. Patches are JSON graphs of nodes with **typed ports**. Wire is also used to ship many of Arena's newer effects, including all the AI depth and segmentation effects.

**Evidence ([wire-patches](evidence/wire-patches.md)):**
- Format: `{formatVersion, patch:{nodes:{id:{class:{id:UUID,version}, name, clock, attributes, constants, bounds}}, connections:[{from:[node,port], to:[node,port]}], meta:{author, category, description}}}`.
- Port types: `float, float2/3/4, integer, bool, color, string, trigger, flow, texture2d, texture2dr, mesh2d, polygon2d, path2d, geometry2d, camera2d, transformation2d, material, spectrum, spectrum_bin, resourceIsf, resourceVideo, resourceLut3d, resourceImage`. `resourceIsf` means it can load **ISF shaders**.
- Common nodes: Math (Add, Multiply, Divide, Map, Curve, Smooth, Random), logic (Gate, Equal, Not, On Change, Sequence), texture (Texture In/Out, Resize, Blur, Glow, Video Mixer, Cross Fader), 2D geometry (Mesh 2D, Rectangle, Transform, 2D Render, Shape Render), ML (Depth Estimation, Model Quality), and Transport Time.
- 30 bundled `.wired` plugins (Depth Blur, Background Removal, CRT, Spectrum Visualizer, Slice Snake, Tunnelines, …).

## 15. UI and workflow

**What:** A JUCE-based flex/tabbed panel layout with saveable **Interface presets** (Big Monitor, Dual Display, Many Layers, Minimal, …). It includes preview and output monitors, a file/effects/sources browser with search, a properties panel per selection, a dashboard, a composition list, a media manager (collect/relocate), undo/redo, notes, contextual help, and six localizations.
**Evidence:** `default/Presets/Interface/*.xml`; XML `<Layout><FlexContainer><TabbedContainer><Monitor><Files><Effects><Sources>…`; `docs/gui/*.txt` (877 UI strings × 6 languages); RTTI `rj::FlexContainerComponent`, `rj::UndoManager`, `resolume::PropertiesPanel`; help *Collect Media*, *Relocate File*.

## 16. Performance plumbing (inferred)

- Background **DMA texture upload thread** and PBOs: `ra::DMAUploadThread`, `ra::PixelBufferObject`, `ra::HardwareBuffer`.
- A task/thread system: `ra::TaskThread`, `ra::TaskGroup`, `ra::MultiTask`.
- GPU-compressed intra-frame codecs (DXV and Hap are DXT/BC-style) let the decoder upload compressed blocks straight to the GPU. This is the main reason VJ apps can play many HD layers at once.
- GPU monitoring: `ra::GPUMonitorStrategyNVX`, `GPUMonitorStrategyIntel`.
- Feedback-loop detection between outputs and inputs: `rj::FeedbackDetection`.

---

## Feature priority for a new VJ app

| Tier | Features |
|---|---|
| **MVP** | Composition grid (layers × columns × clips), blend modes, GPU effect chains, generators, BPM clock + tap, parameter model with phase sources (static, timeline, BPM, FFT), MIDI and keyboard mapping, fullscreen output, Hap playback, Spout or Syphon |
| **v1** | Decks, groups, crossfader, transitions, autopilot, cue points, OSC, REST/WebSocket API, NDI, recording, presets, ISF/FFGL plugin hosting, Ableton Link |
| **Pro** | Advanced output (slices, warping, soft edge), LED/DMX pixel mapping over Art-Net/sACN, capture cards, SMPTE/LTC, node-graph editor, ML effects (depth/segmentation), DJ-deck sync, MCP |
