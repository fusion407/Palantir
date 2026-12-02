# Palantir

**A live video-performance (VJ) engine for Windows.** Trigger clips from a grid, layer and blend them with effects, drive everything from the beat, the music and your controllers, and send the result to projectors, LED walls and other apps.

Palantir is written in C++20 with OpenGL 4.1 and Dear ImGui. It is an independent, clean-room project, not affiliated with or derived from any commercial VJ software.

## Features

- **Clips and layers:** a clip grid with columns, decks and layer groups; play modes (loop, bounce, once, random beat), cue points, speed and reverse; transitions between clips (crossfade, additive, dip, wipe, or any FFGL mixer); an A/B crossfader, solo and bypass.
- **Video:** Hap / Hap Alpha / Hap Q (GPU-compressed) and ordinary files (`.mp4`, `.mkv`, `.avi`, `.wmv`, H.264 `.mov`) decoded by Windows, on the GPU for Full HD and up; their sound plays in sync, with per-layer and per-clip volume.
- **Generators and effects:** ISF shaders, FFGL 2 plugins (sources, effects and mixers), and a node-graph editor for building your own, including AI depth and person-segmentation nodes (ONNX Runtime, optional).
- **Modulation:** any parameter can follow BPM, the timeline, audio bands, LFOs, envelopes, curves, steps or a formula, with modifier stacks.
- **Control:** MIDI (learn, endless encoders, MIDI clock), OSC with OSCQuery discovery, keyboard, Ableton Link, LTC timecode, a REST / WebSocket API with a phone-friendly web remote, and an MCP server so AI assistants can drive it.
- **Output:** fullscreen on any monitor, multiple screens with slices, warping, edge blending and masks, LED pixel mapping over Art-Net, Spout and NDI® in and out, and recording to Hap with sound.
- **Library and preview:** a library with sections, folders, search and drag-and-drop import; a preview that plays any clip or file (with sound) before it goes live.
- **Robustness:** log files, crash reports, automatic crash recovery, and a performance panel with a hitch log.

## Requirements

- Windows 10 or 11 (64-bit)
- A GPU with OpenGL 4.1
- To build: Visual Studio 2022 or later with the C++ workload (MSVC) and CMake 3.24+

