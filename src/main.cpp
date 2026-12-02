// Palantir — clip grid, Hap playback, layer compositing, parameter modulation.
//
//   palantir [composition.palantir] [--shaders DIR] [--effects DIR] [--media DIR] [--graphs DIR] [--edit-graph FILE.pgraph] [--empty] [--no-audio] [--fake-audio]
//            [--bpm N] [--output-monitor N] [--fullscreen] [--trigger-column N]
//            [--frames N] [--capture out.ppm] [--capture-ui ui.ppm] [--preview file]
//            [--capture-screens PREFIX] [--output-preset blend3]
//            [--record out.mov] [--spout-out] [--ndi-out] [--ndi-name NAME] [--ndi-fps 60] [--http-port 8080] [--http-host 127.0.0.1] [--no-http] [--api-token TOKEN]
//            [--no-log] [--recover] [--autosave-seconds 60]
//            [--fake-ltc HH:MM:SS:FF] [--ltc-channel N] [--audio-device NAME] [--link] [--artnet-discover]
//            [--osc-in PORT] [--osc-out HOST:PORT] [--no-osc] [--midi-in NAME] [--midi-out NAME]
//
// Two windows share one GL context group: the control window (ImGui) renders
// the composition; the output window only displays the final texture.

#ifndef GLFW_INCLUDE_NONE
#define GLFW_INCLUDE_NONE
#endif
#include <GLFW/glfw3.h>

#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <optional>
#include <filesystem>
#include <fstream>
#include <future>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#include "api/http_server.h"
#include "api/rest_api.h"
#include "audio/analyzer.h"
#include "audio/audio_input.h"
#include "audio/audio_output.h"
#include "media/video_file.h"
#include "control/artnet.h"
#include "core/media_relink.h"
#include "control/dmx.h"
#include "control/midi_io.h"
#include "control/osc.h"
#include "control/oscquery.h"
#include "sys/crash.h"
#include "sys/log.h"
#include "sys/session.h"
#include "control/router.h"
#include "core/engine.h"
#include "core/ltc.h"
#include "core/midi_clock.h"
#include "core/serialize.h"
#include "media/recorder.h"
#include "ui/file_dialog.h"
#include "video/camera_io.h"
#include <nlohmann/json.hpp>
#include "video/ndi_io.h"
#include "video/spout_io.h"
#include "stb_image_write.h"
#include "media/hap_player.h"
#include "render/compositor.h"
#include "render/gl.h"
#include "ui/control_panel.h"
#include "ui/theme.h"
#include "ml/model_runner.h"
#include "sync/link_sync.h"
#include "ui/graph_editor.h"

namespace fs = std::filesystem;
using namespace palantir;

namespace {

struct Options {
  fs::path shaders, effects, media, plugins, graphs;
  fs::path editGraph;  // open this graph in the editor at startup
  float graphZoom = 1;  // editor canvas zoom at startup (tests / captures)
  fs::path composition;  // open at startup
  fs::path record;       // start recording at startup (tests)
  bool spoutOut = false;
  bool ndiOut = false;       // send the output over NDI at startup
  std::string ndiName;       // NDI sender name (default "Palantir")
  int ndiFps = 60;
  fs::path captureScreens;  // prefix for per-screen captures (tests)
  std::string outputPreset; // "blend3": three soft-edged projectors (tests/demo)
  bool outputEditor = false; // open the advanced output editor at startup
  std::string fakeLtc;       // synthesize LTC from this timecode (tests, no audio hardware)
  bool link = false;         // join an Ableton Link session at startup
  bool artnetDiscover = false;  // Art-Net discovery at startup
  int controlW = 1500, controlH = 900;  // control window size (--control-size WxH)
  int ltcChannel = 0;        // 1-based audio channel carrying LTC (0 = all mixed)
  std::string audioDevice;   // capture device whose name contains this
  int httpPort = 8080;
  std::string httpHost = "127.0.0.1";
  bool noHttp = false;
  bool noLog = false, recover = false;
  double autosaveSeconds = 60;
  std::string crashTest;  // --crash-test access|abort|throw|stack (testing the crash handler)
  int crashAtFrame = -1;
  std::string apiToken;  // --api-token, or the PALANTIR_API_TOKEN environment variable
  bool empty = false, noAudio = false, fakeAudio = false;
  bool noSound = false;       // no sound output (movie clips play silently)
  float soundVolume = -1;     // -1 = as saved
  double bpm = 0;
  int outputMonitor = -1;  // -1 = last monitor
  bool fullscreen = false;
  int triggerColumn = -1;  // 1-based on the command line
  int laterColumn = -1, laterFrame = -1;  // --trigger-column-at N:FRAME (tests)
  bool controlTab = false;
  int frames = 0;
  fs::path capture, captureUi;
  fs::path preview;  // a file to show in the preview at start
  int oscIn = 7000;
  std::string oscOutHost = "127.0.0.1";
  int oscOutPort = 7001;
  bool noOsc = false;
  std::string midiIn, midiOut;  // port name substrings to open at startup
};

// Finds `name` next to the exe or in up to 3 parent directories (repo root during development).
fs::path findDir(const fs::path& exeDir, const char* name) {
  fs::path d = exeDir;
  for (int i = 0; i < 4; ++i) {
    if (fs::is_directory(d / name)) return d / name;
    if (!d.has_parent_path() || d.parent_path() == d) break;
    d = d.parent_path();
  }
  return exeDir / name;
}

Options parseArgs(int argc, char** argv) {
  Options o;
  for (int i = 1; i < argc; ++i) {
    std::string s = argv[i];
    auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : ""; };
    if (s == "--shaders") o.shaders = next();
    else if (s == "--effects") o.effects = next();
    else if (s == "--media") o.media = next();
    else if (s == "--graphs") o.graphs = next();
    else if (s == "--edit-graph") o.editGraph = next();
    else if (s == "--graph-zoom") o.graphZoom = std::stof(next());
    else if (s == "--empty") o.empty = true;
    else if (s == "--no-audio") o.noAudio = true;
    else if (s == "--no-sound") o.noSound = true;
    else if (s == "--sound-volume") o.soundVolume = std::stof(next());
    else if (s == "--fake-audio") o.fakeAudio = true;
    else if (s == "--bpm") o.bpm = std::stod(next());
    else if (s == "--output-monitor") o.outputMonitor = std::stoi(next());
    else if (s == "--fullscreen") o.fullscreen = true;
    else if (s == "--trigger-column") o.triggerColumn = std::stoi(next());
    else if (s == "--trigger-column-at") {
      const std::string v = next();
      const auto colon = v.find(':');
      if (colon != std::string::npos) { o.laterColumn = std::stoi(v.substr(0, colon)); o.laterFrame = std::stoi(v.substr(colon + 1)); }
    }
    else if (s == "--control-tab") o.controlTab = true;
    else if (s == "--frames") o.frames = std::stoi(next());
    else if (s == "--capture") o.capture = next();
    else if (s == "--capture-ui") o.captureUi = next();
    else if (s == "--preview") o.preview = next();
    else if (s == "--osc-in") o.oscIn = std::stoi(next());
    else if (s == "--osc-out") {
      const std::string v = next();
      const auto colon = v.rfind(':');
      if (colon != std::string::npos) { o.oscOutHost = v.substr(0, colon); o.oscOutPort = std::stoi(v.substr(colon + 1)); }
    }
    else if (s == "--no-osc") o.noOsc = true;
    else if (s == "--midi-in") o.midiIn = next();
    else if (s == "--midi-out") o.midiOut = next();
    else if (s == "--record") o.record = next();
    else if (s == "--spout-out") o.spoutOut = true;
    else if (s == "--ndi-out") o.ndiOut = true;
    else if (s == "--ndi-name") o.ndiName = next();
    else if (s == "--ndi-fps") o.ndiFps = std::clamp(std::stoi(next()), 1, 120);
    else if (s == "--http-port") o.httpPort = std::stoi(next());
    else if (s == "--http-host") o.httpHost = next();
    else if (s == "--no-http") o.noHttp = true;
    else if (s == "--api-token") o.apiToken = next();
    else if (s == "--no-log") o.noLog = true;
    else if (s == "--recover") o.recover = true;
    else if (s == "--autosave-seconds") o.autosaveSeconds = std::max(1.0, std::stod(next()));
    else if (s == "--crash-test") { o.crashTest = next(); if (o.crashAtFrame < 0) o.crashAtFrame = 60; }
    else if (s == "--crash-at-frame") o.crashAtFrame = std::stoi(next());
    else if (s == "--capture-screens") o.captureScreens = next();
    else if (s == "--output-preset") o.outputPreset = next();
    else if (s == "--output-editor") o.outputEditor = true;
    else if (s == "--fake-ltc") o.fakeLtc = next();
    else if (s == "--link") o.link = true;
    else if (s == "--artnet-discover") o.artnetDiscover = true;
    else if (s == "--control-size") {
      int w = 0, h = 0;
      if (std::sscanf(next().c_str(), "%dx%d", &w, &h) == 2 && w >= 640 && h >= 400) { o.controlW = w; o.controlH = h; }
    }
    else if (s == "--ltc-channel") o.ltcChannel = std::atoi(next().c_str());
    else if (s == "--audio-device") o.audioDevice = next();
    else if (!s.empty() && s[0] != '-') o.composition = s;
    else std::fprintf(stderr, "unknown argument: %s\n", s.c_str());
  }
  const fs::path exeDir = fs::absolute(argv[0]).parent_path();
  if (o.shaders.empty()) o.shaders = findDir(exeDir, "shaders");
  if (o.effects.empty()) o.effects = findDir(exeDir, "effects");
  if (o.media.empty()) o.media = findDir(exeDir, "media");
  if (o.graphs.empty()) o.graphs = findDir(exeDir, "graphs");
  ml::setModelDir(exeDir / "models");  // ONNX models for the Depth / Segment graph nodes
  if (o.plugins.empty()) o.plugins = exeDir / "plugins";
  return o;
}

std::vector<fs::path> listFiles(const fs::path& dir, ui::LibKind want) {
  std::vector<fs::path> out;
  std::error_code ec;
  for (auto& e : fs::recursive_directory_iterator(dir, ec))
    if (e.is_regular_file() && ui::classifyFile(e.path()) == want) out.push_back(e.path());
  std::sort(out.begin(), out.end());
  return out;
}