Optional: the [NDI® SDK](https://ndi.video/) (NDI in/out, found automatically when installed; the NDI runtime is loaded from the user's own install and is not included here), and ONNX Runtime with models for the AI nodes (`tools/fetch-ml.ps1`).

## Build

From a *Developer PowerShell for Visual Studio*:

```powershell
cmake -S . -B build
cmake --build build --config Release
.\build\Release\palantir.exe
```

The first configure step downloads these through FetchContent: GLFW 3.4, nlohmann/json 3.11.3, Dear ImGui 1.91.9b, Snappy 1.2.1, the Vidvox Hap reference codec, stb, miniaudio 0.11.21, RtMidi 6.0.0, Spout2 2.007h and Ableton Link.

Build targets:

| Target | What it is |
|---|---|
| `palantir` | The app |
| `hapgen` | Generates Hap test clips |
| `palantir_tests` | 152 unit tests |
| `palantir_mcp` | MCP server (stdio) so AI assistants can control a running Palantir |
| `palantir_test_invert` | A tiny FFGL test plugin, built into `plugins/` |

## Test media

Palantir plays **Hap**-family QuickTime files: Hap, Hap Alpha, Hap Q, Hap Q Alpha, and Hap R. Generate original test clips with:

```powershell
.\build\Release\hapgen.exe media\test
```

To use your own footage, drop the files onto the library (they are copied into `media/`), put them in `media/` yourself (they appear within two seconds), or drag them straight onto the grid. Ordinary video (`.mp4`, `.mkv`, `.avi`, `.wmv`, H.264 or HEVC `.mov`) is decoded by Windows itself. For the smoothest playback of many clips at high resolution, encode to Hap with any Hap-capable encoder, such as `ffmpeg -c:v hap`. `media/` is git-ignored.

## Library

The library panel groups its items into sections, each with a type tag on the right. *Search* filters every section; files in subfolders show their folder (`test/clip.mp4`).

| Section | What's in it | Tags | Folder |
|---|---|---|---|
| **Media** | Videos: Hap `.mov`, and `.mp4` / `.mkv` / `.avi` / `.wmv` / H.264 `.mov` decoded by Windows Media Foundation | `MOV`, `MP4`, … | `media/` |
| **Generators** | ISF generators, node graphs without an *Input* node, FFGL 2 source plugins | `ISF`, `graph`, `FFGL` | `shaders/`, `graphs/`, `plugins/` |
| **Effects** | ISF effects (an `inputImage` input), node graphs with an *Input* node, FFGL 2 effect plugins | `ISF`, `graph`, `FFGL` | `effects/`, `graphs/`, `plugins/` |
| **Mixers** | FFGL 2 mixer plugins: layer blend modes and transitions | `FFGL` | `plugins/` |
| **Live inputs** | Cameras and capture devices, Spout senders, NDI® sources (refreshed every 2 s) | `camera`, `Spout`, `NDI®` | — |

Drop files from Explorer onto the library to add them: each is copied into the folder for its kind (a video into `media/`, an ISF effect into `effects/`, a plugin into `plugins/`, ...). A file already there is not copied again; a different file with the same name gets " (2)". Files added to or removed from the folders by other means show up within two seconds.

Folders: *+ New* → *Folder in Media...*, or right-click a section or a folder → *New folder...*. Folders show as a tree; drag library files onto a folder to move them there (or onto the section's title to move them back to the top). Clips using a moved file follow it. Right-click a folder to show it in Explorer or remove it (only when empty).

Standard ISF files work, including multi-pass ones (`PASSES` with persistent and float buffers). Image inputs other than `inputImage` aren't supported yet. Saving a shader reloads it live in the grid.

## Run

```powershell
.\build\Release\palantir.exe
```

Palantir opens one window in three columns: the library on the left; the clip grid over properties in the middle; preview over output, tempo and audio on the right. Drag the bars between the columns to resize them.
- **Preview** plays a library file you click, or the grid clip you select, on its own: it never reaches the audience. Use it to check a clip before firing it.
- **Output** is what the audience sees: the live composition (or, with screens set up, a screen you pick above it). Click it to edit the composition's effects, or drop an effect on it.
- **Fullscreen output** (toolbar) opens the output on the monitor or projector picked next to it; *Exit fullscreen* closes that window. The output stays in the Palantir window either way. Screens set up in *Output setup* open fullscreen on their own monitor, or stay *Palantir window only*.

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
| Crossfade between two sets of layers | Each layer's **-/A/B** button picks its side. The **A–B** slider in the toolbar fades between them. The curve is linear or constant power (Composition properties). |
| Switch sets mid-show | Click the **deck tabs** above the grid. *+ Deck* adds an empty one. Clips keep playing across the switch, shown as `>` on the layer, until you trigger something else. |
| Isolate a layer | **S** (solo). While any layer is solo, only solo layers show. |
| Group layers | Layer properties → *Group* → *+ New group*, then add other layers to it. Group opacity and bypass apply to every member. |
| Run a timecoded show | Control tab → *Read LTC from audio input*. Add cues (*+ Cue* takes the current timecode) that trigger columns as timecode passes them. If LTC is on one channel of a multi-channel interface, choose it under *LTC channel*. |
| Lock a clip to timecode | Select the clip → *Chase timecode*, and set the timecode where the clip starts (*Set to current* takes the incoming one). The playhead then follows LTC, including jumps and rewinds; with no signal the clip holds its frame. |
| Sync to a DJ mixer or DAW | Control tab → *Follow MIDI clock*. MIDI Start resyncs the bar. |
| Send the output over the network | Toolbar → *NDI®* (or `--ndi-out`, `--ndi-name NAME`). Other NDI apps see it as "MACHINE (Palantir)". It sends up to 60 frames a second, read back from the GPU without stalling rendering. The audio input goes with it as stereo sound (untick *sound* next to NDI® to send picture only). The frame rate is chosen next to it (24–60, or `--ndi-fps N`). |
| Open a show whose media moved | A red *Missing media (N)* button and window appear. *Locate…* one file (the rest are looked for in the same place), or pick a folder (*Browse…*) and *Search folder*. Pictures and sub-graphs used inside node graphs are found and fixed too (the `.pgraph` files are updated). Over the API: `POST /media/relink {"folder":"D:/Show"}`. |
| Fire columns without a stutter | Movie clips keep their first frame decoded while idle, and decode ahead while playing, so a fired column shows the right frame at once. Hover the fps readout to see per-stage timing and how many movie frames were late. |
| Use a camera or capture card as a clip | Webcams, USB capture devices and virtual cameras appear in the library as **[CAM]**; drag one onto a grid cell. It opens at its largest mode up to 1920×1080, and several clips can share one camera. Over the API: `{"kind":"camera","sender":"Device name"}`. |
| Use an NDI source as a clip | Live NDI sources appear in the library as **[NDI]**; drag one onto a grid cell. Over the API: `PUT /layers/{n}/clips/{m}` with `{"kind":"ndi","sender":"MACHINE (name)"}`. |
| Sync with Link apps on the network | Control tab → *Ableton Link* → *Link* (or `--link`). Palantir joins the session's tempo and bar phase; changing the BPM here (typed, tapped or from MIDI clock) changes it for every peer. Nudge and resync have no lasting effect while Link is on, because the session sets the phase. |
| Change how a layer moves between clips | Layer properties → *Transition* time and style: crossfade, additive, dip to black, or wipe. A clip can override it with *Own transition* (its own time and style, or a cut). |
| Play a movie once and clear the layer | Clip play mode → *Play once & clear* |
| Start an animation from the top each time a clip fires | On a clip's parameter driven by Timeline or BPM, tick *restart* |
| Use an FFGL mixer as a transition | The layer's transition style list (and a clip's, under *Own transition*) shows the mixers in `plugins/` under *FFGL mixers*. The mixer gets the outgoing and incoming clips; its parameter named like *progress*, *transition*, *mix*, *fade*, *balance* or *amount* (else its first) runs from 0 to 1 over the transition time, and the others stay at their defaults. REST: `PUT /layers/{n}` with `{"transitionPlugin":"C:/.../mixer.dll"}` (or `null`); for a clip, `PUT /layers/{n}/clips/{m}/transport` with `{"transition":{"seconds":1,"plugin":"C:/.../mixer.dll"}}`. |
| Blend a layer with an FFGL mixer | The layer's blend list shows the mixer plugins found in `plugins/` under *FFGL mixers*. The mixer gets the layers below and this layer; the layer's opacity fades its result in. Its parameters appear in the layer's properties and at `layers/N/blend/<name>` (OSC, MIDI learn, REST). Over REST: `PUT /layers/{n}` with `{"blendPlugin":"C:/.../mixer.dll"}` (or `null`). |
| Send one group of layers to its own output | *Output setup* → a slice → *Source* → *Group: …*. That slice shows only the group's layers, blended together on their own (with their opacities and the group's), for example the band's backdrop on one projector and the full mix on another. |
| Shape a value with a formula | On any parameter: *Add modifier* → *Expression*, then type a formula of `x` (the value so far, 0..1), `t`, `beat`, `bpm`, `bass`, `lowmid`, `mid`, `high`, `level`, for example `x * (0.5 + 0.5 * sin(beat * pi))` or `bass > 0.6 ? 1 : x`. Hover the field for the full list. A mistake is shown in red and the value passes through. |
| Fade colours through the rainbow | On a colour driven by a source, tick *via hue*: red to blue then passes through magenta instead of a dull purple. |
| Choose a camera's resolution and rate | Select the camera clip → *Camera mode*. The list shows what the device offers once it is open; *Automatic* is the largest picture up to 1920×1080. The choice is per device and is remembered. |
| Draw the sound | Add **audio_scope** from the library: the spectrum and both channels' waveforms. Your own ISF shaders can take `"TYPE": "audio"` (the waveform: one row per channel, left then right, 512 samples, 0.5 = silence) and `"TYPE": "audioFFT"` (1024 linear frequency bins, 0..1) inputs. |
| Launch on the beat or bar | *Launch quantize*: Off, Beat, or Bar. Pending cells blink until they fire. |

### Live control (MIDI, OSC, keyboard)

| Task | How |
|---|---|
| Connect a controller | **Control** tab → pick the MIDI *In* and *Out* ports. *Out* lights the pads and echoes fader positions. |
| Use endless encoders | After learning a CC, set its mode in the mapping list: *Relative (2's complement)*, *(64 = centre)* or *(sign bit)*, whichever your controller sends, and how many ticks cover the full range. |
| Map anything | Press **LEARN** in the toolbar, click a target, then press or move a control. Targets: a clip, a column header, a layer **X**, *TAP*, *Resync*, *Clear All*, *< Col* / *Col >*, or the **L** next to any parameter. Keys can be learned too. |
| Start from a template | *8x8 grid template* gives an APC mini-style layout (see below). Change any of it with Learn. |
| Pad LED colours | The four numbers in the Control tab: velocities for playing, pending (blinks), loaded, and empty |
| Save / load setups | Mappings save themselves to `%APPDATA%\Palantir\mappings.json`. Named presets live in `%APPDATA%\Palantir\controllers\`. |

The 8x8 grid template maps:

| Controller input | Action |
|---|---|
| Pads, notes 0–63 (bottom-left is note 0) | Clips. The bottom row is layer 1. |
| Notes 64–71 | Column triggers |
| Notes 82–89 | Clear layer |
| CC 48–55 | Opacity for layers 1–8 |
| CC 56 | Master |
| Note 98 | Tap tempo |

**OSC.** By default Palantir listens on UDP port **7000** and sends feedback to **127.0.0.1:7001**. You can change both in the Control tab. Parameter values are normalized to 0–1. OSCQuery apps (TouchOSC, Chataigne, …) find the address space on their own: it is served on TCP port 7000 and advertised on the network as "Palantir".

| Address | Effect |
|---|---|
| `/palantir/layers/2/opacity 0.5` | Any parameter, by path: `composition/master`, `layers/N/clips/M/speed`, `layers/N/clips/M/params/<name>`, `…/effects/K/<name>` |
| `/palantir/layers/N/clips/M/connect` | Trigger a clip |
| `/palantir/columns/M/connect` | Trigger a column |
| `/palantir/layers/N/clear` / `/palantir/clear` | Clear a layer / clear all |
| `/palantir/next` / `/palantir/prev` | Next / previous column |
| `/palantir/tempo/tap` / `/palantir/tempo/resync` / `/palantir/tempo/bpm 128` | Tempo controls |

Palantir sends back `/palantir/<param path>`, `/palantir/layers/N/clips/M/connected`, `/palantir/tempo/bpm`, and `/palantir/tempo/beat`.

### Transport, transitions, and autopilot

| Feature | How |
|---|---|
| Clip playback | Select a clip, then choose a play mode: *Loop*, *Bounce*, *Play once & hold*, or *Random frame per beat*. *Reverse* plays backwards. *Speed* is a parameter, so you can modulate it. |
| Cue points | 4 per clip. *Set N* stores the playhead, *Go N* plays from it, and right-click resets or clears it. |
| Crossfade | Select a layer and set *Crossfade* in seconds. The demo uses 0.5 s on layer 1. |
| Autopilot | Select a layer and choose *Next clip* or *Random clip* every N beats or seconds. It switches exactly on the boundary. |

### Files, recording, and sharing

| Task | How |
|---|---|
| Save / open a set | **Save** / **Open** in the toolbar, or Ctrl+S, Ctrl+Shift+S, Ctrl+O, Ctrl+N. You can also pass a file: `palantir.exe show.palantir`. Files are JSON, and media paths are also stored relative to the file, so you can move the project folder. |
| Record the output | **REC** or Ctrl+R records a Hap movie at 30 fps to `Videos\Palantir`, with the audio input's sound (mono PCM) when one is running. Drag the result back onto the grid to play it. If the encoders can't keep up, a frame repeats the previous one rather than slowing the show, so picture and sound stay in sync. `recinfo FILE.mov` (next to the exe) shows a recording's tracks and lengths. |
| Send to other apps | Tick **Spout** in the toolbar. OBS, TouchDesigner, Resolume, and other Spout apps see a sender called "Palantir". |
| Receive from other apps | Drag a **[SPOUT]** entry from the library onto a cell |
| FFGL plugins | Put FFGL 2 effect `.dll`s in `plugins/` next to the exe. They appear as **[FFGL]** and work like ISF effects, including modulation and mapping. |

### Remote control: web, REST, and AI assistants

Palantir serves an API and a web remote on **http://127.0.0.1:8080/**. The Control tab shows the address.

| Use | How |
|---|---|
| Phone or tablet remote | Start with `--http-host 0.0.0.0`, then open `http://<this PC's IP>:8080/` on the phone. You get the beat bar, tap tempo, the clip grid with thumbnails, layer faders, master, and an output preview. Add `--api-token SOMETHING-LONG` and open `http://<this PC's IP>:8080/?token=SOMETHING-LONG` instead; without a token anyone on the network can control Palantir. |
| Scripts and other apps | REST under `/api/v1/`. The contract is at `/api/v1/openapi.json`. Example: `curl -X POST http://127.0.0.1:8080/api/v1/columns/2/trigger` |
| Live updates | WebSocket `ws://127.0.0.1:8080/api/v1/ws`. It sends `{"type":"state",...}` on every change and `{"type":"beat",...}` on every beat. Send `{"id":1,"method":"PUT","path":"params/composition/master","body":{"value":0.5}}` on it to make a request; the answer comes back as `{"type":"response","id":1,"status":200,"body":...}`. |
| AI assistants (MCP) | Add `palantir_mcp.exe` as a stdio MCP server (`--port 8080` if you changed it, `--token` or `PALANTIR_API_TOKEN` if the API has one). It offers 20 tools, such as `get_state`, `trigger_clip`, `modulate_param`, `add_effect`, and `get_snapshot`. |

### Advanced output: projectors, warping, LEDs

Click **Output setup** in the toolbar.

| Task | How |
|---|---|
| Edge-blend several projectors | Start from *3-projector blend* (20% overlaps), then set each screen's *Output to* a monitor. Soft edges are corrected for the projector's gamma, so overlaps add up to even brightness. |
| Map onto a surface | Add a screen and a slice. Drag the slice's input corners on the composition, then drag the warp points on the screen preview. Raise *Warp grid* for more points, and tick *Smooth warp* for curved surfaces. |
| Send one layer somewhere else | Set a slice's *Source* to a layer. Its opacity still applies. |
| Mask part of a screen | Select a slice, click *+ Mask*, then drag the pink polygon points on the output preview. *+ Point* adds a corner, and *Invert* shows only the outside. |
| Drive an LED strip | Click *+ LED strip*, pick Art-Net or sACN, then set host, universe, start channel, pixel count, and colour order. Drag the strip's ends on the composition. 170 pixels fit in a universe, and longer strips continue in the next one. |

The setup is saved in the composition. Scripts can read and write it at `GET/PUT /api/v1/output`.

### Node graphs

Build generators and effects by wiring nodes instead of writing shaders. *+ Graph* or *+ Effect graph* in the library creates a starter graph in `graphs/` and opens it. Double-click a [GRAPH] item, or press *Edit graph* in Properties, to edit an existing one.

- **Value nodes** (yellow pins) are computed on the CPU every frame: Constant, Param, Time, Beat, LFO, Audio, Math, Map range, Smooth.
- **Texture nodes** (blue pins) render on the GPU: Input, Output, Solid color, Gradient, Noise, Shape, Transform, Blur, Blend, Color adjust, Kaleidoscope, Displace, Threshold, Feedback, and **Image file** (PNG, JPEG, BMP, TGA or GIF; fit, fill or stretch).
- **Sub-graph** (green) runs another `.pgraph` as one node. Its Param nodes appear as the node's inputs (up to six, named after the params), and if it is an effect, its *image* input feeds the inner Input node. Right-click it → *Open sub-graph* to edit the inner graph. A graph cannot contain itself.
- **AI nodes** (ONNX Runtime): *Depth* estimates distance from a single image (MiDaS small; near is bright), and *Segment* separates the main subject from the background (U²-Net-p) as a mask or a cut-out. They run on a background thread, so the result trails the image by the inference time (about 30 ms for depth and 200 ms for segmentation on a CPU). Examples: `graphs/ai-cutout.pgraph` puts the subject over a moving gradient, and `graphs/ai-depth-fog.pgraph` darkens what is far away. They need the ML files: run `tools\fetch-ml.ps1` once, then re-run CMake.
- Image and sub-graph files are stored relative to the graph file, so a folder of graphs can be moved as a whole. Editing them reloads every graph that uses them.
- Any unconnected value input can be typed into on the node; connect a value output to drive it instead.
- **Param** nodes become ordinary parameters on the clip or effect, so they can be modulated, MIDI-mapped, and set over OSC or the API.
- Loops are only allowed through a **Feedback** node's input, which reads the previous frame.

In the editor: right-click the canvas to add a node, drag from a pin to connect, drag a connected input away to disconnect, middle-drag to pan, the mouse wheel to zoom (click the % readout to reset), Del to delete, and Ctrl+Z / Ctrl+Y to undo and redo. The preview shows the graph live (an effect graph previews on the current output). Edits save automatically. Every clip and effect using the file reloads within half a second, and keeps the values of params that still exist.

### Sound

- **Sound out** (right column, *AUDIO*) plays the sound tracks of movie clips: `.mp4` and other files Windows decodes (AAC, MP3, PCM, ...), and Hap `.mov` files with PCM sound. Pick the output device (or *Default output*, which follows Windows) and the volume; the bar under it is the level.
- Sound and picture are controlled separately: **Opacity** (and the master) is the picture only; **Vol** next to it in each layer panel is the layer's sound (`layers/N/volume` for OSC, MIDI, REST and modulation), and each movie clip has its own *Volume* too (`layers/N/clips/M/volume`). A bypassed layer is silent, and with solo on only solo layers play. The sound follows the clip's playhead: transitions (the outgoing clip fades out as the incoming one fades in), loops, cue jumps and speed (which also changes the pitch). Reverse, bounce going backwards and random-beat play silently.
- **The preview has sound too**, with its own volume under the preview player. With *Mute while output plays* ticked (the default) it is heard only while no output clip is playing sound, so preview and output never mix; untick it to hear both.
- **Listen to** is what audio-reactive parameters follow: a microphone or line input, or an output's *"... - what's playing"*, which follows everything Windows plays through it (music from another app, or Palantir's own clips).
- Both choices and the volume are remembered (`audio.json` in the settings folder).

### Smooth playback

- Ordinary video files are decoded on their own threads into NV12 (what the decoder produces) and turned into RGB on the GPU. Full HD and bigger use the GPU's decoder (Direct3D 11) when it can; smaller ones decode on the CPU, which is quicker per frame for them. `PALANTIR_HW_DECODE=all` uses the GPU decoder for every size, `PALANTIR_NO_HW_DECODE=1` never.
- The render thread runs above normal priority and decoders below it, and each software decoder uses a few threads rather than one per core, so starting several clips at once doesn't make the output stutter.
- A clip that hasn't been drawn for about 2 s drops its read-ahead frames but keeps the frame it starts on decoded, so firing it shows that frame at once; at the end of a clip its first frames are decoded in advance, so loops restart without a gap.
- *Performance* (the Control tab) shows each stage's time, decoding, late movie frames and the **worst frame** of the last second. A frame that takes more than 25 ms is written to the log (`[hitch]`) with where its time went.

### Editing

| Action | How |
|---|---|
| Select what to edit | Click a clip, a layer name, the output view, or *Composition* |
| Add clips | Drag from the library or from Explorer onto a cell |
| Move or swap clips | Drag a cell onto another cell |
| Remove a clip | Right-click → *Remove clip* |
| Add an effect | Drag an item from *Effects* onto a clip, a layer panel, or the output view. Or use *+ Add effect* in Properties. |
| Edit effects | Checkbox to enable or bypass. ▲▼ to reorder. **X** to remove. *Mix* sets dry/wet. |
| Modulate a parameter | In Properties, set its source to **Timeline**, **BPM**, or **Audio**. Then pick the shape and period, or the band, gain, and threshold, and the from/to range. |
| Undo / redo edits | Ctrl+Z / Ctrl+Y. Undo doesn't touch play state or tempo. |

### Command-line options

| Option | Effect |
|---|---|
| `--shaders DIR` / `--effects DIR` / `--graphs DIR` / `--media DIR` | Library folders. By default Palantir searches next to the exe, then up to 3 parent folders. |
| `--empty` | Start with an empty grid |
| `--no-audio` / `--fake-audio` | No audio input / a synthetic kick drum on every beat |
| `--no-sound` / `--sound-volume V` | No sound output (movie clips play silently) / start at volume V (0..1) |
| `--bpm N` | Starting tempo |
| `--output-monitor N` / `--fullscreen` | Pick the output monitor, or start fullscreen |
| `--preview FILE` | Show a video or generator file in the preview at start |
| `--trigger-column N` | Trigger column N (1-based) at startup |
| `--osc-in PORT` / `--osc-out HOST:PORT` / `--no-osc` | OSC settings |
| `--midi-in NAME` / `--midi-out NAME` | Open MIDI ports whose names contain NAME |
| `--frames N --capture out.ppm [--capture-ui ui.ppm]` | Render N frames, save images, print live modulated values and layer state, then exit (for tests). Prints `[fps]` and `[perf]` (per-stage CPU/GPU ms, movie decode rate, late frames) every second |
| `file.palantir` | Open a composition at startup |
| `--control-size WxH` | Control window size (default 1500x900) |
| `--edit-graph FILE.pgraph` | Open a node graph in the editor at startup (`--graph-zoom F` sets the canvas zoom) |
| `--record out.mov` / `--spout-out` | Start recording / Spout output at startup |
| `--http-port N` / `--http-host ADDR` / `--no-http` | API server settings |
| `--api-token TOKEN` | Require this token for the API (also `PALANTIR_API_TOKEN`) |
| `--output-preset blend3` / `--output-editor` / `--capture-screens PREFIX` | Test helpers for advanced output |
| `--fake-ltc HH:MM:SS:FF` | Test helper: decode a synthesized LTC signal starting at that time |
| `--ltc-channel N` | Read LTC from audio input channel N (1-based; default: all channels mixed) |
| `--trigger-column-at N:FRAME` / `--control-tab` | Test helpers: trigger column N at frame FRAME / open the Control tab |

## Licence

Palantir's own code has no licence chosen yet. It links **Ableton Link** (GPLv2 or later, [github.com/Ableton/link](https://github.com/Ableton/link)), so **any build you give to others must be distributed under the GPL** (version 2 or later), with its source. Using it yourself is not affected. Ableton also sells a proprietary Link licence, which would lift this.

The optional ML files that `tools\fetch-ml.ps1` downloads into `deps/ml` (not in git) are: ONNX Runtime with DirectML (MIT), MiDaS v2.1 small (MIT, Intel ISL), and U²-Net-p (Apache 2.0, Xuebin Qin et al.; ONNX export from the rembg project, MIT). The script checks their SHA-256 hashes.

**NDI®** support is built when the NDI SDK is installed (found through `NDI_SDK_DIR`, `C:/Program Files/NDI/NDI 6 SDK`, or the CMake variable `PALANTIR_NDI_SDK`). NDI® is a registered trademark of Vizrt NDI AB; see [ndi.video](https://ndi.video/). Palantir is not made or endorsed by Vizrt NDI AB. Palantir loads the NDI runtime that the user installed (NDI Tools or the NDI Runtime, via `NDI_RUNTIME_DIR_V6`) and does not ship it. Without it, the NDI controls are disabled and everything else works. Because Palantir builds are GPL (Ableton Link), keep it that way: don't bundle the proprietary NDI DLL with GPL builds you distribute.

The other bundled libraries are permissive (MIT, BSD, zlib, public domain): GLFW, Dear ImGui, nlohmann/json, Snappy, the Vidvox Hap codec, stb, miniaudio, RtMidi and Spout2.

## Tests

```powershell
.\build\Release\palantir_tests.exe
```

`.github/workflows/ci.yml` builds Palantir and runs these tests on Windows on every push and pull request (NDI and ONNX Runtime are built disabled there). To build the same way locally: `cmake -S . -B build-ci -DPALANTIR_WITH_NDI=OFF -DPALANTIR_WITH_ML=OFF`.

## Logs, crashes and recovery

Everything lives in `%APPDATA%\Palantir` (or the folder in `PALANTIR_CONFIG_DIR`):

| Folder | What is in it |
|---|---|
| `logs\` | A log of each run, `palantir-YYYYMMDD-HHMMSS.log`: everything printed to the console, with times. The newest 10 are kept. `--no-log` turns it off. |
| `crashes\` | A crash dump (`.dmp`) for each crash, for debugging in Visual Studio or WinDbg. The newest 5 are kept. The log says what happened (for example "access violation", or the message of an uncaught exception). |
| `recovery\` | The composition as it was when Palantir crashed, and an autosave written every minute while there are unsaved edits (`--autosave-seconds N`). |

If Palantir crashes, is killed or loses power, the next start shows **Recover composition**. *Open recovered composition* opens it as a new, unsaved composition (it never overwrites your file); *Discard* drops it. `--recover` opens it without asking.

## License

Palantir is free software under the **GNU General Public License v3.0** (see [LICENSE](LICENSE)). It uses [Ableton Link](https://github.com/Ableton/link), which is available under the GPL; anyone distributing Palantir must do so under GPL-compatible terms.

Third-party components keep their own licences: GLFW (zlib), nlohmann/json (MIT), Dear ImGui (MIT), Snappy (BSD-3), Hap (BSD-2), stb (public domain / MIT), miniaudio (public domain / MIT-0), RtMidi (MIT-style), Spout2 (BSD-2), Ableton Link (GPL-2.0+). NDI® is a registered trademark of Vizrt NDI AB; the NDI SDK and runtime are not part of this repository.