bool writePPM(const fs::path& path, const std::vector<unsigned char>& rgb, int w, int h) {
  std::ofstream f(path, std::ios::binary);
  if (!f) return false;
  f << "P6\n" << w << ' ' << h << "\n255\n";
  for (int y = h - 1; y >= 0; --y) f.write(reinterpret_cast<const char*>(&rgb[size_t(y) * w * 3]), w * 3);
  return true;
}

// Demo grid: bottom layer = opaque movies (+ beat-pulsed zoom), middle = ISF generators
// (Screen, opacity swelling over 4 beats), top = Hap Alpha movies; composition RGB split on bass.
core::Composition buildDemo(const Options& o) {
  core::Engine e(core::makeDefaultComposition(3, 6));
  std::vector<fs::path> opaque, alpha;
  for (auto& p : listFiles(o.media, ui::LibKind::Movie)) {
    media::HapInfo info;
    std::string err;
    if (media::probeHap(p, info, err))
      (info.kind == media::HapKind::DXT5 || info.kind == media::HapKind::YCoCgAlpha ? alpha : opaque).push_back(p);
    else std::fprintf(stderr, "[media] skip %s: %s\n", p.filename().string().c_str(), err.c_str());
  }
  const auto gens = listFiles(o.shaders, ui::LibKind::Generator);
  auto fill = [&](int layer, const std::vector<fs::path>& files, core::SourceKind kind) {
    for (int c = 0; c < 6 && !files.empty(); ++c)
      e.apply(core::cmd::AssignClip{layer, c, {kind, files[static_cast<size_t>(c) % files.size()]}, ""});
  };
  fill(0, opaque, core::SourceKind::Movie);
  fill(1, gens, core::SourceKind::Generator);
  fill(2, alpha, core::SourceKind::Movie);
  e.apply(core::cmd::SetLayerBlend{1, core::BlendMode::Screen});
  e.apply(core::cmd::SetLayerTransition{0, 0.5f});

  core::PhaseSource swell;
  swell.kind = core::PhaseKind::Bpm;
  swell.shape = core::Shape::Sine;
  swell.beats = 4;
  swell.from = 0.25f;
  swell.to = 0.85f;
  e.apply(core::cmd::SetPhase{e.composition().layers[1].opacity.id, swell});

  // Modulate a param of the most recently added effect on `target`.
  auto modulate = [&](const core::Target& target, const char* name, core::PhaseSource ph) {
    const auto* chain = e.effectsOf(target);
    if (!chain || chain->empty()) return;
    for (auto& p : chain->back().params)
      if (p.name == name) e.apply(core::cmd::SetPhase{p.id, ph});
  };
  const fs::path zoom = o.effects / "zoom.fs", rgb = o.effects / "rgb_split.fs";
  if (fs::exists(zoom) && e.apply(core::cmd::AddEffect{core::Target::ofLayer(0), zoom})) {
    core::PhaseSource pulse;
    pulse.kind = core::PhaseKind::Bpm;
    pulse.shape = core::Shape::Pulse;
    pulse.beats = 1;
    pulse.from = 1.0f;
    pulse.to = 1.25f;
    modulate(core::Target::ofLayer(0), "zoom", pulse);
  }
  if (fs::exists(rgb) && e.apply(core::cmd::AddEffect{core::Target::composition(), rgb})) {
    core::PhaseSource bass;
    bass.kind = core::PhaseKind::Audio;
    bass.band = core::AudioBand::Bass;
    bass.gain = 1.f;
    bass.threshold = 0.3f;
    bass.from = 0.f;
    bass.to = 0.04f;
    modulate(core::Target::composition(), "amount", bass);
  }
  std::printf("[demo] %zu opaque movies, %zu generators, %zu alpha movies\n", opaque.size(), gens.size(), alpha.size());
  return e.composition();
}

// Synthetic kick drum on every beat (60 Hz sine, fast decay) for testing without a microphone.
void fakeAudio(const core::Clock& clock, double now, float rate, std::vector<float>& out) {
  out.resize(audio::BandAnalyzer::kFftSize);
  constexpr double kTau = 6.283185307179586;
  for (size_t i = 0; i < out.size(); ++i) {
    const double t = now - static_cast<double>(out.size() - 1 - i) / rate;
    const double b = clock.beatsAt(t);
    const double env = std::exp(-(b - std::floor(b)) * 6.0);
    out[i] = static_cast<float>(0.9 * env * std::sin(kTau * 60.0 * t));
  }
}

// The same synthetic kick as a continuous stream: `count` samples from time t0.
void fakeAudioSpan(const core::Clock& clock, double t0, size_t count, float rate, std::vector<float>& out) {
  constexpr double kTau = 6.283185307179586;
  for (size_t i = 0; i < count; ++i) {
    const double t = t0 + static_cast<double>(i) / rate;
    const double b = clock.beatsAt(t);
    const double env = std::exp(-(b - std::floor(b)) * 6.0);
    out.push_back(static_cast<float>(0.9 * env * std::sin(kTau * 60.0 * t)));
  }
}

struct Output {
  GLFWwindow* window = nullptr;
  GLuint vao = 0;
  bool fullscreen = false;
  int wx = 120, wy = 120, ww = 960, wh = 540;
};

// Extra windows for screens 2..N (screen 1 uses the main output window).
struct ScreenWindow {
  GLFWwindow* window = nullptr;
  GLuint vao = 0;
  int monitor = -2;  // applied monitor; -2 = not applied yet
};

GLFWmonitor* monitorAt(int index) {
  int n = 0;
  GLFWmonitor** m = glfwGetMonitors(&n);
  return n ? m[std::clamp(index, 0, n - 1)] : nullptr;
}

void setOutputFullscreen(Output& o, bool on, int monitor) {
  if (on) {
    if (!o.fullscreen) { glfwGetWindowPos(o.window, &o.wx, &o.wy); glfwGetWindowSize(o.window, &o.ww, &o.wh); }
    GLFWmonitor* m = monitorAt(monitor);
    const GLFWvidmode* mode = glfwGetVideoMode(m);
    glfwSetWindowMonitor(o.window, m, 0, 0, mode->width, mode->height, mode->refreshRate);
    glfwShowWindow(o.window);
  } else if (o.fullscreen) {
    glfwSetWindowMonitor(o.window, nullptr, o.wx, o.wy, o.ww, o.wh, 0);
    glfwHideWindow(o.window);  // the output is shown in the Palantir window
  }
  o.fullscreen = on;
}

std::vector<fs::path> g_dropped;
double g_dropX = -1, g_dropY = -1;  // where (window coordinates)

fs::path configDir(const fs::path& exeDir) {
  if (const char* dir = std::getenv("PALANTIR_CONFIG_DIR"); dir && *dir) return fs::path(dir);  // e.g. for tests
  if (const char* appdata = std::getenv("APPDATA")) return fs::path(appdata) / "Palantir";
  return exeDir / "config";
}

int findPort(const std::vector<std::string>& names, const std::string& want) {
  if (want.empty()) return -1;
  for (size_t i = 0; i < names.size(); ++i)
    if (names[i].find(want) != std::string::npos) return static_cast<int>(i);
  return -1;
}

void applyOsc(control::UdpSocket& sock, ui::ControlState& cs) {
  sock.close();
  if (!cs.oscEnabled) { cs.oscStatus = "OSC off"; return; }
  std::string err;
  if (sock.bind(static_cast<uint16_t>(cs.oscInPort), err))
    cs.oscStatus = "listening on " + std::to_string(cs.oscInPort) + ", feedback to " + cs.oscOutHost + ":" +
                   std::to_string(cs.oscOutPort);
  else
    cs.oscStatus = err;
}

}  // namespace

int main(int argc, char** argv) {
  const Options opt = parseArgs(argc, argv);
  const fs::path cfg = configDir(fs::absolute(argv[0]).parent_path());

  // Log file (a copy of everything printed) and the crash-recovery session.
  sys::LogTee logTee;
  if (!opt.noLog) {
    std::string lerr;
    if (!logTee.start(cfg / "logs", 10, lerr)) std::fprintf(stderr, "[log] %s\n", lerr.c_str());
  }
  sys::Session session;
  std::optional<sys::Recovery> recovery = sys::findRecovery(cfg);
  {
    std::string serr;
    if (!session.begin(cfg, serr)) std::fprintf(stderr, "[recovery] %s\n", serr.c_str());
  }
  if (recovery)
    std::printf("[recovery] the last session ended unexpectedly; %s from %s: %s\n", recovery->crashSave ? "crash save" : "autosave",
                std::to_string(std::time(nullptr) - recovery->savedAt).append(" s ago").c_str(), recovery->file.string().c_str());

#ifdef _WIN32
  // The render thread goes first: decoders and other background work yield to it, so the
  // output keeps its frame rate when the machine is busy.
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
#endif
  glfwSetErrorCallback([](int code, const char* msg) { std::fprintf(stderr, "[glfw %d] %s\n", code, msg); });
  if (!glfwInit()) return 1;
  glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
  glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 1);
  glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
  glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GLFW_TRUE);

  GLFWwindow* control = glfwCreateWindow(opt.controlW, opt.controlH, "Palantir — Control", nullptr, nullptr);
  if (!control) { glfwTerminate(); return 1; }
  Output out;
  // The output shows in the Palantir window; this window (sharing its textures) only opens
  // when the output goes fullscreen on a monitor.
  glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
  out.window = glfwCreateWindow(out.ww, out.wh, "Palantir — Output", nullptr, control);
  glfwWindowHint(GLFW_VISIBLE, GLFW_TRUE);
  if (!out.window) { glfwTerminate(); return 1; }
  glfwSetWindowPos(out.window, out.wx, out.wy);

  glfwMakeContextCurrent(control);
  const char* missing = nullptr;
  if (!gl::load(reinterpret_cast<gl::ProcLoader>(glfwGetProcAddress), &missing)) {
    std::fprintf(stderr, "OpenGL function missing: %s\n", missing);
    return 1;
  }
  std::printf("[gl] %s | %s\n", reinterpret_cast<const char*>(gl::glGetString(GL_VERSION)),
              reinterpret_cast<const char*>(gl::glGetString(GL_RENDERER)));

  render::Compositor compositor;
  std::string err;
  if (!compositor.init(err)) { std::fprintf(stderr, "compositor: %s\n", err.c_str()); return 1; }

  // Output context: own VAO (VAOs aren't shared), vsync paces the app.
  glfwMakeContextCurrent(out.window);
  gl::glGenVertexArrays(1, &out.vao);
  glfwSwapInterval(1);
  glfwMakeContextCurrent(control);
  glfwSwapInterval(0);

  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  ImGui::GetIO().IniFilename = nullptr;
  {
    float sx = 1.f, sy = 1.f;
    glfwGetWindowContentScale(control, &sx, &sy);  // Windows display scaling (1 at 100 %)
    ui::applyTheme(16.f, std::max(1.f, sx));
  }
  ImGui_ImplGlfw_InitForOpenGL(control, true);
  ImGui_ImplOpenGL3_Init("#version 410 core");

  glfwSetDropCallback(control, [](GLFWwindow* w, int n, const char** paths) {
    for (int i = 0; i < n; ++i) g_dropped.emplace_back(reinterpret_cast<const char8_t*>(paths[i]));
    glfwGetCursorPos(w, &g_dropX, &g_dropY);
  });

  // Model (the demo is adopted as the starting point, so it carries no undo history).
  core::Engine engine(opt.empty || !opt.composition.empty() ? core::makeDefaultComposition(3, 6) : buildDemo(opt));
  engine.setTime(glfwGetTime());
  fs::path currentFile;
  uint64_t savedEdit = engine.editRevision();
  ui::AppState app;
  // Replaces the engine with a loaded composition (no undo history).
  auto adopt = [&](core::Composition comp, double bpm) {
    engine = core::Engine(std::move(comp));
    engine.setTime(glfwGetTime());
    engine.apply(core::cmd::SetBpm{bpm});
    compositor.collect(engine.composition());
    savedEdit = engine.editRevision();
  };
  auto openFile = [&](const fs::path& p) {
    core::CompositionFile f;
    std::vector<std::string> warnings;
    std::string ferr;
    if (!core::loadComposition(p, f, warnings, ferr)) { app.fileStatus = "open failed: " + ferr; std::fprintf(stderr, "[file] %s\n", ferr.c_str()); return false; }
    adopt(std::move(f.comp), f.bpm);
    currentFile = p;
    app.missingMedia = core::findMissingMedia(engine.composition());
    if (!app.missingMedia.empty()) app.showMissing = true;  // offer to relink right away
    app.fileStatus = warnings.empty() ? "opened " + p.filename().string()
                                      : "opened with " + std::to_string(warnings.size()) + " warning(s): " + warnings.front();
    for (auto& w : warnings) std::fprintf(stderr, "[file] warning: %s\n", w.c_str());
    std::printf("[file] opened %s\n", p.string().c_str());
    return true;
  };
  auto saveFile = [&](const fs::path& p) {
    core::CompositionFile f{engine.composition(), engine.clock().bpm()};
    std::string ferr;
    if (!core::saveComposition(f, p, ferr)) { app.fileStatus = "save failed: " + ferr; return false; }
    currentFile = p;
    savedEdit = engine.editRevision();
    app.fileStatus = "saved " + p.filename().string();
    std::printf("[file] saved %s\n", p.string().c_str());
    return true;
  };
  if (!opt.composition.empty()) openFile(opt.composition);
  if (opt.bpm > 0) engine.apply(core::cmd::SetBpm{opt.bpm});
  if (opt.outputPreset == "blend3") {
    core::OutputSetup preset = core::makeProjectorBlend(3, 0.2f, 1280, 720);
    core::Composition c = engine.composition();
    c.output = preset;
    adopt(std::move(c), engine.clock().bpm());
    engine.apply(core::cmd::SetOutput{preset});  // assigns ids
  }
  if (opt.triggerColumn > 0) engine.apply(core::cmd::TriggerColumn{opt.triggerColumn - 1});

  // Audio.
  audio::AudioInput audioIn;
  audio::BandAnalyzer analyzer;
  app.audioDevices = audio::AudioInput::devices();
  // The input and sound output chosen last time (audio.json), unless --audio-device says otherwise.
  std::string savedInput, savedSound;
  {
    std::ifstream f(cfg / "audio.json");
    if (f) {
      try {
        const auto j = nlohmann::json::parse(f);
        savedInput = j.value("input", "");
        savedSound = j.value("output", "");
        app.soundVolume = std::clamp(j.value("volume", 1.f), 0.f, 1.f);
        app.previewVolume = std::clamp(j.value("previewVolume", 1.f), 0.f, 1.f);
        app.previewAutoMute = j.value("previewAutoMute", true);
      } catch (...) {
        std::fprintf(stderr, "[audio] audio.json could not be read\n");
      }
    }
  }
  auto exactIndex = [](const std::vector<std::string>& names, const std::string& want) {
    for (size_t i = 0; i < names.size(); ++i) if (!want.empty() && names[i] == want) return static_cast<int>(i);
    return -1;
  };
  app.audioDevice = opt.audioDevice.empty() ? exactIndex(app.audioDevices, savedInput) : findPort(app.audioDevices, opt.audioDevice);
  auto saveAudioChoice = [&] {
    nlohmann::json j;
    j["input"] = app.audioDevice >= 0 && app.audioDevice < static_cast<int>(app.audioDevices.size()) ? app.audioDevices[static_cast<size_t>(app.audioDevice)] : "";
    j["output"] = app.soundDevice >= 0 && app.soundDevice < static_cast<int>(app.soundDevices.size()) ? app.soundDevices[static_cast<size_t>(app.soundDevice)] : "";
    j["volume"] = app.soundVolume;
    j["previewVolume"] = app.previewVolume;
    j["previewAutoMute"] = app.previewAutoMute;
    std::error_code ec;
    fs::create_directories(cfg, ec);
    std::ofstream(cfg / "audio.json") << j.dump(2);
  };
  // Sound out: movie clips' sound tracks.
  audio::AudioOutput soundOut;
  app.soundDevices = audio::AudioOutput::devices();
  app.soundDevice = exactIndex(app.soundDevices, savedSound);
  if (opt.soundVolume >= 0) app.soundVolume = std::clamp(opt.soundVolume, 0.f, 1.f);
  float savedVolume = app.soundVolume;
  if (opt.noSound) {
    app.soundStatus = "off (--no-sound)";
  } else if (std::string serr; soundOut.start(serr, app.soundDevice)) {
    app.soundStatus = soundOut.deviceName();
    std::printf("[sound] output: %s\n", soundOut.deviceName().c_str());
  } else {
    app.soundStatus = "no output: " + serr;
    std::fprintf(stderr, "[sound] %s\n", serr.c_str());
  }
  if (opt.fakeAudio) {
    app.audioStatus = "synthetic kick (--fake-audio)";
  } else if (opt.noAudio) {
    app.audioStatus = "off (--no-audio)";
  } else if (std::string aerr; audioIn.start(aerr, app.audioDevice)) {
    app.audioStatus = audioIn.deviceName();
    std::printf("[audio] input: %s @ %.0f Hz, %d channel(s)\n", audioIn.deviceName().c_str(), audioIn.sampleRate(), audioIn.channels());
  } else {
    app.audioStatus = "no input: " + aerr;
    std::fprintf(stderr, "[audio] %s\n", aerr.c_str());
  }

  // Camera modes chosen in earlier sessions (per device name).
  {
    std::ifstream f(cfg / "cameras.json");
    if (f) {
      try {
        const auto j = nlohmann::json::parse(f);
        for (auto& [dev, m] : j.items())
          video::setCameraMode(dev, {m.value("width", 0), m.value("height", 0), m.value("fps", 0.0)});
      } catch (...) {
        std::fprintf(stderr, "[camera] cameras.json could not be read\n");
      }
    }
  }
  auto saveCameraModes = [&] {
    nlohmann::json j = nlohmann::json::object();
    for (auto& [dev, m] : video::cameraModes()) j[dev] = {{"width", m.width}, {"height", m.height}, {"fps", m.fps}};
    std::ofstream(cfg / "cameras.json") << j.dump(2);
  };
  // Crash handler: dump + log + emergency save of the composition (best effort).
  sys::installCrashHandler({cfg / "crashes",
                            [&](const std::string&) {
                              if (!session.active()) return;
                              const fs::path p = session.crashSavePath();
                              std::string serr;
                              if (core::saveComposition({engine.composition(), engine.clock().bpm()}, p, serr))
                                std::fprintf(stderr, "[crash] composition saved for recovery: %s\n", p.string().c_str());
                              else
                                std::fprintf(stderr, "[crash] could not save the composition: %s\n", serr.c_str());
                            },
                            [&] { logTee.flushForCrash(); },
                            5});
  // Recovery offer from a session that ended unexpectedly.
  auto finishRecovery = [&](bool open) {
    if (!recovery) return;
    if (open && openFile(recovery->file)) {
      currentFile.clear();  // never save over the recovery file; Save asks where
      savedEdit = ~uint64_t(0);
      app.fileStatus = "recovered the composition from " + std::string(recovery->crashSave ? "the crash" : "the last autosave") +
                       (recovery->original.empty() ? "" : " (it was " + recovery->original.filename().string() + ")") + "; save it to keep it";
      std::printf("[recovery] opened %s\n", recovery->file.string().c_str());
    }
    sys::finishRecovery(*recovery);
    recovery.reset();
    app.recoveryText.clear();
  };
  if (recovery) {
    char when[64];
    std::tm tm{};
    localtime_s(&tm, &recovery->savedAt);
    std::strftime(when, sizeof when, "%H:%M:%S on %d %b", &tm);
    app.recoveryText = std::string("Palantir closed unexpectedly last time. ") +
                       (recovery->crashSave ? "The composition was saved when it crashed" : "The composition was last autosaved") + " at " + when +
                       (recovery->original.empty() ? "." : " (it was " + recovery->original.filename().string() + ").");
    if (opt.recover) finishRecovery(true);
  }
  double lastAutosave = glfwGetTime();
  uint64_t autosavedEdit = engine.editRevision();

  // Live control: mappings (autosaved), MIDI, OSC.
  control::Router router;
  {
    control::MappingSet saved;
    std::string merr;
    if (fs::exists(cfg / "mappings.json") && control::loadMappings(saved, cfg / "mappings.json", merr))
      router.setMappings(std::move(saved));
  }
  control::MidiIO midi;
  control::UdpSocket osc;
  ui::ControlState& cs = app.control;
  cs.router = &router;
  cs.presetDir = cfg / "controllers";
  cs.midiIns = midi.inputPorts();
  cs.midiOuts = midi.outputPorts();
  cs.midiIn = findPort(cs.midiIns, opt.midiIn);
  cs.midiOut = findPort(cs.midiOuts, opt.midiOut);
  cs.midiRequested = cs.midiIn >= 0 || cs.midiOut >= 0;
  cs.oscEnabled = !opt.noOsc;
  cs.oscInPort = opt.oscIn;
  std::snprintf(cs.oscOutHost, sizeof cs.oscOutHost, "%s", opt.oscOutHost.c_str());
  cs.oscOutPort = opt.oscOutPort;
  applyOsc(osc, cs);
  // OSCQuery: the OSC address space as JSON on TCP (same port number as OSC in), advertised over DNS-SD.
  api::HttpServer oscQueryServer;
  control::DnsSdAdvert oscAdvert;
  auto applyOscQuery = [&] {
    oscQueryServer.close();
    oscAdvert.stop();
    if (!cs.oscEnabled) return;
    std::string err;
    if (!oscQueryServer.listen("0.0.0.0", static_cast<uint16_t>(cs.oscInPort), err)) {
      cs.oscStatus += "; OSCQuery: " + err;
      return;
    }
    cs.oscStatus += "; OSCQuery on TCP " + std::to_string(cs.oscInPort);
    if (oscAdvert.start("Palantir", cs.oscInPort, cs.oscInPort, err)) cs.oscStatus += " (advertised)";
    else std::fprintf(stderr, "[osc] DNS-SD: %s\n", err.c_str());
  };
  applyOscQuery();
  std::printf("[midi] %zu input(s), %zu output(s)\n", cs.midiIns.size(), cs.midiOuts.size());
  for (auto& n : cs.midiIns) std::printf("[midi]   in:  %s\n", n.c_str());
  for (auto& n : cs.midiOuts) std::printf("[midi]   out: %s\n", n.c_str());
  std::printf("[osc] %s\n", cs.oscStatus.c_str());
  std::printf("[control] %zu mapping(s) loaded from %s\n", router.mappings().mappings.size(), (cfg / "mappings.json").string().c_str());

  ui::ControlPanel panel;
  app.openControlTab = opt.controlTab;
  app.showOutputEditor = opt.outputEditor;
  panel.setLibrary({opt.shaders, opt.effects, opt.graphs, opt.media, opt.plugins});  // shaders, effects, graphs, media, plugins
  if (!opt.preview.empty() && !panel.previewFile(opt.preview)) std::fprintf(stderr, "[preview] can't preview %s\n", opt.preview.string().c_str());
  auto graphEditor = std::make_unique<ui::GraphEditor>();
  app.graphDir = opt.graphs;
  if (!opt.editGraph.empty()) app.editGraph = opt.editGraph;
  graphEditor->setZoom(opt.graphZoom);

  // Recording and Spout.
  media::Recorder recorder;
  core::ModState modState;  // memory of Smooth / Envelope modifiers between frames
  video::SpoutSender spoutOut;
  app.spoutOut = opt.spoutOut;
  video::NdiSender ndiOut;
  {
    std::string why;
    app.ndiAvailable = video::ndiAvailable(&why);
    app.ndiStatus = why;
    app.ndiOut = opt.ndiOut && app.ndiAvailable;
    app.ndiFps = opt.ndiFps;
    if (!opt.ndiName.empty()) std::snprintf(app.ndiName, sizeof app.ndiName, "%s", opt.ndiName.c_str());
    std::printf("[ndi] %s\n", app.ndiAvailable ? "runtime loaded" : why.c_str());
  }
  double lastSpoutScan = -10;
  auto recordingsDir = [&]() {
    if (const char* home = std::getenv("USERPROFILE")) return fs::path(home) / "Videos" / "Palantir";
    return fs::absolute(argv[0]).parent_path() / "recordings";
  };
  int recAudioChannels = 1;     // fixed when a recording starts (the input may change meanwhile)
  uint64_t recAudioCursor = 0;  // audio input position the recording has read up to
  double recFakeAudioT = 0;     // --fake-audio: time the recording's synthetic sound has reached
  std::vector<float> recAudio;
  uint64_t ndiAudioCursor = 0;  // audio input position NDI has sent up to
  double ndiFakeT = 0;
  bool ndiAudioLive = false;
  std::vector<float> ndiAudioBuf;
  // `t0` is the frame's time: the recording's time zero for both picture and sound.
  auto startRecording = [&](const fs::path& p, double t0) {
    std::string rerr;
    if (recorder.start(p, engine.composition().width, engine.composition().height, 30, rerr, t0)) {
      // Sound: the audio input's channel mix (or the synthetic kick), from t0 on.
      if (opt.fakeAudio) {
        recorder.enableAudio(48000, 1);
        recFakeAudioT = t0;
      } else if (audioIn.running()) {
        recAudioChannels = audioIn.stereoChannels();  // stereo from a stereo input
        recorder.enableAudio(static_cast<int>(audioIn.sampleRate()), recAudioChannels);
        // The frame began a little before this call: rewind the audio by that much (the
        // input keeps ~0.3 s), so sound and picture share time zero.
        const uint64_t back = static_cast<uint64_t>(std::max(0.0, glfwGetTime() - t0) * audioIn.sampleRate());
        const uint64_t total = audioIn.totalSamples();
        recAudioCursor = total > back ? total - back : 0;
      }
      app.recordStatus = std::string(recorder.hasAudio() ? "recording (with sound) to " : "recording (no audio input) to ") + p.string();
      std::printf("[rec] recording to %s (%s)\n", p.string().c_str(), recorder.hasAudio() ? "with sound" : "video only");
    } else {
      app.recordStatus = rerr;
    }
  };
  bool startRecordingPending = !opt.record.empty();

  // Remote API (REST + WebSocket + web remote), polled on this thread.
  api::HttpServer http;
  if (!opt.noHttp) {
    std::string herr;
    std::string token = opt.apiToken;
    if (token.empty())
      if (const char* env = std::getenv("PALANTIR_API_TOKEN")) token = env;
    http.setAccessToken(token);
    if (http.listen(opt.httpHost, static_cast<uint16_t>(opt.httpPort), herr)) {
      cs.apiStatus = "API on http://" + opt.httpHost + ":" + std::to_string(opt.httpPort) + "/" + (token.empty() ? "" : " (token required)");
      std::printf("[api] listening on http://%s:%d/%s\n", opt.httpHost.c_str(), opt.httpPort, token.empty() ? "" : " (access token required)");
      if (token.empty() && opt.httpHost.rfind("127.", 0) != 0 && opt.httpHost != "localhost")
        std::printf("[api] warning: the API is open to the network without an access token; anyone who can reach this port can control Palantir. Use --api-token.\n");
    } else {
      cs.apiStatus = herr;
      std::fprintf(stderr, "[api] %s\n", herr.c_str());
    }
  } else {
    cs.apiStatus = "API off (--no-http)";
  }
  auto encode = [](const std::vector<unsigned char>& rgba, int w, int h, bool jpeg) {
    std::string out;
    auto sink = [](void* ctx, void* data, int size) { static_cast<std::string*>(ctx)->append(static_cast<const char*>(data), static_cast<size_t>(size)); };
    stbi_flip_vertically_on_write(1);  // GL readback is bottom-up
    if (jpeg) stbi_write_jpg_to_func(sink, &out, w, h, 4, rgba.data(), 85);
    else stbi_write_png_to_func(sink, &out, w, h, 4, rgba.data(), w * 4);
    return out;
  };
  api::ApiContext apiCtx;
  apiCtx.engine = &engine;
  apiCtx.apply = [&](const core::Command& c) { return engine.apply(c); };
  apiCtx.undo = [&] { return engine.undo(); };
  apiCtx.redo = [&] { return engine.redo(); };
  apiCtx.outputJpeg = [&](int maxWidth) -> std::string {
    std::vector<unsigned char> rgba;
    if (!compositor.readFinalRGBA(rgba)) return {};
    const int w = compositor.width(), h = compositor.height();
    const int ow = std::min(maxWidth, w), oh = std::max(1, h * ow / w);
    std::vector<unsigned char> small(static_cast<size_t>(ow) * oh * 4);
    for (int y = 0; y < oh; ++y)
      for (int x = 0; x < ow; ++x)
        std::memcpy(&small[(static_cast<size_t>(y) * ow + x) * 4], &rgba[(static_cast<size_t>(y * h / oh) * w + x * w / ow) * 4], 4);
    return encode(small, ow, oh, true);
  };
  apiCtx.thumbnailPng = [&](int layer, int column) -> std::string {
    const core::Clip* clip = engine.composition().clipAt(layer, column);
    std::vector<unsigned char> rgba;
    int w = 0, h = 0;
    if (!clip || !compositor.readThumbnailRGBA(*clip, rgba, w, h)) return {};
    return encode(rgba, w, h, false);
  };
  apiCtx.library = [&]() {
    std::vector<api::LibraryItem> items;
    auto add = [&](const fs::path& dir) {
      std::error_code ec;
      for (auto& e : fs::recursive_directory_iterator(dir, ec)) {
        if (!e.is_regular_file()) continue;
        const ui::LibKind k = ui::classifyFile(e.path());
        const char* kind = k == ui::LibKind::Movie ? "movie" : k == ui::LibKind::Generator ? "generator"
                         : k == ui::LibKind::Effect ? (e.path().extension() == ".dll" ? "ffgl" : "effect")
                         : k == ui::LibKind::Mixer ? "ffgl-mixer" : nullptr;
        const auto u8 = e.path().generic_u8string();
        if (kind) items.push_back({kind, e.path().filename().string(), std::string(reinterpret_cast<const char*>(u8.data()), u8.size())});
      }
    };
    for (auto& d : {opt.shaders, opt.effects, opt.graphs, opt.media, opt.plugins}) add(d);
    for (auto& s : app.spoutSenders) items.push_back({"spout", s, s});
    for (auto& s : app.ndiSources) items.push_back({"ndi", s, s});
    for (auto& s : app.cameras) items.push_back({"camera", s, s});
    return items;
  };
  apiCtx.openComposition = [&](const std::string& path, std::string& e) {
    const bool ok = openFile(fs::path(reinterpret_cast<const char8_t*>(path.c_str())));
    if (!ok) e = app.fileStatus;
    return ok;
  };
  apiCtx.saveComposition = [&](const std::string& path, std::string& e) {
    const fs::path p = path.empty() ? currentFile : fs::path(reinterpret_cast<const char8_t*>(path.c_str()));
    if (p.empty()) { e = "no current file: pass a path"; return false; }
    const bool ok = saveFile(p);
    if (!ok) e = app.fileStatus;
    return ok;
  };
  apiCtx.currentFile = [&]() { const auto u8 = currentFile.generic_u8string(); return std::string(reinterpret_cast<const char*>(u8.data()), u8.size()); };
  apiCtx.timecodeNow = [&]() { return cs.timecode; };
  apiCtx.timecodeFps = [&]() { return cs.timecodeFps; };
  sync::LinkSync linkSync(engine.clock().bpm());
  cs.link = opt.link;
  apiCtx.setLink = [&](bool on) { cs.link = on; };
  apiCtx.modContext = [&]() { return app.mod; };
  apiCtx.linkPeers = [&]() { return cs.link ? cs.linkPeers : -1; };
  apiCtx.webRoot = findDir(fs::absolute(argv[0]).parent_path(), "web");
  core::LtcDecoder ltc(48000.f);
  std::vector<float> ltcSamples;
  std::optional<core::Timecode> lastTc;
  double lastTcAt = -10, lastTcSeconds = -1;
  double fakeLtcStart = -1;  // engine time the fake LTC began
  std::optional<core::Timecode> fakeFrom = opt.fakeLtc.empty() ? std::nullopt : core::parseTimecode(opt.fakeLtc);
  if (fakeFrom) cs.readTimecode = true;
  cs.ltcChannel = opt.ltcChannel - 1;
  core::TimecodeClock tcClock;  // smooth timecode for clips that chase it
  core::MidiClockFollower midiClock;
  std::vector<std::pair<uint8_t, double>> midiRealtime;
  control::DmxSender dmx;
  double lastDmx = 0;
  control::ArtNetDiscovery artnet;
  app.artnetDiscover = opt.artnetDiscover;
  apiCtx.setArtnetDiscovery = [&](bool on) { app.artnetDiscover = on; if (on) app.artnetPollNow = true; };
  apiCtx.artnetNodes = [&]() { return artnet.nodes(); };
  apiCtx.artnetRunning = [&]() { return artnet.running(); };
  std::vector<ScreenWindow> screenWindows;
  int mainScreenMonitor = -2;
  uint64_t broadcastRevision = ~0ull;
  double lastBroadcast = 0;
  long long lastBeat = -1;
  {
    int n = 0;
    GLFWmonitor** mons = glfwGetMonitors(&n);
    for (int i = 0; i < n; ++i) app.monitorNames.push_back(std::to_string(i + 1) + ": " + glfwGetMonitorName(mons[i]));
    app.monitor = opt.outputMonitor >= 0 ? opt.outputMonitor : n - 1;
  }
  if (opt.fullscreen) { setOutputFullscreen(out, true, app.monitor); app.fullscreen = true; }

  uint64_t seenRevision = engine.revision();
  double fpsTimer = glfwGetTime(), fps = 0, lastNow = glfwGetTime();
  int fpsFrames = 0, frame = 0;
  double lastFrameAt = -1, worstFrameMs = 0;  // the longest gap between frames this second (hitches)
  std::vector<core::Command> commands;
  std::vector<float> samples, audioStereo;
  std::vector<control::Event> events;
  std::vector<control::MidiMessage> midiOut;
  std::vector<control::OscMessage> oscOut, oscIn;
  std::vector<uint8_t> packet(65536);
  double lastOscFeedback = 0;

  // Hitch log: a frame that takes much longer than a refresh is written to the log with where
  // its time went, so stutters can be traced (Help: the log folder).
  struct HitchMarks {
    const char* name[16];
    double at[16];
    int n = 0;
    void mark(const char* what) { if (n < 16) { name[n] = what; at[n++] = glfwGetTime(); } }
  } hm;
  while (!glfwWindowShouldClose(control) && !glfwWindowShouldClose(out.window)) {
    hm.n = 0;
    hm.mark("start");
    glfwPollEvents();
    hm.mark("events");
    const double now = glfwGetTime();
    engine.tick(now);

    // ---- audio analysis → modulation context ---------------------------------
    if (opt.fakeAudio) {
      fakeAudio(engine.clock(), now, 48000.f, samples);
      analyzer.process(samples.data(), samples.size(), 48000.f, now - lastNow);
    } else if (audioIn.running()) {
      audioIn.latest(audio::BandAnalyzer::kFftSize, samples);
      analyzer.process(samples.data(), samples.size(), audioIn.sampleRate(), now - lastNow);
    } else {
      analyzer.process(nullptr, 0, 0.f, now - lastNow);
    }
    lastNow = now;
    // The live input for ISF `audio` (waveform, 512 stereo frames) and `audioFFT` inputs.
    if (opt.fakeAudio) {
      audioStereo.assign(1024, 0.f);
      const size_t n = std::min<size_t>(512, samples.size());
      for (size_t i = 0; i < n; ++i) audioStereo[2 * i] = audioStereo[2 * i + 1] = samples[samples.size() - n + i];
    } else if (audioIn.running()) {
      audioIn.latestStereo(512, audioStereo);
    } else {
      audioStereo.assign(1024, 0.f);
    }
    compositor.setAudio(audioStereo, analyzer.bins());
    app.mod.time = now;
    app.mod.clock = now;           // stateful modifiers (Smooth, Envelope) run on this
    app.mod.state = &modState;
    app.mod.beats = engine.beats();
    app.mod.bands = analyzer.bands();
    app.spectrum = analyzer.spectrum();

    // ---- UI → commands → engine ------------------------------------------
    glfwMakeContextCurrent(control);
    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    ImGui::NewFrame();
    commands.clear();
    if (frame == opt.laterFrame && opt.laterColumn > 0) commands.push_back(core::cmd::TriggerColumn{opt.laterColumn - 1});

    // Controller input → router → commands.
    if (cs.midiRequested) {
      std::string merr;
      std::string status;
      if (!midi.openInput(cs.midiIn, merr)) status += "in: " + merr + " ";
      if (!midi.openOutput(cs.midiOut, merr)) status += "out: " + merr;
      cs.midiStatus = status.empty() ? "ok" : status;
      router.resetFeedback();
      cs.midiRequested = false;
    }
    if (cs.oscRequested) { applyOsc(osc, cs); applyOscQuery(); router.resetFeedback(); cs.oscRequested = false; }
    events.clear();
    midiRealtime.clear();
    midi.poll(events, &midiRealtime);
    for (auto& [b, t] : midiRealtime) {
      if (b == 0xF8) midiClock.pulse(t);
      else if (b == 0xFA) midiClock.start(t);
      else if (b == 0xFB) midiClock.cont(t);
      else if (b == 0xFC) midiClock.stop();
    }
    if (app.audioListRequested) {
      app.audioListRequested = false;
      const std::string cur = app.audioDevice >= 0 && app.audioDevice < static_cast<int>(app.audioDevices.size()) ? app.audioDevices[static_cast<size_t>(app.audioDevice)] : "";
      app.audioDevices = audio::AudioInput::devices();
      app.audioDevice = exactIndex(app.audioDevices, cur);
      const std::string curOut = app.soundDevice >= 0 && app.soundDevice < static_cast<int>(app.soundDevices.size()) ? app.soundDevices[static_cast<size_t>(app.soundDevice)] : "";
      app.soundDevices = audio::AudioOutput::devices();
      app.soundDevice = exactIndex(app.soundDevices, curOut);
    }
    if (app.audioRequested) {
      app.audioRequested = false;
      std::string aerr;
      if (audioIn.start(aerr, app.audioDevice)) app.audioStatus = audioIn.deviceName();
      else app.audioStatus = "no input: " + aerr;
      std::printf("[audio] input: %s\n", app.audioStatus.c_str());
      saveAudioChoice();
    }
    if (app.soundRequested) {
      app.soundRequested = false;
      std::string serr;
      if (soundOut.start(serr, app.soundDevice)) app.soundStatus = soundOut.deviceName();
      else app.soundStatus = "no output: " + serr;
      saveAudioChoice();
    }
    {
      static float savedPreviewVolume = app.previewVolume;
      static bool savedAutoMute = app.previewAutoMute;
      if ((app.soundVolume != savedVolume || app.previewVolume != savedPreviewVolume || app.previewAutoMute != savedAutoMute) &&
          !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        savedVolume = app.soundVolume;
        savedPreviewVolume = app.previewVolume;
        savedAutoMute = app.previewAutoMute;
        saveAudioChoice();
      }
    }
    // LTC timecode: decode the audio input (or a synthesized signal) and fire timecode cues.
    if (cs.readTimecode) {
      ltcSamples.clear();
      if (fakeFrom) {
        if (fakeLtcStart < 0) fakeLtcStart = now;
        // Generate exactly the audio between the last frame and now, as an interface would deliver it.
        static double generatedUntil = 0;
        const double target = now - fakeLtcStart;
        if (target > generatedUntil) {
          const int ltcFps = 25;
          const int startFrame = static_cast<int>(generatedUntil * ltcFps), endFrame = static_cast<int>(target * ltcFps);
          if (endFrame > startFrame) {
            const core::Timecode from = core::timecodeFromSeconds(fakeFrom->toSeconds(ltcFps) + static_cast<double>(startFrame) / ltcFps, ltcFps);
            ltcSamples = core::encodeLtc(from, endFrame - startFrame, ltcFps, 48000.f);
            generatedUntil = static_cast<double>(endFrame) / ltcFps;
          }
        }
      } else if (audioIn.running()) {
        audioIn.setStreamChannel(cs.ltcChannel);
        audioIn.readNew(ltcSamples);
      }
      const auto decoded = ltc.feed(ltcSamples.data(), ltcSamples.size());
      // Only the newest frame of a batch tells when "now" is; earlier ones arrived in the same buffer.
      if (!decoded.empty()) tcClock.frame(decoded.back(), ltc.detectedFps() ? ltc.detectedFps() : 30, now);
      for (const auto& tc : decoded) {
        lastTc = tc;
        lastTcAt = now;
        const int tcFps = ltc.detectedFps() ? ltc.detectedFps() : 30;
        const double sec = tc.toSeconds(tcFps);
        if (lastTcSeconds >= 0)
          for (int col : core::cuesBetween(engine.composition().timecodeCues, lastTcSeconds, sec, tcFps)) {
            commands.push_back(core::cmd::TriggerColumn{col});
            if (opt.frames > 0) std::printf("[timecode] cue at %s -> column %d\n", core::formatTimecode(tc).c_str(), col + 1);
          }
        lastTcSeconds = sec;
      }
      cs.timecode = lastTc && now - lastTcAt < 0.5 ? core::formatTimecode(*lastTc) : "";
      cs.timecodeFps = ltc.detectedFps();
      if (cs.timecode.empty()) lastTcSeconds = -1;  // after a dropout, do not fire cues for the gap
    }
    cs.audioChannels = audioIn.channels();
    compositor.setTimecode(cs.readTimecode ? tcClock.seconds(now) : std::nullopt, ltc.detectedFps());
    if (cs.followMidiClock) {
      if (midiClock.consumeStart()) commands.push_back(core::cmd::Resync{});
      if (midiClock.hasTempo()) {
        const double b = std::round(midiClock.bpm() * 10.0) / 10.0;  // 0.1 BPM steps avoid jitter churn
        if (std::abs(b - engine.clock().bpm()) >= 0.1) commands.push_back(core::cmd::SetBpm{b});
        char st[64];
        std::snprintf(st, sizeof st, "%.1f BPM %s", midiClock.bpm(), midiClock.running() ? "(running)" : "(stopped)");
        cs.midiClockStatus = st;
      } else {
        cs.midiClockStatus = "waiting for clock…";
      }
    }
    // Ableton Link: the session is the clock; local tempo edits go to the session.
    if (cs.link != linkSync.enabled()) linkSync.enable(cs.link);
    if (cs.link) {
      const auto st = linkSync.update(engine.clock().bpm());
      engine.apply(core::cmd::SyncClock{st.bpm, st.beats});  // now, so later tempo edits this frame win
      cs.linkPeers = linkSync.peers();
    }
    while (const size_t n = osc.receive(packet.data(), packet.size())) {
      oscIn.clear();
      if (!control::decodeOsc(packet.data(), n, oscIn)) continue;
      for (auto& m : oscIn) {
        control::Event e;
        e.kind = control::InputKind::Osc;
        e.address = m.address;
        e.args = m.args;
        e.value = m.value();
        events.push_back(std::move(e));
      }
    }
    if (!ImGui::GetIO().WantTextInput) {
      for (int k = ImGuiKey_Tab; k < ImGuiKey_GamepadStart; ++k) {
        const auto key = static_cast<ImGuiKey>(k);
        if (key >= ImGuiKey_LeftCtrl && key <= ImGuiKey_RightSuper) continue;  // modifiers
        const bool down = ImGui::IsKeyPressed(key, false), up = ImGui::IsKeyReleased(key);
        if (!down && !up) continue;
        control::Event e;
        e.kind = control::InputKind::Key;
        e.number = k;
        e.value = down ? 1.f : 0.f;
        events.push_back(e);
      }
    }
    for (auto& e : events) {
      const bool hit = router.handle(e, engine, commands);
      if (e.kind != control::InputKind::Key || hit) {
        char buf[160];
        if (e.kind == control::InputKind::Osc) std::snprintf(buf, sizeof buf, "OSC %s %.3f", e.address.c_str(), e.value);
        else std::snprintf(buf, sizeof buf, "%s %d ch%d = %.2f%s", e.kind == control::InputKind::MidiCC ? "CC" : e.kind == control::InputKind::MidiNote ? "Note" : "Key",
                           e.number, e.channel + 1, e.value, hit ? "" : "  (unmapped)");
        cs.lastInput = buf;
        if (opt.frames > 0) std::printf("[input] %s\n", buf);
      }
    }

    // Remote API: handlers apply commands to the engine directly (same thread).
    apiCtx.fps = fps;
    http.poll([&](const api::HttpRequest& r) { return api::handleRequest(r, apiCtx); }, "/api/v1/ws");
    oscQueryServer.poll([&](const api::HttpRequest& r) {
      if (r.method != "GET") return api::HttpResponse::error(405, "OSCQuery is read-only; send values over OSC");
      const auto q = control::oscQuery(engine, r.path, r.query, cs.oscInPort);
      return api::HttpResponse{q.status, "application/json", q.body, {}};
    }, "");
    for (auto& wm : http.takeWebSocketMessages()) http.send(wm.client, api::handleWebSocketRequest(wm.text, apiCtx));
    if (http.webSocketClients() > 0) {
      if (engine.revision() != broadcastRevision && now - lastBroadcast > 0.1) {
        http.broadcast("{\"type\":\"state\",\"revision\":" + std::to_string(engine.revision()) +
                       ",\"composition\":" + api::stateJson(engine, apiCtx.currentFile()) + "}");
        broadcastRevision = engine.revision();
        lastBroadcast = now;
      }
      const long long beat = static_cast<long long>(std::floor(engine.beats()));
      if (beat != lastBeat) {
        char msg[96];
        std::snprintf(msg, sizeof msg, "{\"type\":\"beat\",\"beat\":%lld,\"bpm\":%.2f}", beat, engine.clock().bpm());
        http.broadcast(msg);
        lastBeat = beat;
      }
    } else {
      broadcastRevision = ~0ull;  // send a full state to the next client
    }

    render::FrameTimer& timer = compositor.timer();
    timer.beginFrame();
    hm.mark("input, commands");
    timer.begin(render::FrameTimer::Ui);
    panel.draw(engine, compositor, app, fps, commands);
    if (!app.editGraph.empty()) {
      std::string gerr;
      if (!graphEditor->open(app.editGraph, gerr)) app.fileStatus = "Graph: " + gerr;
      app.editGraph.clear();
    }
    graphEditor->draw(app.mod, compositor.finalTexture());
    app.graphEditorFocused = graphEditor->focused();
    timer.end(render::FrameTimer::Ui);
    hm.mark("ui build");
    if (!g_dropped.empty()) { panel.onFilesDropped(g_dropped, engine.composition(), commands, static_cast<float>(g_dropX), static_cast<float>(g_dropY)); g_dropped.clear(); }
    for (auto& c : commands) {
      // Relinking also fixes pictures and sub-graphs inside node graphs (saved to their files).
      if (const auto* r = std::get_if<core::cmd::RelinkMedia>(&c)) {
        std::string gerr;
        if (const int n = core::relinkGraphFiles(engine.composition(), r->map, &gerr)) std::printf("[relink] %d reference(s) inside node graphs updated\n", n);
        if (!gerr.empty()) app.fileStatus = "relink: " + gerr;
      }
      engine.apply(c);
    }
    if (app.undoRequested) engine.undo();
    if (app.redoRequested) engine.redo();
    app.undoRequested = app.redoRequested = false;
    if (app.fileAction != ui::FileAction::None) {
      const ui::FileAction action = app.fileAction;
      app.fileAction = ui::FileAction::None;
      if (action == ui::FileAction::New) {
        adopt(core::makeDefaultComposition(3, 6), engine.clock().bpm());
        currentFile.clear();
        app.fileStatus = "new composition";
      } else if (action == ui::FileAction::Open) {
        if (auto p = ui::openFileDialog("Palantir composition", "palantir")) openFile(*p);
      } else if (action == ui::FileAction::Save && !currentFile.empty()) {
        saveFile(currentFile);
      } else {
        if (auto p = ui::saveFileDialog("Palantir composition", "palantir",
                                        currentFile.empty() ? fs::path("Untitled.palantir") : currentFile))
          saveFile(*p);
      }
      commands.clear();  // commands were addressed to the old composition
    }
    if (app.recordToggle) {
      app.recordToggle = false;
      if (recorder.recording()) {
        recorder.stop();
        app.recordStatus = "saved " + recorder.path().string() + " (" + std::to_string(recorder.framesWritten()) + " frames, " +
                           std::to_string(recorder.framesDropped()) + " dropped)";
        std::printf("[rec] %s\n", app.recordStatus.c_str());
      } else {
        char name[64];
        const std::time_t t = std::time(nullptr);
        std::tm lt{};
        localtime_s(&lt, &t);
        std::strftime(name, sizeof name, "palantir_%Y%m%d_%H%M%S.mov", &lt);
        startRecording(recordingsDir() / name, now);
      }
    }
    if (app.toggleRequested) {
      setOutputFullscreen(out, !app.fullscreen, app.monitor);
      app.fullscreen = out.fullscreen;
      app.toggleRequested = false;
      mainScreenMonitor = -2;  // a screen sent to a monitor takes the window again
    }
    if (engine.revision() != seenRevision) { compositor.collect(engine.composition()); seenRevision = engine.revision(); }
    if (router.consumeChanged()) {
      std::string serr;
      if (!control::saveMappings(router.mappings(), cfg / "mappings.json", serr)) std::fprintf(stderr, "[control] %s\n", serr.c_str());
    }
    midiOut.clear();
    router.midiFeedback(engine, midiOut);
    for (auto& m : midiOut) midi.send(m);
    if (cs.oscEnabled && now - lastOscFeedback > 1.0 / 30.0) {
      lastOscFeedback = now;
      oscOut.clear();
      router.oscFeedback(engine, oscOut);
      for (auto& m : oscOut) osc.sendTo(cs.oscOutHost, static_cast<uint16_t>(cs.oscOutPort), control::encodeOsc(m));
    }

    // ---- render ------------------------------------------------------------
    app.mod.beats = engine.beats();  // tempo may have changed this frame
    static double lastReloadCheck = 0;
    if (now - lastReloadCheck > 0.5) {
      compositor.reloadChangedShaders();
      // An edited graph may have gained or lost Param nodes: rebuild the params that use it.
      for (auto& g : compositor.takeReloadedGraphs()) engine.apply(core::cmd::RefreshSourceParams{g});
      lastReloadCheck = now;
    }
    hm.mark("app work");
    compositor.render(engine.composition(), now, app.mod);
    hm.mark("render");
    {
      // The output's clips, plus the preview's sound unless the output is playing sound
      // (then the preview stays muted by default, so the two never mix).
      std::vector<audio::Voice> voices = compositor.audioVoices();
      const bool outputSounding = std::any_of(voices.begin(), voices.end(), [](const audio::Voice& v) { return v.gain > 0.001f && v.speed > 0; });
      const audio::Voice* pv = compositor.previewVoice();
      app.previewHasSound = pv != nullptr;
      app.previewMutedByOutput = app.previewAutoMute && outputSounding;
      if (pv && !app.previewMutedByOutput && app.previewVolume > 0.f) {
        audio::Voice v = *pv;
        v.key ^= 0x5052455649455755ull;  // never the same play-through as an output clip
        v.gain *= app.previewVolume;
        voices.push_back(std::move(v));
      }
      soundOut.setVoices(voices);
    }
    soundOut.setMasterGain(app.soundVolume);  // the master fader is the picture's; sound has its own volume
    app.soundPeak = std::max(soundOut.takePeak(), app.soundPeak * 0.85f);
    // "Play once & clear" clips that reached their end clear their layer.
    for (uint64_t id : compositor.takeEndedLayers()) {
      const auto& layers = engine.composition().layers;
      for (size_t i = 0; i < layers.size(); ++i)
        if (layers[i].id == id && layers[i].activeColumn != -1) {
          engine.apply(core::cmd::ClearLayer{static_cast<int>(i)});
          if (opt.frames > 0) std::printf("[play] layer %zu: clip ended, layer cleared\n", i + 1);
        }
    }
    compositor.renderOutputs(engine.composition());
    hm.mark("outputs");

    // LED fixtures: sample the composition and send DMX at ~40 Hz.
    const auto& fixtures = engine.composition().output.fixtures;
    // Missing media: re-checked when the composition changes and every few seconds
    // (a drive plugged back in). When files come back, failed clips/effects load again.
    {
      // On another thread (it checks every file and reads node-graph files), with a copy of the composition.
      static uint64_t lastRev = ~0ull;
      static double lastCheck = -10;
      static std::future<std::vector<core::MissingFile>> missingJob;
      if (missingJob.valid() && missingJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        const size_t before = app.missingMedia.size();
        app.missingMedia = missingJob.get();
        if (app.missingMedia.size() < before) compositor.retryFailed();
      }
      if (!missingJob.valid() && (engine.editRevision() != lastRev || now - lastCheck > 3.0)) {
        missingJob = std::async(std::launch::async, [snapshot = engine.composition()] { return core::findMissingMedia(snapshot); });
        lastRev = engine.editRevision();
        lastCheck = now;
      }
    }
    // Art-Net discovery: started and stopped from the output editor (or the API).
    if (app.artnetDiscover && !artnet.running()) {
      std::string anErr;
      if (!artnet.start(anErr)) { app.artnetDiscover = false; app.artnetStatus = "Art-Net discovery: " + anErr; }
      else app.artnetStatus.clear();
    } else if (!app.artnetDiscover && artnet.running()) {
      artnet.stop();
    }
    if (app.artnetPollNow) { artnet.pollNow(); app.artnetPollNow = false; }
    artnet.update(now);
    app.artnetNodes = artnet.nodes();
    if (!fixtures.empty() && now - lastDmx >= 1.0 / 40.0) {
      lastDmx = now;
      std::vector<uint8_t> rgb;
      for (const auto& f : fixtures) {
        if (!f.enabled || core::fixturePixelCount(f) <= 0) continue;
        compositor.sampleFinal(core::fixturePoints(f), rgb);
        dmx.send(f, core::fixtureDmx(f, rgb));
      }
      app.dmxPackets = dmx.packetsSent();
    }

    if (startRecordingPending) { startRecording(opt.record, now); startRecordingPending = false; }
    if (recorder.wantsFrame(now)) {
      std::vector<unsigned char> rgba;
      if (compositor.readFinalRGBA(rgba)) recorder.push(std::move(rgba), now);
    }
    if (recorder.recording() && recorder.hasAudio()) {
      recAudio.clear();
      if (opt.fakeAudio) {
        // (Never negative: a negative double cast to size_t would ask for billions of samples.)
        const size_t n = now > recFakeAudioT ? static_cast<size_t>((now - recFakeAudioT) * 48000.0) : 0;
        fakeAudioSpan(engine.clock(), recFakeAudioT, n, 48000.f, recAudio);
        recFakeAudioT += static_cast<double>(n) / 48000.0;
      } else {
        if (recAudioChannels == 2) audioIn.readStereoSince(recAudioCursor, recAudio);
        else audioIn.readMixSince(recAudioCursor, recAudio);
      }
      recorder.pushAudio(recAudio.data(), recAudio.size());
    }
    app.recording = recorder.recording();
    app.recordSeconds = recorder.seconds();
    app.recordDropped = recorder.framesDropped();
    if (app.spoutOut) spoutOut.send(app.spoutName, compositor.finalTexture(), compositor.width(), compositor.height());
    else if (spoutOut.active()) spoutOut.release();
    if (app.ndiOut) {
      ndiOut.send(app.ndiName, compositor.finalTexture(), compositor.width(), compositor.height(), app.ndiFps);
      // Sound: what arrived from the audio input since the last frame (stereo), or the synthetic kick.
      const bool wantAudio = app.ndiAudio && ndiOut.active();
      if (!wantAudio || !ndiAudioLive) {  // (re)start: from now on, not from the start of the input
        ndiAudioCursor = audioIn.totalSamples();
        ndiFakeT = now;
        ndiAudioLive = wantAudio;
      } else if (opt.fakeAudio) {
        ndiAudioBuf.clear();
        const size_t n = now > ndiFakeT ? std::min<size_t>(static_cast<size_t>((now - ndiFakeT) * 48000.0), 48000) : 0;
        fakeAudioSpan(engine.clock(), ndiFakeT, n, 48000.f, ndiAudioBuf);
        ndiFakeT += static_cast<double>(n) / 48000.0;
        ndiOut.sendAudio(ndiAudioBuf.data(), ndiAudioBuf.size(), 1, 48000);
      } else if (audioIn.running()) {
        ndiAudioBuf.clear();
        audioIn.readStereoSince(ndiAudioCursor, ndiAudioBuf);
        ndiOut.sendAudio(ndiAudioBuf.data(), ndiAudioBuf.size() / 2, 2, static_cast<int>(audioIn.sampleRate()));
      }
      const int n = ndiOut.connections();
      app.ndiStatus = std::to_string(n) + (n == 1 ? " receiver" : " receivers");
    } else if (ndiOut.active()) {
      ndiOut.release();
      ndiAudioLive = false;
    }
    if (app.spoutRefresh || now - lastSpoutScan > 2.0) {
      const double t0 = glfwGetTime();
      app.spoutSenders = video::spoutSenders();
      const double t1 = glfwGetTime();
      if (app.ndiAvailable) app.ndiSources = video::ndiSources();
      const double t2 = glfwGetTime();
      // Cameras: rescanned in the background (plugging one in shows up within a few seconds).
      app.cameras = video::cameraDevices();
      const double t3 = glfwGetTime();
      video::refreshCameraDevices();
      const double t4 = glfwGetTime();
      if (std::getenv("PALANTIR_TIME_SCANS"))
        std::printf("[scan] spout %.2f ms, ndi %.2f ms, cameras %.2f ms, refresh %.2f ms\n", (t1 - t0) * 1e3, (t2 - t1) * 1e3,
                    (t3 - t2) * 1e3, (t4 - t3) * 1e3);
      lastSpoutScan = now;
      app.spoutRefresh = false;
    }
    app.dirty = engine.editRevision() != savedEdit;
    app.fileLabel = currentFile.empty() ? "Untitled" : currentFile.filename().string();

    const bool lastFrame = opt.frames > 0 && frame + 1 >= opt.frames;
    if (lastFrame && !opt.capture.empty()) {
      std::vector<unsigned char> rgb;
      const bool ok = compositor.readFinalPixels(rgb) &&
                      writePPM(opt.capture, rgb, compositor.width(), compositor.height());
      std::printf("[capture] %s %s\n", opt.capture.string().c_str(), ok ? "ok" : "FAILED");
    }
    if (lastFrame && !opt.captureScreens.empty()) {
      for (size_t i = 0; i < compositor.screenCount(); ++i) {
        std::vector<unsigned char> rgba;
        if (!compositor.readScreenRGBA(i, rgba)) continue;
        const int w = compositor.screenWidth(i), h = compositor.screenHeight(i);
        std::vector<unsigned char> rgb(static_cast<size_t>(w) * h * 3);
        for (size_t p = 0; p < static_cast<size_t>(w) * h; ++p) std::memcpy(&rgb[p * 3], &rgba[p * 4], 3);
        const fs::path file = opt.captureScreens.string() + "_" + std::to_string(i + 1) + ".ppm";
        std::printf("[capture-screen] %s %s\n", file.string().c_str(), writePPM(file, rgb, w, h) ? "ok" : "FAILED");
      }
    }
    if (lastFrame) {
      // Report every modulated parameter's live value: evidence for tests.
      std::printf("[mod] beat %.3f  bpm %.1f  bass %.2f\n", app.mod.beats, engine.clock().bpm(), app.mod.bands[0]);
      for (size_t li = 0; li < engine.composition().layers.size(); ++li) {
        const auto& l = engine.composition().layers[li];
        std::printf("[state] layer %zu: column %d  opacity %.3f  playhead %.2f s\n", li + 1, l.activeColumn + 1,
                    l.opacity.value[0], compositor.playhead(l.id));
      }
      std::printf("[state] sound out %s: %zu voice(s), level %.2f, volume %.2f%c", app.soundStatus.c_str(),
                  compositor.audioVoices().size(), app.soundPeak, app.soundVolume, 10);
      std::printf("[state] preview sound: %s, %s, volume %.2f\n", app.previewHasSound ? "has sound" : "no sound",
                  app.previewMutedByOutput ? "muted (output playing)" : "audible", app.previewVolume);
      if (cs.link) std::printf("[state] link: %d peer(s)  bpm %.2f  beat %.3f\n", cs.linkPeers, engine.clock().bpm(), engine.beats());
      if (app.ndiOut) std::printf("[state] ndi out \"%s\": %s\n", app.ndiName, app.ndiStatus.c_str());
      if (app.ndiAvailable) {
        std::printf("[state] ndi sources:");
        for (auto& s : app.ndiSources) std::printf(" [%s]", s.c_str());
        std::printf("\n");
      }
      if (cs.readTimecode) std::printf("[state] timecode %s (%d fps)\n", cs.timecode.empty() ? "none" : cs.timecode.c_str(), cs.timecodeFps);
      core::Composition snapshot = engine.composition();
      core::forEachParam(snapshot, [&](core::Param& p) {
        if (p.phase.kind != core::PhaseKind::Manual)
          std::printf("[mod]   %-8s %-9s -> %.4f\n", p.name.c_str(), core::phaseKindName(p.phase.kind),
                      core::evaluate1(p, app.mod));
      });
    }

    hm.mark("sharing, recording, scans");
    timer.begin(render::FrameTimer::Ui);
    ImGui::Render();
    int cw, ch;
    glfwGetFramebufferSize(control, &cw, &ch);
    gl::glBindFramebuffer(GL_FRAMEBUFFER, 0);
    gl::glViewport(0, 0, cw, ch);
    gl::glClearColor(0.08f, 0.08f, 0.09f, 1);
    gl::glClear(GL_COLOR_BUFFER_BIT);
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    if (lastFrame && !opt.captureUi.empty()) {
      std::vector<unsigned char> rgb(size_t(cw) * ch * 3);
      gl::glPixelStorei(GL_PACK_ALIGNMENT, 1);
      gl::glReadPixels(0, 0, cw, ch, GL_RGB, GL_UNSIGNED_BYTE, rgb.data());
      std::printf("[capture-ui] %s\n", writePPM(opt.captureUi, rgb, cw, ch) ? "ok" : "FAILED");
    }
    timer.end(render::FrameTimer::Ui);  // (before the swap: waiting for vsync is not work)
    {
      // Vsync paces the loop: the fullscreen output window when one is open, else this window.
      static int controlInterval = 0;
      const int want = glfwGetWindowAttrib(out.window, GLFW_VISIBLE) ? 0 : 1;
      if (want != controlInterval) { glfwSwapInterval(want); controlInterval = want; }
    }
    hm.mark("ui draw");
    glfwSwapBuffers(control);
    hm.mark("vsync");

    // ---- output windows ------------------------------------------------------
    // No screens: the output window shows the composition. With screens: window i shows screen i.
    timer.begin(render::FrameTimer::Present, false);  // other GL contexts: CPU time only
    const auto& screens = engine.composition().output.screens;
    const size_t extra = screens.size() > 1 ? screens.size() - 1 : 0;
    while (screenWindows.size() > extra) {
      glfwMakeContextCurrent(screenWindows.back().window);
      gl::glDeleteVertexArrays(1, &screenWindows.back().vao);
      glfwDestroyWindow(screenWindows.back().window);
      screenWindows.pop_back();
    }
    while (screenWindows.size() < extra) {
      ScreenWindow w;
      glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);  // shown once the screen is sent to a monitor
      w.window = glfwCreateWindow(960, 540, "Palantir — Output", nullptr, control);
      glfwWindowHint(GLFW_VISIBLE, GLFW_TRUE);
      if (!w.window) break;
      glfwSetWindowPos(w.window, 160 + 40 * static_cast<int>(screenWindows.size() + 1), 160 + 40 * static_cast<int>(screenWindows.size() + 1));
      glfwMakeContextCurrent(w.window);
      glfwSwapInterval(0);  // only the main output window paces the loop
      gl::glGenVertexArrays(1, &w.vao);
      screenWindows.push_back(w);
    }
    auto applyMonitor = [&](GLFWwindow* win, int& applied, int monitor) {
      if (applied == monitor) return;
      if (monitor >= 0) {
        GLFWmonitor* m = monitorAt(monitor);
        const GLFWvidmode* mode = glfwGetVideoMode(m);
        glfwSetWindowMonitor(win, m, 0, 0, mode->width, mode->height, mode->refreshRate);
        glfwShowWindow(win);
      } else {
        if (applied >= 0) glfwSetWindowMonitor(win, nullptr, 200, 200, 960, 540, 0);
        glfwHideWindow(win);  // shown in the Palantir window only
      }
      applied = monitor;
    };
    auto showOn = [&](GLFWwindow* win, GLuint vao, GLuint tex, int tw, int th) {
      if (!glfwGetWindowAttrib(win, GLFW_VISIBLE)) return;
      glfwMakeContextCurrent(win);
      int ow, oh;
      glfwGetFramebufferSize(win, &ow, &oh);
      if (ow > 0 && oh > 0) {
        gl::glBindFramebuffer(GL_FRAMEBUFFER, 0);
        gl::glViewport(0, 0, ow, oh);
        gl::glClearColor(0, 0, 0, 1);
        gl::glClear(GL_COLOR_BUFFER_BIT);
        if (tex) compositor.drawTexture(tex, vao, ow, oh, true, tw, th);
      }
      glfwSwapBuffers(win);
    };
    if (screens.empty()) {
      if (!out.fullscreen && mainScreenMonitor >= 0) applyMonitor(out.window, mainScreenMonitor, -1);
      showOn(out.window, out.vao, compositor.finalTexture(), compositor.width(), compositor.height());
    } else {
      if (!out.fullscreen) applyMonitor(out.window, mainScreenMonitor, screens[0].monitor);
      glfwSetWindowTitle(out.window, ("Palantir — " + screens[0].name).c_str());
      showOn(out.window, out.vao, compositor.screenTexture(0), compositor.screenWidth(0), compositor.screenHeight(0));
      for (size_t i = 0; i < screenWindows.size(); ++i) {
        applyMonitor(screenWindows[i].window, screenWindows[i].monitor, screens[i + 1].monitor);
        glfwSetWindowTitle(screenWindows[i].window, ("Palantir — " + screens[i + 1].name).c_str());
        showOn(screenWindows[i].window, screenWindows[i].vao, compositor.screenTexture(i + 1),
               compositor.screenWidth(i + 1), compositor.screenHeight(i + 1));
      }
    }
    glfwMakeContextCurrent(control);
    timer.end(render::FrameTimer::Present, false);
    hm.mark("output windows");
    if (frame > 60 && hm.n > 1) {
      const double total = (hm.at[hm.n - 1] - hm.at[0]) * 1000.0;
      if (total > 25.0) {
        std::string line = "[hitch] " + std::to_string(static_cast<int>(total)) + " ms:";
        for (int i = 1; i < hm.n; ++i) {
          const double ms = (hm.at[i] - hm.at[i - 1]) * 1000.0;
          if (ms >= 1.0) { char b[64]; std::snprintf(b, sizeof b, " %s %.1f", hm.name[i], ms); line += b; }
        }
        std::printf("%s\n", line.c_str());
      }
    }

    ++fpsFrames;
    {
      const double t = glfwGetTime();
      if (lastFrameAt >= 0) worstFrameMs = std::max(worstFrameMs, (t - lastFrameAt) * 1000.0);
      lastFrameAt = t;
    }
    if (now - fpsTimer >= 1.0) {
      fps = fpsFrames / (now - fpsTimer);
      // Where the time goes (per stage, CPU / GPU ms per frame) and whether movies keep up.
      {
        const auto dec = media::HapPlayer::takeDecodeStats();
        const auto vdec = media::VideoFilePlayer::takeDecodeStats();
        const auto mv = compositor.takeMovieStats();
        const uint64_t drawn = mv.onTime + mv.late;
        const double latePct = drawn ? 100.0 * static_cast<double>(mv.late) / static_cast<double>(drawn) : 0.0;
        char line[160];
        std::string report;
        std::snprintf(line, sizeof line, "Frame %.2f ms (%.0f fps), worst %.1f ms\n\nStage            CPU ms   GPU ms\n", timer.frameMs(), fps,
                      worstFrameMs);
        report += line;
        for (auto& row : timer.report()) {
          std::snprintf(line, sizeof line, "%-15s %7.2f  %7.2f\n", row.name, row.cpuMs, row.gpuMs);
          report += line;
        }
        std::snprintf(line, sizeof line, "\nHap: %llu frames decoded/s (read %.2f + decode %.2f ms each)\n",
                      static_cast<unsigned long long>(dec.frames), dec.readMs, dec.decodeMs);
        report += line;
        std::snprintf(line, sizeof line, "Video files: %llu frames decoded/s (%.2f ms each)\n%.0f%% of movie frames shown late",
                      static_cast<unsigned long long>(vdec.frames), vdec.ms, latePct);
        report += line;
        app.perfReport = report;
        if (opt.frames > 0) {
          std::printf("[fps] %.1f\n", fps);
          std::printf("[perf] frame %.2f ms, worst %.1f ms |", timer.frameMs(), worstFrameMs);
          for (auto& row : timer.report()) std::printf(" %s %.2f/%.2f", row.name, row.cpuMs, row.gpuMs);
          std::printf(" | video: %llu decoded/s, %.2f ms each | hap: %llu decoded/s, read %.2f ms, decode %.2f ms, %llu/%llu drawn late (%.0f%%)\n",
                      static_cast<unsigned long long>(vdec.frames), vdec.ms,
                      static_cast<unsigned long long>(dec.frames), dec.readMs, dec.decodeMs,
                      static_cast<unsigned long long>(mv.late), static_cast<unsigned long long>(drawn), latePct);
        }
      }
      fpsTimer = now;
      fpsFrames = 0;
      worstFrameMs = 0;
    }
    // Autosave for crash recovery: only when something was edited since the last one.
    session.setOpenFile(currentFile);
    if (now - lastAutosave >= opt.autosaveSeconds) {
      lastAutosave = now;
      if (engine.editRevision() != autosavedEdit && session.active()) {
        std::string aerr;
        if (core::saveComposition({engine.composition(), engine.clock().bpm()}, session.autosavePath(), aerr)) {
          autosavedEdit = engine.editRevision();
          if (opt.frames > 0) std::printf("[recovery] autosaved\n");
        } else {
          std::fprintf(stderr, "[recovery] autosave failed: %s\n", aerr.c_str());
        }
      }
    }
    if (app.cameraModesChanged) { saveCameraModes(); app.cameraModesChanged = false; }
    if (app.recoveryAction != 0) { finishRecovery(app.recoveryAction == 1); app.recoveryAction = 0; }
    if (opt.crashAtFrame >= 0 && frame >= opt.crashAtFrame) sys::crashForTest(opt.crashTest);

    ++frame;
    if (lastFrame) break;
  }

  audioIn.stop();
  if (recorder.recording()) {
    recorder.stop();
    std::printf("[rec] saved %s (%llu frames, %llu dropped)\n", recorder.path().string().c_str(),
                static_cast<unsigned long long>(recorder.framesWritten()), static_cast<unsigned long long>(recorder.framesDropped()));
  }
  spoutOut.release();
  ndiOut.release();
  for (auto& w : screenWindows) {
    glfwMakeContextCurrent(w.window);
    gl::glDeleteVertexArrays(1, &w.vao);
    glfwDestroyWindow(w.window);
  }
  glfwMakeContextCurrent(out.window);
  gl::glDeleteVertexArrays(1, &out.vao);
  glfwMakeContextCurrent(control);
  ImGui_ImplOpenGL3_Shutdown();
  ImGui_ImplGlfw_Shutdown();
  ImGui::DestroyContext();
  graphEditor.reset();  // GL objects: before the context goes
  compositor.shutdown();
  glfwDestroyWindow(out.window);
  glfwDestroyWindow(control);
  glfwTerminate();
  session.end();  // a clean exit: nothing to recover next time
  std::printf("[app] clean exit\n");
  logTee.stop();
  return 0;
}
