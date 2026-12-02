#include "ui/control_panel.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <chrono>
#include <future>
#include <thread>

#include <imgui.h>

#include "control/mapping.h"
#include "core/expr.h"
#include "core/ffgl_meta.h"
#include "core/isf_meta.h"
#include "core/graph.h"
#include "core/sources.h"
#include "ui/file_dialog.h"
#include "ui/graph_editor.h"
#include "video/camera_io.h"
#include "core/paths.h"
#include "media/video_file.h"
#include "core/library.h"
#include "core/media_relink.h"
#include <set>

namespace palantir::ui {

using namespace palantir::core;
using namespace palantir::core::cmd;

namespace {

constexpr float kCellW = 144, kCellH = 81;  // 16:9 thumbnails
constexpr float kLayerPanelW = 220;
constexpr const char* kCellPayload = "PLT_CELL";
constexpr const char* kFilePayload = "PLT_FILE";
constexpr const char* kSpoutPayload = "PLT_SPOUT";
constexpr const char* kNdiPayload = "PLT_NDI";
constexpr const char* kCameraPayload = "PLT_CAM";

struct CellRef { int layer, column; };

ImTextureID texId(GLuint t) { return static_cast<ImTextureID>(static_cast<intptr_t>(t)); }
int imId(uint64_t id) { return static_cast<int>(id & 0x7fffffff); }

std::string lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

struct BeatDiv { float beats; const char* label; };
constexpr BeatDiv kBeatDivs[] = {{0.25f, "1/4 beat"}, {0.5f, "1/2 beat"}, {1.f, "1 beat"}, {2.f, "2 beats"},
                                 {4.f, "1 bar"},      {8.f, "2 bars"},    {16.f, "4 bars"}};

const char* beatLabel(float beats) {
  for (auto& d : kBeatDivs) if (std::abs(d.beats - beats) < 1e-4f) return d.label;
  return "custom";
}

SetParam setParam1(uint64_t id, float v) { return SetParam{id, {v, 0, 0, 0}}; }

}  // namespace

// ---- library ---------------------------------------------------------------------

LibKind classifyFile(const std::filesystem::path& p) {
  const auto ext = lower(p.extension().string());
  if (media::isVideoFileExtension(p)) return LibKind::Movie;  // Hap .mov, or video Windows can decode
  if (ext == ".dll") {  // FFGL plugin
    FfglInfo info;
    std::string err;
    if (!queryFfgl(p, info, err)) return LibKind::Unsupported;
    return info.type == ffgl::FF_EFFECT ? LibKind::Effect : info.type == ffgl::FF_SOURCE ? LibKind::Generator
           : info.type == ffgl::FF_MIXER ? LibKind::Mixer : LibKind::Unsupported;
  }
  if (ext == ".pgraph") {
    core::graph::Graph g;
    std::string err;
    if (!core::graph::loadGraph(p, g, err)) return LibKind::Generator;  // let the renderer report the error
    return g.isEffect() ? LibKind::Effect : LibKind::Generator;
  }
  if (ext == ".fs" || ext == ".isf") {
    IsfMeta meta;
    std::string err;
    if (!parseIsf(p, meta, err)) return LibKind::Generator;  // let the renderer report the error
    return meta.isEffect ? LibKind::Effect : LibKind::Generator;
  }
  return LibKind::Unsupported;
}

void ControlPanel::setLibrary(LibraryDirs dirs) {
  libDirs_ = std::move(dirs);
  dirs_.clear();
  for (auto* d : {&libDirs_.shaders, &libDirs_.effects, &libDirs_.graphs, &libDirs_.media, &libDirs_.plugins})
    if (!d->empty() && std::find(dirs_.begin(), dirs_.end(), *d) == dirs_.end()) dirs_.push_back(*d);
  rescan();
  libSignature_ = 0;
  libraryChangedOnDisk();  // take the current state as the baseline
}

namespace {
// A fingerprint of the library folders: every file's name, size and time, and every folder.
uint64_t librarySignature(const std::vector<std::filesystem::path>& dirs) {
  uint64_t h = 1469598103934665603ull;  // FNV-1a
  auto mix = [&](uint64_t v) { h = (h ^ v) * 1099511628211ull; };
  for (auto& d : dirs) {
    std::error_code ec;
    for (auto it = std::filesystem::recursive_directory_iterator(d, ec); !ec && it != std::filesystem::recursive_directory_iterator();
         it.increment(ec)) {
      mix(std::hash<std::wstring>{}(it->path().native()));
      if (!it->is_regular_file(ec)) continue;
      mix(static_cast<uint64_t>(it->file_size(ec)));
      mix(static_cast<uint64_t>(it->last_write_time(ec).time_since_epoch().count()));
    }
  }
  return h;
}
}  // namespace

bool ControlPanel::libraryChangedOnDisk() {
  const uint64_t h = librarySignature(dirs_);
  const bool changed = libSignature_ != 0 && h != libSignature_;
  libSignature_ = h;
  return changed;
}

void ControlPanel::pollLibraryOnDisk() {
  // The folder walk runs on another thread: a big library must not hold up the frame.
  if (libScan_.valid() && libScan_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
    const uint64_t h = libScan_.get();
    if (libSignature_ != 0 && h != libSignature_) rescan();
    libSignature_ = h;
  }
  if (!libScan_.valid() && ImGui::GetTime() >= nextLibCheck_) {
    nextLibCheck_ = ImGui::GetTime() + 2.0;
    libScan_ = std::async(std::launch::async, [dirs = dirs_] { return librarySignature(dirs); });
  }
}

struct ControlPanel::ImportJob {
  std::mutex m;
  std::vector<std::string> messages;
  bool finished = false;
};

int ControlPanel::importFiles(const std::vector<std::filesystem::path>& files) {
  namespace fs = std::filesystem;
  std::vector<std::pair<fs::path, fs::path>> jobs;  // source, folder
  std::vector<std::string> refused;
  for (auto& f : files) {
    const LibKind k = classifyFile(f);
    const std::string ext = lower(f.extension().string());
    fs::path dir;
    if (k == LibKind::Movie) dir = libDirs_.media;
    else if (ext == ".dll" && k != LibKind::Unsupported) dir = libDirs_.plugins;
    else if (ext == ".pgraph") dir = libDirs_.graphs;
    else if (k == LibKind::Effect) dir = libDirs_.effects;
    else if (k == LibKind::Generator) dir = libDirs_.shaders;
    if (dir.empty()) { refused.push_back(f.filename().string()); continue; }
    jobs.emplace_back(f, dir);
  }
  if (!import_) import_ = std::make_shared<ImportJob>();
  if (!refused.empty()) {
    std::lock_guard lk(import_->m);
    std::string msg = "Not added (not a video, ISF shader, node graph or FFGL plugin):";
    for (auto& r : refused) msg += " " + r;
    import_->messages.push_back(msg);
  }
  if (jobs.empty()) return 0;
  // Copy in the background: videos can be large. Each file is copied under a temporary
  // name and renamed when complete, so a half-copied file never shows in the library.
  std::thread([job = import_, jobs] {
    int added = 0;
    std::string last;
    for (auto& [src, dir] : jobs) {
      bool copied = false;
      core::importIntoFolder(src, dir, last, &copied);
      added += copied;
    }
    std::lock_guard lk(job->m);
    job->messages.push_back(added > 1 ? "Added " + std::to_string(added) + " files to the library" : last);
    job->finished = true;
  }).detach();
  return static_cast<int>(jobs.size());
}

std::vector<std::string> ControlPanel::pollImports() {
  std::vector<std::string> msgs;
  if (!import_) return msgs;
  bool finished = false;
  {
    std::lock_guard lk(import_->m);
    msgs.swap(import_->messages);
    finished = import_->finished;
    import_->finished = false;
  }
  if (finished) { rescan(); libraryChangedOnDisk(); }
  return msgs;
}

void ControlPanel::rescan() {
  entries_.clear();
  folders_.clear();
  for (auto& d : dirs_) {
    std::error_code ec;
    for (auto& e : std::filesystem::recursive_directory_iterator(d, ec)) {
      if (e.is_directory()) {
        folders_.emplace_back(d, e.path().lexically_relative(d).generic_string());
        continue;
      }
      if (!e.is_regular_file()) continue;
      const LibKind k = classifyFile(e.path());
      if (k == LibKind::Unsupported) continue;
      // Files in subfolders show their folder ("test/clip.mp4"), so same-named files stay apart.
      const auto rel = e.path().lexically_relative(d);
      entries_.push_back({e.path(), k, rel.empty() ? e.path().filename().string() : rel.generic_string(), d});
    }
  }
  std::sort(entries_.begin(), entries_.end(), [](auto& a, auto& b) {
    return a.kind != b.kind ? a.kind < b.kind : a.label < b.label;
  });
}

void ControlPanel::onFilesDropped(const std::vector<std::filesystem::path>& files, const Composition& comp,
                                  std::vector<Command>& out, float x, float y) {
  if (x >= libRect_[0] && x < libRect_[2] && y >= libRect_[1] && y < libRect_[3]) {  // onto the library
    importFiles(files);
    return;
  }
  int layer = hoveredLayer_, column = hoveredColumn_;
  if (layer < 0 || column < 0) { layer = 0; column = 0; }
  for (auto& f : files) {
    const LibKind k = classifyFile(f);
    if (k == LibKind::Effect) {
      out.push_back(AddEffect{comp.clipAt(layer, column) ? Target::ofClip(layer, column) : Target::ofLayer(layer), f});
      continue;
    }
    if (k != LibKind::Generator && k != LibKind::Movie) continue;
    if (column >= static_cast<int>(comp.columns.size())) out.push_back(AddColumn{});
    out.push_back(AssignClip{layer, column, {k == LibKind::Movie ? SourceKind::Movie : SourceKind::Generator, f}, ""});
    ++column;
  }
}

// ---- parameter row -----------------------------------------------------------------

void drawParam(const Param& p, const ModContext& mod, std::vector<Command>& out) {
  ImGui::PushID(imId(p.id));
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted(p.label.c_str());
  ImGui::SameLine(120);

  const bool modulated = p.animatable() && p.phase.kind != PhaseKind::Manual;
  if (p.animatable()) {
    ImGui::SetNextItemWidth(84);
    char srcLabel[48];
    if (p.modifiers.empty()) std::snprintf(srcLabel, sizeof srcLabel, "%s", phaseKindName(p.phase.kind));
    else std::snprintf(srcLabel, sizeof srcLabel, "%s +%d", phaseKindName(p.phase.kind), static_cast<int>(p.modifiers.size()));
    if (ImGui::BeginCombo("##src", srcLabel)) {
      for (PhaseKind k : {PhaseKind::Manual, PhaseKind::Timeline, PhaseKind::Bpm, PhaseKind::Audio}) {
        if (ImGui::Selectable(phaseKindName(k), k == p.phase.kind) && k != p.phase.kind) {
          PhaseSource ph = p.phase;
          ph.kind = k;
          if (k == PhaseKind::Audio) ph.shape = Shape::Sine;
          if (p.isVector() && p.phase.kind == PhaseKind::Manual) {
            // Start from the current value towards a clearly different one (inverted colour,
            // mirrored point); both can be changed on the next line.
            for (size_t i = 0; i < 4; ++i) ph.fromV[i] = p.value[i];
            if (p.type == ParamType::Color) ph.toV = {1.f - p.value[0], 1.f - p.value[1], 1.f - p.value[2], p.value[3]};
            else ph.toV = {p.min + p.max - p.value[0], p.min + p.max - p.value[1], 0.f, 0.f};
          }
          out.push_back(SetPhase{p.id, ph});
        }
      }
      ImGui::Separator();
      if (p.modifiers.size() < kMaxModifiers && ImGui::BeginMenu("Add modifier")) {
        for (int k = 0; k < static_cast<int>(ModifierKind::Count); ++k)
          if (ImGui::MenuItem(modifierName(static_cast<ModifierKind>(k)))) {
            auto mods = p.modifiers;
            mods.push_back(makeModifier(static_cast<ModifierKind>(k)));
            out.push_back(SetModifiers{p.id, mods});
          }
        ImGui::EndMenu();
      }
      ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered())
      ImGui::SetTooltip("What drives this parameter, and modifiers that shape it\n(smooth, envelope, LFO, curve, steps, invert, jitter)");
    ImGui::SameLine();
  }

  ImGui::SetNextItemWidth(-1);
  const float lo = std::min(p.min, p.max), hi = std::max(p.min, p.max);
  float live[4];
  evaluate(p, mod, live);
  switch (p.type) {
    case ParamType::Float:
    case ParamType::Int:
      if (modulated) {
        const float frac = hi > lo ? (live[0] - lo) / (hi - lo) : 0.f;
        char buf[32];
        std::snprintf(buf, sizeof buf, p.type == ParamType::Int ? "%.0f" : "%.3f", live[0]);
        ImGui::ProgressBar(frac, ImVec2(-1, 0), buf);
      } else if (p.type == ParamType::Int) {
        int v = static_cast<int>(p.value[0]);
        if (ImGui::SliderInt("##v", &v, static_cast<int>(lo), static_cast<int>(hi))) out.push_back(setParam1(p.id, float(v)));
      } else {
        float v = p.value[0];
        if (ImGui::SliderFloat("##v", &v, lo, hi, "%.3f")) out.push_back(setParam1(p.id, v));
      }
      break;
    case ParamType::Bool:
      if (modulated) {
        ImGui::TextUnformatted(live[0] >= 0.5f ? "ON" : "off");
      } else {
        bool b = p.value[0] >= 0.5f;
        if (ImGui::Checkbox("##v", &b)) out.push_back(setParam1(p.id, b ? 1.f : 0.f));
      }
      break;
    case ParamType::Color: {
      if (modulated) {  // the live colour, and its numbers
        ImGui::ColorButton("##live", ImVec4(live[0], live[1], live[2], live[3]), ImGuiColorEditFlags_AlphaPreviewHalf);
        ImGui::SameLine();
        ImGui::TextDisabled("%.2f %.2f %.2f %.2f", live[0], live[1], live[2], live[3]);
        break;
      }
      float c[4] = {p.value[0], p.value[1], p.value[2], p.value[3]};
      if (ImGui::ColorEdit4("##v", c, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_AlphaBar))
        out.push_back(SetParam{p.id, {c[0], c[1], c[2], c[3]}});
      break;
    }
    case ParamType::Point2D: {
      if (modulated) {
        ImGui::TextDisabled("x %.3f   y %.3f", live[0], live[1]);
        break;
      }
      float v[2] = {p.value[0], p.value[1]};
      const float pl = lo < hi ? lo : 0.f, ph = lo < hi ? hi : 1.f;
      if (ImGui::SliderFloat2("##v", v, pl, ph, "%.2f")) out.push_back(SetParam{p.id, {v[0], v[1], 0, 0}});
      break;
    }
  }

  // Modulation settings on a second, indented line.
  if (modulated) {
    PhaseSource ph = p.phase;
    bool changed = false;
    ImGui::Indent(120);
    if (ph.kind == PhaseKind::Timeline || ph.kind == PhaseKind::Bpm) {
      ImGui::SetNextItemWidth(96);
      if (ImGui::BeginCombo("##shape", shapeName(ph.shape))) {
        for (int s = 0; s < static_cast<int>(Shape::Count); ++s)
          if (ImGui::Selectable(shapeName(static_cast<Shape>(s)), s == static_cast<int>(ph.shape))) {
            ph.shape = static_cast<Shape>(s);
            changed = true;
          }
        ImGui::EndCombo();
      }
      ImGui::SameLine();
      ImGui::SetNextItemWidth(90);
      if (ph.kind == PhaseKind::Timeline) {
        changed |= ImGui::DragFloat("##sec", &ph.seconds, 0.05f, 0.05f, 120.f, "%.2f s");
      } else if (ImGui::BeginCombo("##beats", beatLabel(ph.beats))) {
        for (auto& d : kBeatDivs)
          if (ImGui::Selectable(d.label, std::abs(d.beats - ph.beats) < 1e-4f)) { ph.beats = d.beats; changed = true; }
        ImGui::EndCombo();
      }
      ImGui::SameLine();
      changed |= ImGui::Checkbox("restart##clipt", &ph.clipTime);
      if (ImGui::IsItemHovered())
        ImGui::SetTooltip("For a clip's parameters and effects: start from the beginning each time the clip is fired,\ninstead of running on the global clock");
    } else if (ph.kind == PhaseKind::Audio) {
      ImGui::SetNextItemWidth(80);
      if (ImGui::BeginCombo("##band", audioBandName(ph.band))) {
        for (int b = 0; b < kAudioBands; ++b)
          if (ImGui::Selectable(audioBandName(static_cast<AudioBand>(b)), b == static_cast<int>(ph.band))) {
            ph.band = static_cast<AudioBand>(b);
            changed = true;
          }
        ImGui::EndCombo();
      }
      ImGui::SameLine();
      ImGui::SetNextItemWidth(80);
      changed |= ImGui::SliderFloat("##gain", &ph.gain, 0.f, 4.f, "gain %.2f");
      ImGui::SameLine();
      ImGui::SetNextItemWidth(80);
      changed |= ImGui::SliderFloat("##th", &ph.threshold, 0.f, 0.95f, "thr %.2f");
    }
    if (p.type == ParamType::Color) {
      // Blends from one colour to another.
      ImGui::SameLine();
      ImGui::TextDisabled("from");
      ImGui::SameLine();
      changed |= ImGui::ColorEdit4("##from", ph.fromV.data(), ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_AlphaBar);
      ImGui::SameLine();
      ImGui::TextDisabled("to");
      ImGui::SameLine();
      changed |= ImGui::ColorEdit4("##to", ph.toV.data(), ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_AlphaBar);
      ImGui::SameLine();
      changed |= ImGui::Checkbox("via hue##hue", &ph.hueBlend);
      if (ImGui::IsItemHovered()) ImGui::SetTooltip("Go round the colour wheel (red, yellow, green ...) instead of straight across");
    } else if (p.type == ParamType::Point2D) {
      const float pl = lo < hi ? lo : 0.f, phi = lo < hi ? hi : 1.f;
      ImGui::SameLine();
      ImGui::SetNextItemWidth(130);
      changed |= ImGui::SliderFloat2("##from", ph.fromV.data(), pl, phi, "%.2f");
      if (ImGui::IsItemHovered()) ImGui::SetTooltip("From (x, y)");
      ImGui::SameLine();
      ImGui::SetNextItemWidth(130);
      changed |= ImGui::SliderFloat2("##to", ph.toV.data(), pl, phi, "%.2f");
      if (ImGui::IsItemHovered()) ImGui::SetTooltip("To (x, y)");
    } else if (p.type != ParamType::Bool) {
      ImGui::SameLine();
      ImGui::SetNextItemWidth(-1);
      changed |= ImGui::DragFloatRange2("##range", &ph.from, &ph.to, (hi - lo) / 200.f, lo, hi, "from %.2f", "to %.2f");
    }
    ImGui::Unindent(120);
    if (changed) out.push_back(SetPhase{p.id, ph});
  }

  // Modifier stack: one line each, applied top to bottom.
  if (p.animatable() && !p.modifiers.empty()) {
    auto mods = p.modifiers;
    bool changed = false;
    int remove = -1, up = -1;
    ImGui::Indent(120);
    for (size_t i = 0; i < mods.size(); ++i) {
      Modifier& m = mods[i];
      ImGui::PushID(static_cast<int>(1000 + i));
      changed |= ImGui::Checkbox("##on", &m.enabled);
      if (ImGui::IsItemHovered()) ImGui::SetTooltip("On / off");
      ImGui::SameLine();
      ImGui::AlignTextToFramePadding();
      ImGui::TextDisabled("%-8s", modifierName(m.kind));
      ImGui::SameLine();
      auto drag = [&](const char* id, float* v, float speed, float lo, float hi, const char* fmt) {
        ImGui::SetNextItemWidth(96);
        changed |= ImGui::DragFloat(id, v, speed, lo, hi, fmt, ImGuiSliderFlags_AlwaysClamp);
        ImGui::SameLine();
      };
      switch (m.kind) {
        case ModifierKind::Smooth: drag("##a", &m.a, 0.005f, 0.f, 5.f, "%.2f s"); break;
        case ModifierKind::Envelope:
          drag("##a", &m.a, 0.002f, 0.f, 5.f, "attack %.2f s");
          drag("##b", &m.b, 0.005f, 0.f, 10.f, "release %.2f s");
          break;
        case ModifierKind::Lfo:
          ImGui::SetNextItemWidth(90);
          if (ImGui::BeginCombo("##shape", shapeName(m.shape))) {
            for (int s = 0; s < static_cast<int>(Shape::Count); ++s)
              if (ImGui::Selectable(shapeName(static_cast<Shape>(s)), s == static_cast<int>(m.shape))) { m.shape = static_cast<Shape>(s); changed = true; }
            ImGui::EndCombo();
          }
          ImGui::SameLine();
          drag("##a", &m.a, 0.005f, 0.f, 1.f, "depth %.2f");
          ImGui::SetNextItemWidth(80);
          if (ImGui::BeginCombo("##beats", beatLabel(m.b))) {
            for (auto& d : kBeatDivs)
              if (ImGui::Selectable(d.label, std::abs(d.beats - m.b) < 1e-4f)) { m.b = d.beats; changed = true; }
            ImGui::EndCombo();
          }
          ImGui::SameLine();
          break;
        case ModifierKind::Curve: drag("##a", &m.a, 0.01f, 0.1f, 5.f, "gamma %.2f"); break;
        case ModifierKind::Steps: drag("##a", &m.a, 0.05f, 2.f, 32.f, "%.0f steps"); break;
        case ModifierKind::Jitter:
          drag("##a", &m.a, 0.005f, 0.f, 1.f, "amount %.2f");
          drag("##b", &m.b, 0.1f, 0.1f, 60.f, "%.1f Hz");
          break;
        case ModifierKind::Expression: {
          char buf[256];
          std::snprintf(buf, sizeof buf, "%s", m.expr.c_str());
          ImGui::SetNextItemWidth(260);
          if (ImGui::InputText("##expr", buf, sizeof buf)) { m.expr = buf; changed = true; }
          if (ImGui::IsItemHovered())
            ImGui::SetTooltip("A formula for the new value (0..1). Names: x (the value so far), t (seconds), beat, bpm,\n"
                              "bass, lowmid, mid, high, level, pi. Operators: + - * / %% ^ < > <= >= == != && || ! a ? b : c\n"
                              "Functions: %s\nExamples:  x * (0.5 + 0.5 * sin(beat * pi))    bass > 0.6 ? 1 : x    smoothstep(0.2, 0.8, x)",
                              Expr::functionList());
          ImGui::SameLine();
          break;
        }
        default: break;
      }
      ImGui::BeginDisabled(i == 0);
      if (ImGui::SmallButton("^")) up = static_cast<int>(i);
      ImGui::EndDisabled();
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Move up (modifiers apply top to bottom)");
      ImGui::SameLine();
      if (ImGui::SmallButton("x")) remove = static_cast<int>(i);
      if (ImGui::IsItemHovered()) ImGui::SetTooltip("Remove");
      if (m.kind == ModifierKind::Expression) {
        std::string err;
        if (!Expr::cached(m.expr, &err)) ImGui::TextColored(ImVec4(1.f, 0.45f, 0.4f, 1.f), "%s (the value passes through)", err.c_str());
      }
      ImGui::PopID();
    }
    if (!modulated && !p.isVector()) {  // a manual value: show what the modifiers make of it
      ImGui::TextDisabled("live %.3f", live[0]);
    } else if (!modulated) {
      ImGui::TextDisabled("(on a colour or point, modifiers shape the blend once a source drives it)");
    }
    ImGui::Unindent(120);
    if (up > 0) { std::swap(mods[static_cast<size_t>(up)], mods[static_cast<size_t>(up - 1)]); changed = true; }
    if (remove >= 0) { mods.erase(mods.begin() + remove); changed = true; }
    if (changed) out.push_back(SetModifiers{p.id, mods});
  }
  ImGui::PopID();
}

// ---- frame -------------------------------------------------------------------------

void ControlPanel::draw(const Engine& engine, render::Compositor& rc, AppState& app, double fps,
                        std::vector<Command>& out) {
  const auto& comp = engine.composition();
  const ImGuiViewport* vp = ImGui::GetMainViewport();
  ImGui::SetNextWindowPos(vp->WorkPos);
  ImGui::SetNextWindowSize(vp->WorkSize);
  ImGui::Begin("##root", nullptr,
               ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                   ImGuiWindowFlags_NoBringToFrontOnFocus);

  router_ = app.control.router;
  app_ = &app;
  paths_.clear();
  for (auto& r : listParams(comp)) paths_[r.param->id] = r.path;

  // Global shortcuts (ignored while typing in a text field, and while learning so keys can be mapped).
  const ImGuiIO& io = ImGui::GetIO();
  if (!io.WantTextInput && !learning() && !app.graphEditorFocused) {
    for (int i = 0; i < 9; ++i)
      if (ImGui::IsKeyPressed(static_cast<ImGuiKey>(ImGuiKey_1 + i), false) && !io.KeyCtrl)
        out.push_back(TriggerColumn{i});
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Z, false)) (io.KeyShift ? app.redoRequested : app.undoRequested) = true;
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Y, false)) app.redoRequested = true;
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_S, false)) app.fileAction = io.KeyShift ? FileAction::SaveAs : FileAction::Save;
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_O, false)) app.fileAction = FileAction::Open;
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_N, false)) app.fileAction = FileAction::New;
    if (ImGui::IsKeyPressed(ImGuiKey_Space, false)) out.push_back(ClearAll{});
    if (ImGui::IsKeyPressed(ImGuiKey_T, false) && !io.KeyCtrl) out.push_back(TapTempo{});
    if (ImGui::IsKeyPressed(ImGuiKey_R, false) && io.KeyCtrl) app.recordToggle = true;
  }

  // Keep the selection valid after undo/remove.
  if (selection_.kind == Target::Kind::Clip && !comp.clipAt(selection_.layer, selection_.column))
    selection_ = Target::composition();
  if (selection_.kind == Target::Kind::Layer && selection_.layer >= static_cast<int>(comp.layers.size()))
    selection_ = Target::composition();

  drawToolbar(engine, app, fps, out);
  ImGui::Separator();

  // Three columns: library | clip grid over properties | preview, output, tempo and audio.
  // The bars between them can be dragged.
  const float total = ImGui::GetContentRegionAvail().x;
  if (libW_ <= 0) libW_ = std::clamp(total * 0.22f, 300.f, 420.f);
  if (viewW_ <= 0) viewW_ = std::clamp(total * 0.30f, 380.f, 640.f);
  libW_ = std::clamp(libW_, 220.f, std::max(220.f, total * 0.45f));
  viewW_ = std::clamp(viewW_, 300.f, std::max(300.f, total - libW_ - 360.f));
  auto splitter = [&](const char* id, float& w, float sign) {
    ImGui::SameLine(0, 0);
    ImGui::InvisibleButton(id, ImVec2(8, std::max(1.f, ImGui::GetContentRegionAvail().y)));
    const bool hot = ImGui::IsItemHovered() || ImGui::IsItemActive();
    if (hot) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    if (ImGui::IsItemActive()) w += sign * ImGui::GetIO().MouseDelta.x;
    const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    ImGui::GetWindowDrawList()->AddLine(ImVec2((a.x + b.x) / 2, a.y + 4), ImVec2((a.x + b.x) / 2, b.y - 4),
                                        ImGui::GetColorU32(hot ? ImGuiCol_SeparatorActive : ImGuiCol_Separator), hot ? 2.f : 1.f);
    ImGui::SameLine(0, 0);
  };
  ImGui::BeginChild("left", ImVec2(libW_, 0), ImGuiChildFlags_None);
  if (ImGui::BeginTabBar("lefttabs")) {
    if (ImGui::BeginTabItem("Library")) { drawBrowser(comp, app, out); ImGui::EndTabItem(); }
    const ImGuiTabItemFlags ctlFlags = app.openControlTab ? ImGuiTabItemFlags_SetSelected : 0;
    app.openControlTab = false;
    if (ImGui::BeginTabItem("Control###control", nullptr, ctlFlags)) { drawControl(engine, app.control, out); ImGui::EndTabItem(); }
    ImGui::EndTabBar();
  }
  ImGui::EndChild();
  splitter("##split1", libW_, 1.f);

  const float centerW = std::max(200.f, ImGui::GetContentRegionAvail().x - viewW_ - 8);
  ImGui::BeginChild("center", ImVec2(centerW, 0), ImGuiChildFlags_None);
  const float gridH = std::max(200.f, ImGui::GetContentRegionAvail().y * 0.52f);
  ImGui::BeginChild("grid", ImVec2(0, gridH), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
  drawGrid(engine, rc, out);
  ImGui::EndChild();
  ImGui::Separator();
  ImGui::BeginChild("props", ImVec2(0, 0), ImGuiChildFlags_None);
  drawProperties(engine, rc, app.mod, out);
  ImGui::EndChild();
  ImGui::EndChild();
  splitter("##split2", viewW_, -1.f);

  ImGui::BeginChild("views", ImVec2(0, 0), ImGuiChildFlags_None);
  drawPreviewAndOutput(engine, rc, app, out);
  ImGui::Spacing();
  drawClock(engine, out);
  ImGui::Spacing();
  drawAudio(app);
  ImGui::EndChild();

  ImGui::End();
  drawOutputEditor(engine, rc, app, out);
  drawMissingMedia(app, out);
  if (!app.recoveryText.empty()) {
    ImGui::SetNextWindowSize(ImVec2(520, 0), ImGuiCond_Appearing);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::Begin("Recover composition", nullptr, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize)) {
      ImGui::PushTextWrapPos(500);
      ImGui::TextUnformatted(app.recoveryText.c_str());
      ImGui::TextDisabled("Opening it replaces what is open now. It opens as a new, unsaved composition.");
      ImGui::PopTextWrapPos();
      if (ImGui::Button("Open recovered composition")) app.recoveryAction = 1;
      ImGui::SameLine();
      if (ImGui::Button("Discard")) app.recoveryAction = 2;
    }
    ImGui::End();
  }
}

void ControlPanel::drawMissingMedia(AppState& app, std::vector<Command>& out) {
  if (!app.showMissing) return;
  ImGui::SetNextWindowSize(ImVec2(760, 420), ImGuiCond_FirstUseEver);
  if (!ImGui::Begin("Missing media", &app.showMissing)) { ImGui::End(); return; }
  if (app.missingMedia.empty()) {
    ImGui::TextColored(ImVec4(0.5f, 0.9f, 0.5f, 1), "All media found.");
    if (!relinkStatus_.empty()) ImGui::TextDisabled("%s", relinkStatus_.c_str());
    ImGui::End();
    return;
  }
  ImGui::TextWrapped("%d file(s) used by this composition are not on disk. Locate one and the others are looked for "
                     "in the same place (and below it), or search a folder.", static_cast<int>(app.missingMedia.size()));
  std::vector<std::filesystem::path> all;
  for (auto& m : app.missingMedia) all.push_back(m.path);
  // Search a folder by name.
  ImGui::SetNextItemWidth(420);
  ImGui::InputTextWithHint("##relinkfolder", "Folder to search, e.g. D:\\Show", relinkFolder_, sizeof relinkFolder_);
  ImGui::SameLine();
  if (ImGui::Button("Browse...##relink"))
    if (auto dir = folderDialog("Folder to search for the missing files")) {
      const auto u8 = dir->u8string();
      std::snprintf(relinkFolder_, sizeof relinkFolder_, "%s", reinterpret_cast<const char*>(u8.c_str()));
    }
  ImGui::SameLine();
  ImGui::BeginDisabled(relinkFolder_[0] == 0);
  if (ImGui::Button("Search folder")) {
    const auto found = core::searchFolder(all, std::filesystem::path(reinterpret_cast<const char8_t*>(relinkFolder_)));
    relinkStatus_ = "Found " + std::to_string(found.size()) + " of " + std::to_string(all.size()) + " in " + relinkFolder_;
    if (!found.empty()) out.push_back(RelinkMedia{found});
  }
  ImGui::EndDisabled();
  if (!relinkStatus_.empty()) ImGui::TextDisabled("%s", relinkStatus_.c_str());
  ImGui::Separator();
  if (ImGui::BeginTable("missing", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp)) {
    ImGui::TableSetupColumn("File");
    ImGui::TableSetupColumn("Used by", ImGuiTableColumnFlags_WidthFixed, 140);
    ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 80);
    ImGui::TableHeadersRow();
    for (size_t i = 0; i < app.missingMedia.size(); ++i) {
      const auto& m = app.missingMedia[i];
      ImGui::PushID(static_cast<int>(i));
      ImGui::TableNextRow();
      ImGui::TableNextColumn();
      ImGui::TextUnformatted(m.path.filename().string().c_str());
      if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", m.path.string().c_str());
      ImGui::SameLine();
      ImGui::TextDisabled("%s", m.path.parent_path().string().c_str());
      ImGui::TableNextColumn();
      if (m.clips) ImGui::Text("%d clip%s", m.clips, m.clips == 1 ? "" : "s");
      if (m.effects) { if (m.clips) ImGui::SameLine(); ImGui::Text("%d effect%s", m.effects, m.effects == 1 ? "" : "s"); }
      if (!m.graphs.empty()) {
        if (m.clips || m.effects) ImGui::SameLine();
        ImGui::Text("%d graph%s", static_cast<int>(m.graphs.size()), m.graphs.size() == 1 ? "" : "s");
        if (ImGui::IsItemHovered()) {
          std::string names;
          for (auto& g : m.graphs) names += g.filename().string() + "\n";
          ImGui::SetTooltip("Used inside these node graphs (relinking updates the .pgraph files):\n%s", names.c_str());
        }
      }
      ImGui::TableNextColumn();
      if (ImGui::SmallButton("Locate...")) {
        std::string ext = m.path.extension().string();
        if (!ext.empty() && ext[0] == '.') ext = ext.substr(1);
        if (auto chosen = openFileDialog(("Find " + m.path.filename().string()).c_str(), ext.empty() ? "*" : ext.c_str())) {
          std::map<std::filesystem::path, std::filesystem::path> map{{m.path, *chosen}};
          // The rest probably moved together: look in the chosen file's folder tree.
          std::vector<std::filesystem::path> others;
          for (auto& p : all) if (p != m.path) others.push_back(p);
          for (auto& [from, to] : core::searchFolder(others, chosen->parent_path())) map[from] = to;
          relinkStatus_ = "Relinked " + std::to_string(map.size()) + " file(s) from " + chosen->parent_path().string();
          out.push_back(RelinkMedia{map});
        }
      }
      ImGui::PopID();
    }
    ImGui::EndTable();
  }
  ImGui::End();
}

void ControlPanel::drawToolbar(const Engine& engine, AppState& app, double fps, std::vector<Command>& out) {
  // Flow layout: the toolbar is drawn as groups; a group stays on the current row if its
  // width (measured last frame) fits, otherwise it starts a new row. Nothing gets clipped.
  int group = 0;
  const float rightEdge = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
  const float groupGap = ImGui::GetStyle().ItemSpacing.x * 3;
  auto beginGroup = [&] {
    if (group > 0 && ImGui::GetItemRectMax().x + groupGap + toolbarW_[group] <= rightEdge) ImGui::SameLine(0, groupGap);
    ImGui::BeginGroup();
  };
  auto endGroup = [&] {
    ImGui::EndGroup();
    toolbarW_[group] = ImGui::GetItemRectSize().x;
    ++group;
  };

  // 0. File.
  beginGroup();
  if (ImGui::Button("New")) app.fileAction = FileAction::New;
  ImGui::SameLine();
  if (ImGui::Button("Open")) app.fileAction = FileAction::Open;
  ImGui::SameLine();
  if (ImGui::Button("Save")) app.fileAction = FileAction::Save;
  if (ImGui::IsItemHovered()) ImGui::SetTooltip("Ctrl+S save, Ctrl+Shift+S save as, Ctrl+O open, Ctrl+N new");
  ImGui::SameLine();
  ImGui::AlignTextToFramePadding();
  ImGui::TextDisabled("%s%s", app.fileLabel.c_str(), app.dirty ? " *" : "");
  endGroup();
  // 1. Edit.
  beginGroup();
  ImGui::BeginDisabled(!engine.canUndo());
  if (ImGui::Button("Undo")) app.undoRequested = true;
  ImGui::EndDisabled();
  ImGui::SameLine();
  ImGui::BeginDisabled(!engine.canRedo());
  if (ImGui::Button("Redo")) app.redoRequested = true;
  ImGui::EndDisabled();
  endGroup();
  // 2. Grid.
  beginGroup();
  if (ImGui::Button("+ Layer")) out.push_back(AddLayer{});
  ImGui::SameLine();
  if (ImGui::Button("+ Column")) out.push_back(AddColumn{});
  ImGui::SameLine();
  if (ImGui::Button("Clear All") && !learnClick({control::ActionKind::ClearAll})) out.push_back(ClearAll{});
  ImGui::SameLine();
  if (ImGui::Button("< Col") && !learnClick({control::ActionKind::PrevColumn})) out.push_back(PrevColumn{});
  if (ImGui::IsItemHovered()) ImGui::SetTooltip("Trigger the previous column");
  ImGui::SameLine();
  if (ImGui::Button("Col >") && !learnClick({control::ActionKind::NextColumn})) out.push_back(NextColumn{});
  if (ImGui::IsItemHovered()) ImGui::SetTooltip("Trigger the next column");
  ImGui::SameLine();
  if (ImGui::Button("Composition")) selection_ = Target::composition();
  endGroup();
  // 3. Crossfader.
  beginGroup();
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted("A");
  ImGui::SameLine();
  {
    const Param& xf = engine.composition().crossfader;
    float x = xf.value[0];
    ImGui::SetNextItemWidth(110);
    if (xf.phase.kind != PhaseKind::Manual) ImGui::BeginDisabled();
    if (ImGui::SliderFloat("##xfade", &x, 0.f, 1.f, "")) out.push_back(SetParam{xf.id, {x, 0, 0, 0}});
    if (xf.phase.kind != PhaseKind::Manual) ImGui::EndDisabled();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Crossfader: layers set to A fade out towards B (double-click a layer's A/B button to assign)");
    if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) selection_ = Target::composition();
  }
  ImGui::SameLine();
  ImGui::TextUnformatted("B");
  endGroup();
  // 4. Output setup and learn.
  beginGroup();
  if (ImGui::Button("Output setup")) app.showOutputEditor = !app.showOutputEditor;
  if (ImGui::IsItemHovered()) ImGui::SetTooltip("Screens, slices, warping, soft-edge blending and LED pixel mapping");
  if (router_) {
    ImGui::SameLine();
    const bool on = router_->learnMode;
    if (on) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.85f, 0.35f, 0.1f, 1));
    if (ImGui::Button("LEARN")) { router_->learnMode = !on; router_->cancelLearn(); }
    if (on) ImGui::PopStyleColor();
    if (ImGui::IsItemHovered())
      ImGui::SetTooltip("MIDI / key / OSC learn: click a target (clip, column, button, or the L next to a parameter),\nthen press or move a control.");
  }
  endGroup();
  // 5. Output display.
  beginGroup();
  ImGui::SetNextItemWidth(170);
  if (!app.monitorNames.empty()) {
    app.monitor = std::clamp(app.monitor, 0, static_cast<int>(app.monitorNames.size()) - 1);
    if (ImGui::BeginCombo("##monitor", app.monitorNames[static_cast<size_t>(app.monitor)].c_str())) {
      for (int i = 0; i < static_cast<int>(app.monitorNames.size()); ++i)
        if (ImGui::Selectable(app.monitorNames[static_cast<size_t>(i)].c_str(), i == app.monitor)) app.monitor = i;
      ImGui::EndCombo();
    }
    ImGui::SameLine();
  }
  if (ImGui::Button(app.fullscreen ? "Exit fullscreen" : "Fullscreen output")) app.toggleRequested = true;
  if (ImGui::IsItemHovered())
    ImGui::SetTooltip(app.fullscreen ? "Close the fullscreen output window (the output stays in the Palantir window)"
                                     : "Open the output fullscreen on the chosen monitor or projector");
  endGroup();
  // 6. Sharing and recording (the NDI link stays next to the NDI toggle, as its licence asks).
  beginGroup();
  ImGui::Checkbox("Spout", &app.spoutOut);
  if (ImGui::IsItemHovered()) ImGui::SetTooltip("Share the output with other apps via Spout as \"%s\"", app.spoutName);
  ImGui::SameLine();
  ImGui::BeginDisabled(!app.ndiAvailable);
  ImGui::Checkbox("NDI\xC2\xAE", &app.ndiOut);
  ImGui::EndDisabled();
  const bool ndiHovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled);
  if (app.ndiOut) {
    ImGui::SameLine();
    ImGui::Checkbox("sound##ndiaudio", &app.ndiAudio);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Send the audio input (stereo) with the NDI\xC2\xAE picture");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(70);
    static constexpr int kNdiRates[] = {24, 25, 30, 50, 60};
    if (ImGui::BeginCombo("##ndifps", (std::to_string(app.ndiFps) + " fps").c_str())) {
      for (int r : kNdiRates)
        if (ImGui::Selectable((std::to_string(r) + " fps").c_str(), r == app.ndiFps)) app.ndiFps = r;
      ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Frames per second sent over NDI\xC2\xAE (match the receiving system: 25/50 for PAL, 30/60 otherwise)");
  }
  if (ndiHovered)
    ImGui::SetTooltip("%s\nNDI\xC2\xAE is a registered trademark of Vizrt NDI AB. More at https://ndi.video/",
                      app.ndiAvailable ? ("Send the output over NDI as \"" + std::string(app.ndiName) + "\"" +
                                          (app.ndiStatus.empty() ? "" : "  (" + app.ndiStatus + ")")).c_str()
                                       : app.ndiStatus.c_str());
  ImGui::SameLine();
  ImGui::TextLinkOpenURL("ndi.video", "https://ndi.video/");
  ImGui::SameLine();
  if (app.recording) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.8f, 0.1f, 0.1f, 1));
  char rec[64];
  if (app.recording) std::snprintf(rec, sizeof rec, "REC %02d:%02d", static_cast<int>(app.recordSeconds) / 60, static_cast<int>(app.recordSeconds) % 60);
  else std::snprintf(rec, sizeof rec, "REC");
  if (ImGui::Button(rec)) app.recordToggle = true;
  if (app.recording) ImGui::PopStyleColor();
  if (ImGui::IsItemHovered())
    ImGui::SetTooltip("Record the output to a Hap movie (Ctrl+R)%s%s", app.recordStatus.empty() ? "" : "\n", app.recordStatus.c_str());
  endGroup();
  // 7. Status.
  beginGroup();
  if (!app.missingMedia.empty()) {
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.75f, 0.2f, 0.15f, 1));
    char label[48];
    std::snprintf(label, sizeof label, "Missing media (%d)", static_cast<int>(app.missingMedia.size()));
    if (ImGui::Button(label)) app.showMissing = !app.showMissing;
    ImGui::PopStyleColor();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Some clips or effects point at files that are not on disk. Click to relink them.");
    ImGui::SameLine();
  }
  ImGui::AlignTextToFramePadding();
  ImGui::TextDisabled("%.0f fps", fps);
  if (ImGui::IsItemHovered() && !app.perfReport.empty()) {
    ImGui::BeginTooltip();
    ImGui::TextUnformatted(app.perfReport.c_str());
    ImGui::EndTooltip();
  }
  if (!app.fileStatus.empty()) { ImGui::SameLine(); ImGui::TextDisabled("  %s", app.fileStatus.c_str()); }
  endGroup();
  if (learning()) {
    const auto& target = router_->learnTarget();
    ImGui::TextColored(ImVec4(1, 0.6f, 0.2f, 1), "LEARN  %s", target ? ("armed: " + control::describe(*target) + "  -  now press or move a control").c_str()
                                                                    : "click something to map (clip, column, button, or L next to a parameter)");
    if (!router_->lastLearned().empty()) { ImGui::SameLine(); ImGui::TextDisabled("   last: %s", router_->lastLearned().c_str()); }
  }
}

bool ControlPanel::learnClick(const control::Action& a) {
  if (!learning()) return false;
  router_->armLearn(a);
  return true;
}

void ControlPanel::drawParamRow(const Param& p, const ModContext& mod, std::vector<Command>& out) {
  if (learning()) {
    auto it = paths_.find(p.id);
    if (it != paths_.end()) {
      ImGui::PushID(imId(p.id));
      const bool armed = router_->learnTarget() && router_->learnTarget()->kind == control::ActionKind::Param &&
                         router_->learnTarget()->param == it->second;
      if (armed) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.85f, 0.35f, 0.1f, 1));
      if (ImGui::SmallButton("L")) router_->armLearn({control::ActionKind::Param, -1, -1, it->second});
      if (armed) ImGui::PopStyleColor();
      if (ImGui::IsItemHovered()) ImGui::SetTooltip("Learn: %s", it->second.c_str());
      ImGui::PopID();
      ImGui::SameLine();
    }
  }
  drawParam(p, mod, out);
}

void ControlPanel::drawClock(const Engine& engine, std::vector<Command>& out) {
  const auto& comp = engine.composition();
  ImGui::TextDisabled("TEMPO");
  float bpm = static_cast<float>(engine.clock().bpm());
  ImGui::SetNextItemWidth(90);
  if (ImGui::DragFloat("##bpm", &bpm, 0.1f, 20.f, 400.f, "%.1f BPM")) out.push_back(SetBpm{bpm});
  ImGui::SameLine();
  if (ImGui::Button("TAP") && !learnClick({control::ActionKind::TapTempo})) out.push_back(TapTempo{});
  ImGui::SameLine();
  if (ImGui::ArrowButton("##nudgeL", ImGuiDir_Left)) out.push_back(NudgeBeats{-0.03});
  if (ImGui::IsItemHovered()) ImGui::SetTooltip("Nudge earlier");
  ImGui::SameLine();
  if (ImGui::ArrowButton("##nudgeR", ImGuiDir_Right)) out.push_back(NudgeBeats{0.03});
  if (ImGui::IsItemHovered()) ImGui::SetTooltip("Nudge later");
  ImGui::SameLine();
  if (ImGui::Button("Resync") && !learnClick({control::ActionKind::Resync})) out.push_back(Resync{});
  if (ImGui::IsItemHovered()) ImGui::SetTooltip("Make now the start of a bar");

  // Beat indicator: 4 boxes, the current beat lit, brightness fading through the beat.
  const double beats = engine.beats();
  const int beatInBar = static_cast<int>(std::floor(beats)) & 3;
  const float frac = static_cast<float>(beats - std::floor(beats));
  ImDrawList* dl = ImGui::GetWindowDrawList();
  const ImVec2 p0 = ImGui::GetCursorScreenPos();
  for (int i = 0; i < 4; ++i) {
    const ImVec2 a(p0.x + i * 26.f, p0.y), b(a.x + 22.f, a.y + 12.f);
    const float lit = i == beatInBar ? 1.f - frac * 0.7f : 0.f;
    const ImU32 col = i == beatInBar ? ImGui::GetColorU32(ImVec4(0.2f + 0.7f * lit, 0.6f * lit + 0.2f, 0.2f, 1))
                                     : ImGui::GetColorU32(ImVec4(0.2f, 0.2f, 0.22f, 1));
    dl->AddRectFilled(a, b, col, 2.f);
  }
  ImGui::Dummy(ImVec2(4 * 26.f, 12.f));
  ImGui::SameLine();
  ImGui::SetNextItemWidth(110);
  if (ImGui::BeginCombo("Launch quantize", quantizeName(comp.quantize))) {
    for (int q = 0; q < static_cast<int>(Quantize::Count); ++q)
      if (ImGui::Selectable(quantizeName(static_cast<Quantize>(q)), q == static_cast<int>(comp.quantize)))
        out.push_back(SetQuantize{static_cast<Quantize>(q)});
    ImGui::EndCombo();
  }
}

void ControlPanel::drawAudio(AppState& app) {
  ImGui::TextDisabled("AUDIO");
  const float labelW = ImGui::CalcTextSize("Listen to").x + ImGui::GetStyle().ItemSpacing.x;
  // Input: what the audio-reactive modulation listens to.
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted("Listen to");
  ImGui::SameLine(labelW);
  ImGui::SetNextItemWidth(-1);
  const std::string current = app.audioDevice >= 0 && app.audioDevice < static_cast<int>(app.audioDevices.size())
                                  ? app.audioDevices[static_cast<size_t>(app.audioDevice)] : "Default input";
  const bool inOpen = ImGui::BeginCombo("##audiodev", app.audioStatus.empty() ? current.c_str() : app.audioStatus.c_str());
  if (ImGui::IsItemActivated()) app.audioListRequested = true;
  if (inOpen) {
    if (ImGui::Selectable("Default input", app.audioDevice < 0)) { app.audioDevice = -1; app.audioRequested = true; }
    bool loopbackHeader = false;
    for (int i = 0; i < static_cast<int>(app.audioDevices.size()); ++i) {
      const std::string& name = app.audioDevices[static_cast<size_t>(i)];
      if (!loopbackHeader && name.find(" - what's playing") != std::string::npos) {
        ImGui::SeparatorText("What an output is playing");
        loopbackHeader = true;
      }
      if (ImGui::Selectable(name.c_str(), i == app.audioDevice)) { app.audioDevice = i; app.audioRequested = true; }
    }
    ImGui::EndCombo();
  }
  if (ImGui::IsItemHovered())
    ImGui::SetTooltip("What audio-reactive parameters listen to: a microphone or line input,\n"
                      "or \"... - what's playing\" to follow the sound an output is playing (music from another app).");
  // Output: movie clips' sound.
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted("Sound out");
  ImGui::SameLine(labelW);
  ImGui::SetNextItemWidth(std::max(80.f, ImGui::GetContentRegionAvail().x - 110));
  const std::string outName = app.soundStatus.empty() ? "Default output" : app.soundStatus;
  if (ImGui::BeginCombo("##sounddev", outName.c_str())) {
    if (ImGui::Selectable("Default output (follows Windows)", app.soundDevice < 0)) { app.soundDevice = -1; app.soundRequested = true; }
    for (int i = 0; i < static_cast<int>(app.soundDevices.size()); ++i)
      if (ImGui::Selectable(app.soundDevices[static_cast<size_t>(i)].c_str(), i == app.soundDevice)) { app.soundDevice = i; app.soundRequested = true; }
    ImGui::EndCombo();
  }
  if (ImGui::IsItemHovered()) ImGui::SetTooltip("Where movie clips' sound plays. A clip's sound follows its layer's opacity and its own Volume.");
  ImGui::SameLine();
  ImGui::SetNextItemWidth(-1);
  ImGui::SliderFloat("##soundvol", &app.soundVolume, 0.f, 1.f, app.soundVolume <= 0.f ? "muted" : "vol %.2f");
  {
    // Level meter of the clips' sound.
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + 4), IM_COL32(255, 255, 255, 18), 2.f);
    const float lv = std::min(1.f, app.soundPeak);
    dl->AddRectFilled(p, ImVec2(p.x + w * lv, p.y + 4), lv > 0.95f ? IM_COL32(235, 90, 70, 255) : IM_COL32(90, 200, 140, 255), 2.f);
    ImGui::Dummy(ImVec2(w, 6));
  }
  ImGui::PlotHistogram("##spectrum", app.spectrum.data(), static_cast<int>(app.spectrum.size()), 0, nullptr, 0.f, 1.f,
                       ImVec2(-1, 40));
  for (int b = 0; b < kAudioBands; ++b) {
    const float w = (ImGui::GetContentRegionAvail().x - 4 * ImGui::GetStyle().ItemSpacing.x) / 5.f;
    if (b) ImGui::SameLine();
    ImGui::ProgressBar(app.mod.bands[static_cast<size_t>(b)], ImVec2(w, 14), audioBandName(static_cast<AudioBand>(b)));
  }
}

namespace {
// Short type tag shown at the right of a library row.
std::string libraryTag(const BrowserEntry& e) {
  const std::string ext = lower(e.path.extension().string());
  if (e.kind == LibKind::Movie) {
    std::string t = ext.size() > 1 ? ext.substr(1) : "video";
    std::transform(t.begin(), t.end(), t.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return t;
  }
  if (ext == ".pgraph") return "graph";
  if (ext == ".dll") return "FFGL";
  return "ISF";
}

// Transition picker: the built-in styles, then the FFGL mixers in the library.
// Returns true when the user picked one (style and plugin updated).
bool transitionCombo(const char* id, TransitionStyle& style, std::filesystem::path& plugin, const std::vector<BrowserEntry>& entries) {
  const std::string label = plugin.empty() ? transitionStyleName(style) : "FFGL: " + plugin.stem().string();
  bool picked = false;
  if (ImGui::BeginCombo(id, label.c_str())) {
    for (int s = 0; s < static_cast<int>(TransitionStyle::Count); ++s)
      if (ImGui::Selectable(transitionStyleName(static_cast<TransitionStyle>(s)), plugin.empty() && s == static_cast<int>(style))) {
        style = static_cast<TransitionStyle>(s);
        plugin.clear();
        picked = true;
      }
    bool any = false;
    for (const auto& e : entries) {
      if (e.kind != LibKind::Mixer) continue;
      if (!any) ImGui::SeparatorText("FFGL mixers");
      any = true;
      if (ImGui::Selectable(e.label.c_str(), plugin == e.path)) { plugin = e.path; picked = true; }
    }
    ImGui::EndCombo();
  }
  return picked;
}

bool matchesFilter(const std::string& label, const char* filter) {
  if (!*filter) return true;
  return lower(label).find(lower(filter)) != std::string::npos;
}
}  // namespace

void ControlPanel::drawLibraryEntry(size_t i, AppState& app, const char* shown) {
  const auto& e = entries_[i];
  const bool isGraph = e.path.extension() == ".pgraph";
  ImGui::PushID(static_cast<int>(i));
  const bool previewing = previewFrom_ == PreviewFrom::Library && previewPath_ == e.path;
  const std::string tag = libraryTag(e);
  const float tagW = ImGui::CalcTextSize(tag.c_str()).x;
  if (ImGui::Selectable(shown ? shown : e.label.c_str(), previewing, ImGuiSelectableFlags_AllowDoubleClick,
                        ImVec2(ImGui::GetContentRegionAvail().x - tagW - 8, 0)) &&
      (e.kind == LibKind::Movie || e.kind == LibKind::Generator))
    previewLibraryEntry(e);
  if (isGraph && ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) app.editGraph = e.path;
  if (ImGui::IsItemHovered())
    ImGui::SetTooltip("%s\n%s%s", e.path.string().c_str(),
                      e.kind == LibKind::Effect  ? "Drag onto a clip, a layer panel, or the output (whole composition)"
                      : e.kind == LibKind::Mixer ? "Pick it in a layer's blend list, or as a layer's or clip's transition"
                                                 : "Click to preview. Drag onto a grid cell to use it.",
                      isGraph ? "\nDouble-click to edit the graph" : "");
  if (e.kind != LibKind::Mixer && ImGui::BeginDragDropSource()) {
    const size_t idx = i;
    ImGui::SetDragDropPayload(kFilePayload, &idx, sizeof idx);
    ImGui::Text("%s", e.label.c_str());
    ImGui::EndDragDropSource();
  }
  ImGui::SameLine(ImGui::GetContentRegionMax().x - tagW);
  ImGui::TextDisabled("%s", tag.c_str());
  ImGui::PopID();
}

void ControlPanel::previewLibraryEntry(const BrowserEntry& e) {
  previewFrom_ = PreviewFrom::Library;
  if (previewPath_ == e.path && previewClip_) return;
  previewPath_ = e.path;
  Clip c;
  c.id = render::Compositor::kPreviewClipId;
  c.name = e.path.stem().string();
  c.source = {e.kind == LibKind::Movie ? SourceKind::Movie : SourceKind::Generator, e.path};
  c.speed = makeFloatParam(previewScratch_.newId(), "speed", "Speed", 1.f, 0.f, 4.f);
  if (e.kind == LibKind::Generator) {
    std::string err;
    sourceParams(e.path, previewScratch_, c.params, false, err);
  }
  previewClip_ = std::move(c);
}

bool ControlPanel::previewFile(const std::filesystem::path& file) {
  const LibKind k = classifyFile(file);
  if (k != LibKind::Movie && k != LibKind::Generator) return false;
  previewLibraryEntry({file, k, file.filename().string()});
  return true;
}

void ControlPanel::moveLibraryFile(size_t idx, const std::filesystem::path& dir, const Composition& comp, std::vector<Command>& out) {
  namespace fs = std::filesystem;
  if (idx >= entries_.size()) return;
  const fs::path src = entries_[idx].path;
  std::string msg;
  fs::path moved = core::moveIntoFolder(src, dir, msg);
  if (moved.empty()) {
    // Windows won't move a file that is open (a clip in the grid, the preview). Copy it, point
    // everything at the copy, and remove the original once it is let go.
    std::error_code ec;
    const fs::path dst = dir / src.filename();
    if (!fs::exists(dst, ec) && fs::copy_file(src, dst, ec)) {
      moved = dst;
      pendingDeletes_.push_back(src);
      msg = "Moved " + src.filename().string() + " to " + dir.filename().string() + "/";
    }
  }
  libStatus_ = msg;
  if (moved.empty() || moved == src) return;
  bool used = false;
  for (auto& l : comp.layers)
    for (auto& c : l.clips) used |= c && c->source.path == src;
  if (used) out.push_back(RelinkMedia{{{src, moved}}});  // clips follow the file
  if (previewPath_ == src) { previewClip_.reset(); previewPath_.clear(); previewLibraryEntry({moved, entries_[idx].kind, moved.filename().string(), entries_[idx].root}); }
  rescan();
  libraryChangedOnDisk();
}

void ControlPanel::acceptFileMove(const std::string& relDir, const Composition& comp, std::vector<Command>& out) {
  if (!ImGui::BeginDragDropTarget()) return;
  if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kFilePayload)) {
    size_t idx;
    std::memcpy(&idx, p->Data, sizeof idx);
    if (idx < entries_.size()) {
      const auto& root = entries_[idx].root;
      moveLibraryFile(idx, relDir.empty() ? root : root / std::filesystem::path(reinterpret_cast<const char8_t*>(relDir.c_str())), comp, out);
    }
  }
  ImGui::EndDragDropTarget();
}

void ControlPanel::drawLibraryFolder(LibKind kind, const std::filesystem::path& primary, const std::string& prefix,
                                     const Composition& comp, AppState& app, std::vector<Command>& out) {
  namespace fs = std::filesystem;
  auto under = [&](const std::string& rel, std::string& rest) {
    if (rel.size() <= prefix.size() || rel.compare(0, prefix.size(), prefix) != 0) return false;
    rest = rel.substr(prefix.size());
    return true;
  };
  // Subfolders here: from files of this kind, and every folder of the section's own library folder.
  std::set<std::string> subs;
  std::string rest;
  for (auto& e : entries_)
    if (e.kind == kind && under(e.label, rest))
      if (const auto slash = rest.find('/'); slash != std::string::npos) subs.insert(rest.substr(0, slash));
  for (auto& [root, rel] : folders_)
    if (root == primary && under(rel + "/", rest)) subs.insert(rest.substr(0, rest.find('/')));
  for (const auto& name : subs) {
    const std::string path = prefix + name + "/";
    ImGui::PushID(path.c_str());
    const bool open = ImGui::TreeNodeEx("##folder", ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_OpenOnArrow |
                                                         ImGuiTreeNodeFlags_OpenOnDoubleClick, "%s", name.c_str());
    if (ImGui::IsItemHovered() && !ImGui::GetDragDropPayload()) ImGui::SetTooltip("Folder. Drag library files onto it to move them here.\nRight-click for more.");
    acceptFileMove(path.substr(0, path.size() - 1), comp, out);
    const fs::path abs = primary / fs::path(reinterpret_cast<const char8_t*>(path.substr(0, path.size() - 1).c_str()));
    if (ImGui::BeginPopupContextItem("##foldermenu")) {
      if (ImGui::MenuItem("New folder inside...")) { newFolderParent_ = abs; openNewFolder_ = true; }
      if (ImGui::MenuItem("Show in Explorer")) showInExplorer(abs);
      if (ImGui::MenuItem("Remove (only if empty)")) {
        core::removeEmptyFolder(abs, libStatus_);
        rescan();
        libraryChangedOnDisk();
      }
      ImGui::EndPopup();
    }
    if (open) {
      drawLibraryFolder(kind, primary, path, comp, app, out);
      ImGui::TreePop();
    }
    ImGui::PopID();
  }
  for (size_t i = 0; i < entries_.size(); ++i)
    if (entries_[i].kind == kind && under(entries_[i].label, rest) && rest.find('/') == std::string::npos)
      drawLibraryEntry(i, app, rest.c_str());
}

void ControlPanel::drawBrowser(const Composition& comp, AppState& app, std::vector<Command>& out) {
  for (auto& msg : pollImports()) libStatus_ = msg;
  pollLibraryOnDisk();  // files added or removed in the folders (e.g. in Explorer)
  {
    for (auto it = pendingDeletes_.begin(); it != pendingDeletes_.end();) {  // moved files that were open
      std::error_code ec;
      std::filesystem::remove(*it, ec);
      it = ec && std::filesystem::exists(*it, ec) ? std::next(it) : pendingDeletes_.erase(it);
    }
  }
  ImGui::SetNextItemWidth(std::max(80.f, ImGui::GetContentRegionAvail().x - 150));
  ImGui::InputTextWithHint("##libfilter", "Search", libFilter_, sizeof libFilter_);
  ImGui::SameLine();
  if (ImGui::SmallButton("Rescan")) { rescan(); app.spoutRefresh = true; }
  if (ImGui::IsItemHovered()) ImGui::SetTooltip("Look again for files, Spout senders and NDI sources\n(new files in the library folders also show up by themselves)");
  ImGui::SameLine();
  if (ImGui::SmallButton("+ New")) ImGui::OpenPopup("##libnew");
  if (ImGui::IsItemHovered()) ImGui::SetTooltip("New folder (to organise the library) or a new node graph");
  if (ImGui::BeginPopup("##libnew")) {
    if (ImGui::MenuItem("Folder in Media...")) { newFolderParent_ = libDirs_.media; openNewFolder_ = true; }
    ImGui::TextDisabled("Right-click a section or folder to make one there.");
    ImGui::Separator();
    for (bool fx : {false, true}) {
      if (ImGui::MenuItem(fx ? "Effect graph" : "Generator graph")) {
        std::string err;
        const auto p = createGraphFile(app.graphDir, fx, err);
        if (p.empty()) app.fileStatus = "New graph: " + err;
        else { rescan(); app.editGraph = p; }
      }
      if (ImGui::IsItemHovered())
        ImGui::SetTooltip(fx ? "New node-graph effect in %s" : "New node-graph generator in %s", app.graphDir.string().c_str());
    }
    ImGui::EndPopup();
  }
  if (!libStatus_.empty()) ImGui::TextWrapped("%s", libStatus_.c_str());
  ImGui::BeginChild("browser", ImVec2(0, 0), ImGuiChildFlags_Borders);
  {
    const ImVec2 p0 = ImGui::GetWindowPos(), sz = ImGui::GetWindowSize();
    libRect_[0] = p0.x; libRect_[1] = p0.y; libRect_[2] = p0.x + sz.x; libRect_[3] = p0.y + sz.y;
  }
  struct Section { const char* title; LibKind kind; const char* empty; };
  const Section sections[] = {
      {"Media", LibKind::Movie, "No videos yet. Drop .mp4, .mov (Hap or H.264), .mkv, .avi or .wmv files here."},
      {"Generators", LibKind::Generator, "No generators. Put ISF shaders (.fs) in shaders/ or FFGL sources in plugins/."},
      {"Effects", LibKind::Effect, "No effects. Put ISF effects (.fs) in effects/ or FFGL effects in plugins/."},
      {"Mixers", LibKind::Mixer, "No FFGL mixers. Put FFGL mixer plugins (.dll) in plugins/."},
  };
  for (const auto& sec : sections) {
    // The folder a section's new folders go in, and whose empty folders it shows.
    const std::filesystem::path& primary = sec.kind == LibKind::Movie ? libDirs_.media : sec.kind == LibKind::Generator ? libDirs_.shaders
                                           : sec.kind == LibKind::Effect ? libDirs_.effects : libDirs_.plugins;
    size_t count = 0;
    for (auto& e : entries_) count += e.kind == sec.kind && matchesFilter(e.label, libFilter_);
    char title[64];
    std::snprintf(title, sizeof title, "%s (%zu)###sec%d", sec.title, count, static_cast<int>(sec.kind));
    const bool open = ImGui::CollapsingHeader(title, sec.kind == LibKind::Mixer ? 0 : ImGuiTreeNodeFlags_DefaultOpen);
    acceptFileMove("", comp, out);  // dropped on the section: back to the top of its folder
    if (ImGui::BeginPopupContextItem()) {
      if (ImGui::MenuItem("New folder...")) { newFolderParent_ = primary; openNewFolder_ = true; }
      if (ImGui::MenuItem("Show in Explorer")) showInExplorer(primary);
      ImGui::EndPopup();
    }
    if (!open) continue;
    if (sec.kind == LibKind::Mixer) ImGui::TextDisabled("Blend modes and transitions");
    if (!count && (*libFilter_ || sec.kind != LibKind::Movie || folders_.empty())) {
      ImGui::Indent();
      ImGui::TextDisabled("%s", *libFilter_ ? "No matches." : sec.empty);
      ImGui::Unindent();
    }
    if (*libFilter_) {  // searching: a flat list of matches with their folders
      for (size_t i = 0; i < entries_.size(); ++i)
        if (entries_[i].kind == sec.kind && matchesFilter(entries_[i].label, libFilter_)) drawLibraryEntry(i, app);
    } else {
      drawLibraryFolder(sec.kind, primary, "", comp, app, out);
    }
  }
  // New folder popup (from + Folder or a right-click).
  if (openNewFolder_) { ImGui::OpenPopup("New folder"); openNewFolder_ = false; newFolderName_[0] = 0; newFolderError_.clear(); }
  if (ImGui::BeginPopupModal("New folder", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
    ImGui::TextDisabled("In %s", newFolderParent_.string().c_str());
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    ImGui::SetNextItemWidth(320);
    const bool enter = ImGui::InputTextWithHint("##newfolder", "Folder name", newFolderName_, sizeof newFolderName_,
                                                ImGuiInputTextFlags_EnterReturnsTrue);
    if (!newFolderError_.empty()) ImGui::TextColored(ImVec4(1.f, 0.45f, 0.4f, 1.f), "%s", newFolderError_.c_str());
    if (ImGui::Button("Create", ImVec2(100, 0)) || enter) {
      std::string msg;
      if (!core::createLibraryFolder(newFolderParent_, newFolderName_, msg).empty()) {
        libStatus_ = msg;
        rescan();
        libraryChangedOnDisk();
        ImGui::CloseCurrentPopup();
      } else {
        newFolderError_ = msg;
      }
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel", ImVec2(100, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
  }
  spoutSenders_ = app.spoutSenders;
  cameras_ = app.cameras;
  ndiSources_ = app.ndiSources;
  const size_t live = spoutSenders_.size() + cameras_.size() + ndiSources_.size();
  char liveTitle[64];
  std::snprintf(liveTitle, sizeof liveTitle, "Live inputs (%zu)###seclive", live);
  if (ImGui::CollapsingHeader(liveTitle, ImGuiTreeNodeFlags_DefaultOpen)) {
    if (!live) { ImGui::Indent(); ImGui::TextDisabled("No cameras, Spout senders or NDI\xC2\xAE sources found."); ImGui::Unindent(); }
    auto liveRow = [&](const std::string& name, const char* tag, const char* payload, int id, const char* tip) {
      if (!matchesFilter(name, libFilter_)) return;
      ImGui::PushID(id);
      const float tagW = ImGui::CalcTextSize(tag).x;
      ImGui::Selectable(name.c_str(), false, 0, ImVec2(ImGui::GetContentRegionAvail().x - tagW - 8, 0));
      if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip);
      if (ImGui::BeginDragDropSource()) {
        ImGui::SetDragDropPayload(payload, name.c_str(), name.size() + 1);
        ImGui::Text("%s", name.c_str());
        ImGui::EndDragDropSource();
      }
      ImGui::SameLine(ImGui::GetContentRegionMax().x - tagW);
      ImGui::TextDisabled("%s", tag);
      ImGui::PopID();
    };
    for (size_t i = 0; i < cameras_.size(); ++i)
      liveRow(cameras_[i], "camera", kCameraPayload, static_cast<int>(30000 + i), "Camera or capture device. Drag onto a grid cell.");
    for (size_t i = 0; i < spoutSenders_.size(); ++i)
      liveRow(spoutSenders_[i], "Spout", kSpoutPayload, static_cast<int>(10000 + i), "Live Spout sender. Drag onto a grid cell.");
    for (size_t i = 0; i < ndiSources_.size(); ++i)
      liveRow(ndiSources_[i], "NDI\xC2\xAE", kNdiPayload, static_cast<int>(20000 + i),
              "Live NDI\xC2\xAE source. Drag onto a grid cell.\nNDI\xC2\xAE is a registered trademark of Vizrt NDI AB (https://ndi.video/).");
    if (!ndiSources_.empty()) ImGui::TextLinkOpenURL("About NDI\xC2\xAE: ndi.video", "https://ndi.video/");
  }
  ImGui::Spacing();
  ImGui::TextDisabled("Drop files here to add them to the library.");
  ImGui::EndChild();
}

void ControlPanel::drawPreviewAndOutput(const Engine& engine, render::Compositor& rc, AppState& app, std::vector<Command>& out) {
  const auto& comp = engine.composition();
  const float gap = ImGui::GetStyle().ItemSpacing.x;
  // Preview above output, each as wide as the column (smaller only if the window is too short).
  const float availW = ImGui::GetContentRegionAvail().x;
  const float aspect = static_cast<float>(comp.height) / static_cast<float>(std::max(1, comp.width));
  const float headerH = ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y;
  float w = availW, h = std::floor(w * aspect);
  const float maxH = std::max(110.f, (ImGui::GetContentRegionAvail().y - 330.f) / 2.f - headerH);
  if (h > maxH) { h = maxH; w = std::floor(h / aspect); }
  // Draws `tex` (srcW × srcH) fitted into a w × h frame on black; returns false if there is no texture.
  auto fitted = [&](GLuint tex, int srcW, int srcH, const char* id, ImU32 border) {
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::floor((availW - w) / 2));
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), IM_COL32(0, 0, 0, 255), 4.f);
    ImGui::InvisibleButton(id, ImVec2(w, h));
    bool drawn = false;
    if (tex && srcW > 0 && srcH > 0) {
      const float s = std::min(w / srcW, h / srcH), dw = srcW * s, dh = srcH * s;
      const ImVec2 a(p.x + (w - dw) / 2, p.y + (h - dh) / 2);
      dl->AddImage(texId(tex), a, ImVec2(a.x + dw, a.y + dh), ImVec2(0, 1), ImVec2(1, 0));
      drawn = true;
    }
    dl->AddRect(p, ImVec2(p.x + w, p.y + h), border, 4.f, 0, 1.5f);
    return drawn;
  };

  // ---- Preview: the clicked library file, or the selected grid clip, playing on its own.
  const bool selIsClip = selection_.kind == Target::Kind::Clip;
  if (selIsClip && (selection_.layer != lastSelLayer_ || selection_.column != lastSelColumn_)) previewFrom_ = PreviewFrom::Grid;
  lastSelLayer_ = selIsClip ? selection_.layer : -1;
  lastSelColumn_ = selIsClip ? selection_.column : -1;
  const Clip* pc = nullptr;
  if (previewFrom_ == PreviewFrom::Library && previewClip_) pc = &*previewClip_;
  else if (previewFrom_ == PreviewFrom::Grid && selIsClip) pc = comp.clipAt(selection_.layer, selection_.column);
  const uint64_t key = !pc ? 0 : previewFrom_ == PreviewFrom::Grid ? pc->id : std::hash<std::wstring>{}(previewPath_.native()) | 1;
  if (key != previewKey_) { previewKey_ = key; previewStart_ = ImGui::GetTime(); }
  ImGui::BeginGroup();
  ImGui::TextDisabled("PREVIEW");
  if (pc) {
    ImGui::SameLine();
    ImGui::TextUnformatted(pc->name.c_str());
  }
  const double t = (ImGui::GetTime() - previewStart_) * std::max(0.f, core::evaluate1(pc ? pc->speed : comp.master, app.mod));
  const GLuint ptex = pc ? rc.renderPreview(*pc, t) : 0;
  if (!fitted(ptex, rc.previewWidth(), rc.previewHeight(), "##preview", ImGui::GetColorU32(ImGuiCol_Border))) {
    const ImVec2 r0 = ImGui::GetItemRectMin();
    const char* hint = pc ? (rc.errorFor(render::Compositor::kPreviewClipId).empty() ? "Loading..." : "Can't play this file")
                          : "Click a library file or a clip\nto preview it here";
    ImGui::GetWindowDrawList()->AddText(ImVec2(r0.x + 8, r0.y + 8), IM_COL32(150, 150, 150, 255), hint);
  }
  if (pc && ImGui::IsItemHovered()) {
    const std::string err = rc.errorFor(render::Compositor::kPreviewClipId);
    ImGui::SetTooltip("%s\n%s%s", pc->source.path.string().c_str(),
                      previewFrom_ == PreviewFrom::Library ? "Library file: drag it from the library onto a grid cell to use it"
                                                           : "Selected clip (not live): fire it to send it to the output",
                      err.empty() ? "" : ("\n" + err).c_str());
  }
  // Preview sound: volume, and whether it stays muted while the output plays sound.
  {
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::floor((availW - w) / 2));
    const float x0 = ImGui::GetCursorPosX();
    ImGui::AlignTextToFramePadding();
    const bool muted = app.previewMutedByOutput && app.previewHasSound;
    ImGui::TextDisabled("Sound");
    ImGui::SameLine();
    const float checkW = ImGui::CalcTextSize("Mute while output plays").x + ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x;
    ImGui::SetNextItemWidth(std::max(60.f, w - (ImGui::GetCursorPosX() - x0) - checkW - ImGui::GetStyle().ItemSpacing.x));
    if (muted) ImGui::BeginDisabled();
    ImGui::SliderFloat("##prevvol", &app.previewVolume, 0.f, 1.f,
                       muted ? "muted: output playing" : app.previewVolume <= 0.f ? "Muted" : "Vol %.2f");
    if (muted) ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
      ImGui::SetTooltip("%s", muted ? "The output is playing sound, so the preview is muted.\nUntick \"Mute while output plays\" to hear both."
                                    : !app.previewHasSound ? "Preview volume (this clip has no sound)" : "Preview volume");
    ImGui::SameLine();
    ImGui::Checkbox("Mute while output plays", &app.previewAutoMute);
    if (ImGui::IsItemHovered())
      ImGui::SetTooltip("On: the preview is heard only while no output clip is playing sound,\nso preview and output sounds never mix.");
  }
  ImGui::EndGroup();
  ImGui::Spacing();

  // ---- Output: what the audience sees (also on a monitor when fullscreen).
  const auto& screens = comp.output.screens;
  if (outputView_ >= static_cast<int>(screens.size())) outputView_ = -1;
  ImGui::BeginGroup();
  ImGui::TextDisabled("OUTPUT");
  ImGui::SameLine();
  if (!screens.empty()) {
    ImGui::SetNextItemWidth(std::min(220.f, availW - ImGui::CalcTextSize("OUTPUT").x - gap));
    const std::string cur = outputView_ < 0 ? "Composition" : screens[static_cast<size_t>(outputView_)].name;
    if (ImGui::BeginCombo("##outview", cur.c_str())) {
      if (ImGui::Selectable("Composition", outputView_ < 0)) outputView_ = -1;
      for (int i = 0; i < static_cast<int>(screens.size()); ++i)
        if (ImGui::Selectable(screens[static_cast<size_t>(i)].name.c_str(), i == outputView_)) outputView_ = i;
      ImGui::EndCombo();
    }
  } else {
    ImGui::TextDisabled("%dx%d", comp.width, comp.height);
  }
  bool shown;
  const ImU32 live = app.fullscreen ? IM_COL32(235, 90, 70, 255) : IM_COL32(230, 120, 60, 200);  // the live picture: warm frame
  if (outputView_ < 0) shown = fitted(rc.finalTexture(), rc.width(), rc.height(), "##output", live);
  else shown = fitted(rc.screenTexture(static_cast<size_t>(outputView_)), rc.screenWidth(static_cast<size_t>(outputView_)),
                      rc.screenHeight(static_cast<size_t>(outputView_)), "##output", live);
  (void)shown;
  if (ImGui::IsItemClicked()) selection_ = Target::composition();
  if (ImGui::IsItemHovered())
    ImGui::SetTooltip("Live output. Click to edit the composition's effects; drop an effect here to add it.\n%s",
                      app.fullscreen ? "Also fullscreen on a monitor." : "Use Fullscreen to send it to a monitor or projector.");
  dropEffectTarget(Target::composition(), out);
  ImGui::EndGroup();
}

void ControlPanel::dropEffectTarget(const Target& target, std::vector<Command>& out) {
  if (!ImGui::BeginDragDropTarget()) return;
  if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kFilePayload)) {
    size_t idx;
    std::memcpy(&idx, p->Data, sizeof idx);
    if (idx < entries_.size() && entries_[idx].kind == LibKind::Effect) {
      out.push_back(AddEffect{target, entries_[idx].path});
      selection_ = target;
    }
  }
  ImGui::EndDragDropTarget();
}

void ControlPanel::drawGrid(const Engine& engine, render::Compositor& rc, std::vector<Command>& out) {
  const auto& comp = engine.composition();
  hoveredLayer_ = hoveredColumn_ = -1;
  const int nLayers = static_cast<int>(comp.layers.size());
  const int nCols = static_cast<int>(comp.columns.size());
  auto pendingFor = [&](int layer, int column) {
    for (auto& p : engine.pending())
      if (p.column == column && (p.layer == layer || (p.layer < 0 && comp.clipAt(layer, column)))) return true;
    return false;
  };
  const bool blink = std::fmod(engine.beats(), 0.5) < 0.25;

  // Deck tabs: each deck is its own set of columns and clips.
  ImGui::AlignTextToFramePadding();
  ImGui::TextDisabled("Decks");
  for (int d = 0; d < static_cast<int>(comp.decks.size()); ++d) {
    ImGui::SameLine();
    ImGui::PushID(5000 + d);
    const bool activeDeck = d == comp.activeDeck;
    if (activeDeck) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.15f, 0.55f, 0.95f, 1));
    if (ImGui::Button(comp.decks[static_cast<size_t>(d)].name.c_str()) && !learnClick({control::ActionKind::SelectDeck, -1, d, {}}))
      out.push_back(SelectDeck{d});
    if (activeDeck) ImGui::PopStyleColor();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Switch deck: playing clips keep playing until you trigger something else. Right-click to rename or remove.");
    if (ImGui::BeginPopupContextItem("deckctx")) {
      if (ImGui::IsWindowAppearing()) std::snprintf(deckName_, sizeof deckName_, "%s", comp.decks[static_cast<size_t>(d)].name.c_str());
      ImGui::SetNextItemWidth(160);
      if (ImGui::InputText("##deckname", deckName_, sizeof deckName_, ImGuiInputTextFlags_EnterReturnsTrue)) {
        out.push_back(RenameDeck{d, deckName_});
        ImGui::CloseCurrentPopup();
      }
      ImGui::SameLine();
      if (ImGui::Button("Rename")) { out.push_back(RenameDeck{d, deckName_}); ImGui::CloseCurrentPopup(); }
      ImGui::BeginDisabled(comp.decks.size() < 2);
      if (ImGui::MenuItem("Remove deck")) out.push_back(RemoveDeck{d});
      ImGui::EndDisabled();
      ImGui::EndPopup();
    }
    ImGui::PopID();
  }
  ImGui::SameLine();
  if (ImGui::SmallButton("+ Deck")) out.push_back(AddDeck{""});

  // Column trigger row.
  ImGui::Dummy(ImVec2(kLayerPanelW, 0));
  for (int c = 0; c < nCols; ++c) {
    ImGui::SameLine();
    ImGui::PushID(c);
    if (ImGui::Button(comp.columns[static_cast<size_t>(c)].name.c_str(), ImVec2(kCellW, 0)) &&
        !learnClick({control::ActionKind::TriggerColumn, -1, c, {}}))
      out.push_back(TriggerColumn{c});
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Trigger every clip in this column (key %d)", c + 1);
    ImGui::PopID();
  }

  // Layers, top of the stack first.
  for (int li = nLayers - 1; li >= 0; --li) {
    const auto& layer = comp.layers[static_cast<size_t>(li)];
    ImGui::PushID(imId(layer.id));

    const bool layerSelected = selection_.kind == Target::Kind::Layer && selection_.layer == li;
    if (layerSelected) ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.12f, 0.17f, 0.26f, 1));
    // Compact spacing so the layer's three rows fit the height of a clip cell.
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6, 4));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(6, 1));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(6, 3));
    ImGui::BeginChild("lp", ImVec2(kLayerPanelW, kCellH + 6), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar);
    if (ImGui::Selectable(layer.name.c_str(), layerSelected, 0, ImVec2(kLayerPanelW - 118, 0))) selection_ = Target::ofLayer(li);
    if (!layer.effects.empty()) { ImGui::SameLine(); ImGui::TextDisabled("fx%zu", layer.effects.size()); }
    if (layer.activeColumn == kHeld && layer.held) {
      ImGui::SameLine();
      ImGui::TextColored(ImVec4(0.15f, 0.55f, 0.95f, 1), ">");
      if (ImGui::IsItemHovered()) ImGui::SetTooltip("Still playing \"%s\" from another deck", layer.held->name.c_str());
    }
    ImGui::SameLine(kLayerPanelW - 62);
    if (ImGui::SmallButton("X") && !learnClick({control::ActionKind::ClearLayer, li, -1, {}})) out.push_back(ClearLayer{li});
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Clear layer");
    ImGui::SameLine();
    const bool bypass = layer.bypassed;
    if (bypass) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.7f, 0.2f, 0.2f, 1));
    if (ImGui::SmallButton("B")) out.push_back(SetLayerBypass{li, !bypass});
    if (bypass) ImGui::PopStyleColor();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Bypass layer");
    // Opacity (picture) and volume (sound) side by side; a modulated one shows its source.
    const float rowW = kLayerPanelW - 16, gapX = ImGui::GetStyle().ItemSpacing.x;
    const float opW = std::floor((rowW - gapX) * 0.58f), volW = rowW - gapX - opW;
    if (layer.opacity.phase.kind != PhaseKind::Manual) {
      char buf[48];
      std::snprintf(buf, sizeof buf, "Op: %s", phaseKindName(layer.opacity.phase.kind));
      if (ImGui::Button(buf, ImVec2(opW, 0))) selection_ = Target::ofLayer(li);
    } else {
      float op = layer.opacity.value[0];
      ImGui::SetNextItemWidth(opW);
      if (ImGui::SliderFloat("##op", &op, 0.f, 1.f, "Opacity %.2f")) out.push_back(SetLayerOpacity{li, op});
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Opacity: how much of the layer's picture shows (not its sound)");
    ImGui::SameLine();
    if (layer.volume.phase.kind != PhaseKind::Manual) {
      char buf[48];
      std::snprintf(buf, sizeof buf, "Vol: %s", phaseKindName(layer.volume.phase.kind));
      if (ImGui::Button(buf, ImVec2(volW, 0))) selection_ = Target::ofLayer(li);
    } else {
      float vol = layer.volume.value[0];
      ImGui::SetNextItemWidth(volW);
      if (ImGui::SliderFloat("##vol", &vol, 0.f, 1.f, vol <= 0.f ? "Muted" : "Vol %.2f")) out.push_back(setParam1(layer.volume.id, vol));
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Volume: how loud the layer's movie clips play (independent of opacity)");
    ImGui::SetNextItemWidth(kLayerPanelW - 76);
    const std::string blendLabel = layer.blendPlugin.empty() ? blendModeName(layer.blend) : "FFGL: " + layer.blendPlugin.stem().string();
    if (ImGui::BeginCombo("##blend", blendLabel.c_str())) {
      for (int m = 0; m < static_cast<int>(BlendMode::Count); ++m)
        if (ImGui::Selectable(blendModeName(static_cast<BlendMode>(m)), layer.blendPlugin.empty() && m == static_cast<int>(layer.blend))) {
          if (!layer.blendPlugin.empty()) out.push_back(SetLayerBlendPlugin{li, {}});
          out.push_back(SetLayerBlend{li, static_cast<BlendMode>(m)});
        }
      bool anyMixer = false;
      for (const auto& e : entries_) {
        if (e.kind != LibKind::Mixer) continue;
        if (!anyMixer) ImGui::SeparatorText("FFGL mixers");
        anyMixer = true;
        if (ImGui::Selectable(e.label.c_str(), layer.blendPlugin == e.path)) out.push_back(SetLayerBlendPlugin{li, e.path});
      }
      ImGui::EndCombo();
    }
    if (!layer.blendPlugin.empty() && ImGui::IsItemHovered()) {
      const std::string err = rc.mixerError(layer.id);
      ImGui::SetTooltip("FFGL mixer %s%s%s\nIts parameters are under the layer (layers/%d/blend/...)", layer.blendPlugin.string().c_str(),
                        err.empty() ? "" : "\nCan't be used: ", err.c_str(), li + 1);
    }
    ImGui::SameLine();
    if (layer.solo) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.9f, 0.75f, 0.1f, 1));
    if (ImGui::SmallButton("S")) out.push_back(SetLayerSolo{li, !layer.solo});
    if (layer.solo) ImGui::PopStyleColor();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Solo: while any layer is solo, only solo layers show");
    ImGui::SameLine();
    const char* side = layer.crossfade == CrossfadeSide::A ? "A" : layer.crossfade == CrossfadeSide::B ? "B" : "-";
    if (ImGui::SmallButton((std::string(side) + "##xf").c_str()))
      out.push_back(SetLayerCrossfade{li, static_cast<CrossfadeSide>((static_cast<int>(layer.crossfade) + 1) % 3)});
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Crossfader side: - (unaffected) / A / B. Click to cycle.");
    if (const LayerGroup* g = comp.groupById(layer.group)) {
      ImGui::SameLine();
      ImGui::TextDisabled("%s", g->name.c_str());
    }
    ImGui::EndChild();
    ImGui::PopStyleVar(3);
    if (layerSelected) ImGui::PopStyleColor();
    dropEffectTarget(Target::ofLayer(li), out);

    for (int c = 0; c < nCols; ++c) {
      ImGui::SameLine();
      ImGui::PushID(c);
      const auto& slot = layer.clips[static_cast<size_t>(c)];
      const bool active = layer.activeColumn == c;
      const bool pending = pendingFor(li, c);
      const bool selected = selection_.kind == Target::Kind::Clip && selection_.layer == li && selection_.column == c;
      int pushed = 0;
      if (active) { ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.15f, 0.55f, 0.95f, 1)); ++pushed; }
      else if (pending && blink) { ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.85f, 0.65f, 0.1f, 1)); ++pushed; }
      bool clicked;
      if (slot) {
        const GLuint thumb = rc.thumbnail(*slot);
        const std::string err = rc.errorFor(slot->id);
        if (thumb) {
          // The button is the image plus its padding on both sides: pin the padding so the cell is
          // exactly kCellW × kCellH whatever the theme, and lines up with the column buttons.
          constexpr float kPad = 4;
          ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(kPad, kPad));
          clicked = ImGui::ImageButton("cell", texId(thumb), ImVec2(kCellW - 2 * kPad, kCellH - 2 * kPad), ImVec2(0, 1), ImVec2(1, 0),
                                       ImVec4(0, 0, 0, 1), active ? ImVec4(1, 1, 1, 1) : ImVec4(0.8f, 0.8f, 0.8f, 1));
          ImGui::PopStyleVar();
        } else {
          clicked = ImGui::Button(err.empty() ? (slot->name + "\n(loading)").c_str() : (slot->name + "\n(error)").c_str(),
                                  ImVec2(kCellW, kCellH));
        }
        if (selected)
          ImGui::GetWindowDrawList()->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(),
                                              ImGui::GetColorU32(ImVec4(1, 1, 1, 0.9f)), 0.f, 0, 2.f);
        if (ImGui::IsItemHovered())
          ImGui::SetTooltip("%s\n%s%s%s%s", slot->name.c_str(), slot->source.path.string().c_str(),
                            slot->effects.empty() ? "" : "\n(has effects)", err.empty() ? "" : "\n\n", err.c_str());
        if (ImGui::BeginPopupContextItem("ctx")) {
          if (ImGui::MenuItem("Remove clip")) out.push_back(RemoveClip{li, c});
          ImGui::EndPopup();
        }
        if (ImGui::BeginDragDropSource()) {
          CellRef ref{li, c};
          ImGui::SetDragDropPayload(kCellPayload, &ref, sizeof ref);
          ImGui::Text("Move %s", slot->name.c_str());
          ImGui::EndDragDropSource();
        }
      } else {
        if (ImGui::Button("##empty", ImVec2(kCellW, kCellH))) out.push_back(ClearLayer{li});  // empty cell stops the layer
        clicked = false;
      }
      ImGui::PopStyleColor(pushed);
      if (clicked && !learnClick({control::ActionKind::TriggerClip, li, c, {}})) {
        out.push_back(TriggerClip{li, c});
        selection_ = Target::ofClip(li, c);
      }
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)) { hoveredLayer_ = li; hoveredColumn_ = c; }

      if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kFilePayload)) {
          size_t idx;
          std::memcpy(&idx, p->Data, sizeof idx);
          if (idx < entries_.size()) {
            const auto& e = entries_[idx];
            if (e.kind == LibKind::Effect) {
              if (slot) { out.push_back(AddEffect{Target::ofClip(li, c), e.path}); selection_ = Target::ofClip(li, c); }
            } else {
              out.push_back(AssignClip{li, c, {e.kind == LibKind::Movie ? SourceKind::Movie : SourceKind::Generator, e.path}, ""});
            }
          }
        }
        if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kSpoutPayload)) {
          const std::string name(static_cast<const char*>(p->Data));
          out.push_back(AssignClip{li, c, {SourceKind::Spout, std::filesystem::path(reinterpret_cast<const char8_t*>(name.c_str()))},
                                   "Spout: " + name});
        }
        if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kCameraPayload)) {
          const std::string name(static_cast<const char*>(p->Data));
          out.push_back(AssignClip{li, c, {SourceKind::Camera, std::filesystem::path(reinterpret_cast<const char8_t*>(name.c_str()))},
                                   "Camera: " + name});
        }
        if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kNdiPayload)) {
          const std::string name(static_cast<const char*>(p->Data));
          out.push_back(AssignClip{li, c, {SourceKind::Ndi, std::filesystem::path(reinterpret_cast<const char8_t*>(name.c_str()))},
                                   "NDI: " + name});
        }
        if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kCellPayload)) {
          CellRef ref;
          std::memcpy(&ref, p->Data, sizeof ref);
          out.push_back(MoveClip{ref.layer, ref.column, li, c});
        }
        ImGui::EndDragDropTarget();
      }
      ImGui::PopID();
    }
    ImGui::PopID();
  }
  ImGui::TextDisabled("Click a clip to play + select · click an empty cell to stop the layer · drag to move · right-click to remove");
}

void ControlPanel::drawEffects(const Engine& engine, render::Compositor& rc, const Target& target, const ModContext& mod,
                               std::vector<Command>& out) {
  const auto* chain = engine.effectsOf(target);
  if (!chain) return;
  ImGui::SeparatorText("Effects");
  for (size_t i = 0; i < chain->size(); ++i) {
    const Effect& e = (*chain)[i];
    ImGui::PushID(imId(e.id));
    bool on = !e.bypassed;
    if (ImGui::Checkbox("##on", &on)) out.push_back(SetEffectBypass{e.id, !on});
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Enable / bypass");
    ImGui::SameLine();
    const bool open = ImGui::CollapsingHeader(e.name.c_str(), ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_AllowOverlap);
    ImGui::SameLine(ImGui::GetContentRegionMax().x - 78);
    ImGui::BeginDisabled(i == 0);
    if (ImGui::ArrowButton("##up", ImGuiDir_Up)) out.push_back(MoveEffect{e.id, -1});
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(i + 1 == chain->size());
    if (ImGui::ArrowButton("##down", ImGuiDir_Down)) out.push_back(MoveEffect{e.id, 1});
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::SmallButton("X")) out.push_back(RemoveEffect{e.id});
    if (open) {
      const std::string err = rc.errorFor(e.id);
      if (!err.empty()) ImGui::TextColored(ImVec4(1, 0.4f, 0.4f, 1), "%s", err.c_str());
      if (core::isGraphFile(e.path) && ImGui::SmallButton("Edit graph") && app_) app_->editGraph = e.path;
      drawParamRow(e.mix, mod, out);
      for (auto& p : e.params) drawParamRow(p, mod, out);
    }
    ImGui::PopID();
  }
  // Add from library.
  ImGui::SetNextItemWidth(220);
  if (ImGui::BeginCombo("##addfx", "+ Add effect")) {
    for (auto& entry : entries_)
      if (entry.kind == LibKind::Effect && ImGui::Selectable(entry.label.c_str()))
        out.push_back(AddEffect{target, entry.path});
    ImGui::EndCombo();
  }
}

void ControlPanel::drawProperties(const Engine& engine, render::Compositor& rc, const ModContext& mod,
                                  std::vector<Command>& out) {
  const auto& comp = engine.composition();
  switch (selection_.kind) {
    case Target::Kind::Composition:
      ImGui::TextDisabled("COMPOSITION");
      drawParamRow(comp.master, mod, out);
      drawParamRow(comp.crossfader, mod, out);
      {
        int curve = static_cast<int>(comp.crossfadeCurve);
        ImGui::SetNextItemWidth(200);
        if (ImGui::Combo("Crossfade curve", &curve, "Linear\0Constant power\0")) out.push_back(SetCrossfadeCurve{static_cast<CrossfadeCurve>(curve)});
      }
      break;
    case Target::Kind::Layer: {
      const int li = selection_.layer;
      const auto& l = comp.layers[static_cast<size_t>(li)];
      ImGui::TextDisabled("LAYER  %s", l.name.c_str());
      drawParamRow(l.opacity, mod, out);
      drawParamRow(l.volume, mod, out);
      if (!l.blendPlugin.empty()) {
        ImGui::SeparatorText(("Blend: " + l.blendPlugin.stem().string()).c_str());
        if (const std::string err = rc.mixerError(l.id); !err.empty()) ImGui::TextColored(ImVec4(1.f, 0.45f, 0.4f, 1.f), "%s", err.c_str());
        for (const auto& p : l.blendParams) drawParamRow(p, mod, out);
        if (l.blendParams.empty()) ImGui::TextDisabled("(this mixer has no parameters)");
      }
      ImGui::SeparatorText("Group");
      {
        const LayerGroup* g = comp.groupById(l.group);
        ImGui::SetNextItemWidth(200);
        if (ImGui::BeginCombo("##group", g ? g->name.c_str() : "No group")) {
          if (ImGui::Selectable("No group", !g)) out.push_back(SetLayerGroup{li, 0});
          for (auto& grp : comp.groups)
            if (ImGui::Selectable(grp.name.c_str(), g && g->id == grp.id)) out.push_back(SetLayerGroup{li, grp.id});
          if (ImGui::Selectable("+ New group")) out.push_back(GroupLayers{{li}, ""});
          ImGui::EndCombo();
        }
        if (g) {
          ImGui::SameLine();
          bool gb = g->bypassed;
          if (ImGui::Checkbox("Bypass group", &gb)) out.push_back(SetGroupBypass{g->id, gb});
          ImGui::SameLine();
          if (ImGui::SmallButton("Ungroup all")) out.push_back(RemoveGroup{g->id});
          drawParamRow(g->opacity, mod, out);
        }
      }
      ImGui::SeparatorText("Transition & autopilot");
      float tr = l.transitionSeconds;
      ImGui::SetNextItemWidth(220);
      if (ImGui::SliderFloat("Transition", &tr, 0.f, 5.f, tr <= 0.f ? "cut" : "%.2f s")) out.push_back(SetLayerTransition{li, tr});
      ImGui::SameLine();
      ImGui::SetNextItemWidth(120);
      {
        TransitionStyle st = l.transitionStyle;
        std::filesystem::path plug = l.transitionPlugin;
        if (transitionCombo("##trstyle", st, plug, entries_)) {
          if (plug != l.transitionPlugin) out.push_back(SetLayerTransitionPlugin{li, plug});
          if (plug.empty() && st != l.transitionStyle) out.push_back(SetLayerTransitionStyle{li, st});
        }
      }
      if (ImGui::IsItemHovered())
        ImGui::SetTooltip("How this layer changes clips over its transition time (clips can have their own).\nFFGL mixer plugins in the library can be transitions too.");
      Autopilot ap = l.autopilot;
      bool apChanged = false;
      ImGui::SetNextItemWidth(140);
      if (ImGui::BeginCombo("Autopilot", autopilotModeName(ap.mode))) {
        for (int m = 0; m < static_cast<int>(AutopilotMode::Count); ++m)
          if (ImGui::Selectable(autopilotModeName(static_cast<AutopilotMode>(m)), m == static_cast<int>(ap.mode))) {
            ap.mode = static_cast<AutopilotMode>(m);
            apChanged = true;
          }
        ImGui::EndCombo();
      }
      if (ap.mode != AutopilotMode::Off) {
        ImGui::SameLine();
        ImGui::SetNextItemWidth(110);
        apChanged |= ImGui::DragFloat("##apamt", &ap.amount, 0.25f, 0.25f, 600.f, ap.inBeats ? "every %.2f beats" : "every %.2f s");
        ImGui::SameLine();
        apChanged |= ImGui::Checkbox("in beats", &ap.inBeats);
      }
      if (apChanged) out.push_back(SetAutopilot{li, ap});
      break;
    }
    case Target::Kind::Clip: {
      const int li = selection_.layer, ci = selection_.column;
      const Clip* c = comp.clipAt(li, ci);
      if (!c) return;
      const Layer& layer = comp.layers[static_cast<size_t>(li)];
      ImGui::TextDisabled("CLIP  %s  (%s, %s)", c->name.c_str(), layer.name.c_str(),
                          comp.columns[static_cast<size_t>(ci)].name.c_str());
      // Transport.
      const bool playing = layer.activeColumn == ci;
      const double playhead = playing ? rc.playhead(layer.id) : 0.0;
      const double duration = rc.clipDuration(*c);
      ImGui::SetNextItemWidth(170);
      if (ImGui::BeginCombo("##playmode", playModeName(c->playMode))) {
        for (int m = 0; m < static_cast<int>(PlayMode::Count); ++m)
          if (ImGui::Selectable(playModeName(static_cast<PlayMode>(m)), m == static_cast<int>(c->playMode)))
            out.push_back(SetClipPlayMode{li, ci, static_cast<PlayMode>(m)});
        ImGui::EndCombo();
      }
      ImGui::SameLine();
      bool rev = c->reverse;
      if (ImGui::Checkbox("Reverse", &rev)) out.push_back(SetClipReverse{li, ci, rev});
      ImGui::SameLine();
      if (duration > 0) ImGui::TextDisabled("  %s %.2f / %.2f s", playing ? "playing" : "stopped", std::fmod(std::max(0.0, playhead), duration), duration);
      else ImGui::TextDisabled("  %s %.2f s", playing ? "playing" : "stopped", playhead);
      drawParamRow(c->speed, mod, out);
      if (c->source.kind == SourceKind::Movie && c->volume.id) drawParamRow(c->volume, mod, out);
      // Timecode chase: the playhead follows incoming LTC.
      {
        bool chase = c->chaseTimecode;
        if (ImGui::Checkbox("Chase timecode", &chase)) out.push_back(SetClipChase{li, ci, chase, c->chaseStart});
        if (ImGui::IsItemHovered())
          ImGui::SetTooltip("The playhead follows incoming LTC (Composition > Timecode) instead of running freely.\nClip time 0 is at the start timecode; without a signal the clip holds its frame.");
        if (chase) {
          ImGui::SameLine();
          ImGui::TextUnformatted("from");
          ImGui::SameLine();
          char tc[16];
          std::snprintf(tc, sizeof tc, "%s", formatTimecode(c->chaseStart).c_str());
          ImGui::SetNextItemWidth(110);
          if (ImGui::InputText("##chasestart", tc, sizeof tc, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CharsNoBlank))
            if (auto t = parseTimecode(tc)) out.push_back(SetClipChase{li, ci, true, *t});
          const std::string tcNow = app_ ? app_->control.timecode : std::string();
          ImGui::SameLine();
          ImGui::BeginDisabled(tcNow.empty());
          if (ImGui::SmallButton("Set to current"))
            if (auto t = parseTimecode(tcNow)) out.push_back(SetClipChase{li, ci, true, *t});
          ImGui::EndDisabled();
          if (app_ && !app_->control.readTimecode) {
            ImGui::SameLine();
            ImGui::TextDisabled("(LTC input is off)");
          }
        }
      }
      // Camera / capture card: which of its formats to capture in (per device, shared by its clips).
      if (c->source.kind == SourceKind::Camera) {
        const std::string dev = c->source.path.string();
        const video::CameraStatus st = video::cameraStatus(dev);
        const video::CameraMode cur = video::cameraMode(dev);
        ImGui::SetNextItemWidth(220);
        if (ImGui::BeginCombo("Camera mode", video::describe(cur).c_str())) {
          if (ImGui::Selectable("Automatic", cur.automatic())) { video::setCameraMode(dev, {}); if (app_) app_->cameraModesChanged = true; }
          for (const auto& m : st.modes)
            if (ImGui::Selectable(video::describe(m).c_str(), m == cur)) { video::setCameraMode(dev, m); if (app_) app_->cameraModesChanged = true; }
          if (st.modes.empty()) ImGui::TextDisabled("(the modes show once the camera is open)");
          ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered())
          ImGui::SetTooltip("Automatic picks the largest picture up to 1920x1080, then the highest rate.\n"
                            "Changing it restarts this device for every clip that uses it.");
        if (st.open) {
          ImGui::SameLine();
          ImGui::TextDisabled("%dx%d, %.1f fps", st.width, st.height, st.fps);
        } else if (!st.error.empty()) {
          ImGui::SameLine();
          ImGui::TextColored(ImVec4(1.f, 0.45f, 0.4f, 1.f), "%s", st.error.c_str());
        }
      }
      // Transition into this clip: the layer's, or its own time and style.
      {
        bool own = c->ownTransition;
        float secs = c->transitionSeconds;
        TransitionStyle style = c->transitionStyle;
        std::filesystem::path plugin = c->transitionPlugin;
        bool changed = ImGui::Checkbox("Own transition", &own);
        if (ImGui::IsItemHovered())
          ImGui::SetTooltip("Use this time and style when this clip is fired, instead of the layer's (%s, %s)",
                            layer.transitionSeconds > 0.f ? (std::to_string(layer.transitionSeconds).substr(0, 4) + " s").c_str() : "cut",
                            layer.transitionPlugin.empty() ? transitionStyleName(layer.transitionStyle)
                                                           : layer.transitionPlugin.stem().string().c_str());
        if (own) {
          ImGui::SameLine();
          ImGui::SetNextItemWidth(130);
          changed |= ImGui::SliderFloat("##ctr", &secs, 0.f, 5.f, secs <= 0.f ? "cut" : "%.2f s");
          ImGui::SameLine();
          ImGui::SetNextItemWidth(120);
          changed |= transitionCombo("##ctrstyle", style, plugin, entries_);
        }
        if (changed) out.push_back(SetClipTransition{li, ci, own, secs, style, plugin});
      }
      if (c->source.kind == SourceKind::Generator && core::isGraphFile(c->source.path)) {
        if (ImGui::SmallButton("Edit graph") && app_) app_->editGraph = c->source.path;
        const std::string err = rc.errorFor(c->id);
        if (!err.empty()) { ImGui::SameLine(); ImGui::TextColored(ImVec4(1, 0.4f, 0.4f, 1), "%s", err.c_str()); }
      }
      // Cue points: Set stores the current playhead; Go plays from it.
      ImGui::AlignTextToFramePadding();
      ImGui::TextUnformatted("Cues");
      for (int q = 0; q < kCueSlots; ++q) {
        ImGui::SameLine(q == 0 ? 120.f : 0.f);
        ImGui::PushID(q);
        const bool set = c->cues[q] >= 0;
        char label[32];
        std::snprintf(label, sizeof label, set ? "Go %d (%.1fs)" : "Set %d", q + 1, c->cues[q]);
        if (ImGui::Button(label)) {
          if (set) out.push_back(JumpToCue{li, ci, q});
          else out.push_back(SetCue{li, ci, q, duration > 0 ? std::fmod(std::max(0.0, playhead), duration) : playhead});
        }
        if (set && ImGui::BeginPopupContextItem("cuectx")) {
          if (ImGui::MenuItem("Set to playhead")) out.push_back(SetCue{li, ci, q, duration > 0 ? std::fmod(std::max(0.0, playhead), duration) : playhead});
          if (ImGui::MenuItem("Clear")) out.push_back(SetCue{li, ci, q, -1});
          ImGui::EndPopup();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip(set ? "Play from this cue (right-click to reset or clear)" : "Store the current playhead");
        ImGui::PopID();
      }
      if (!c->params.empty()) ImGui::SeparatorText("Source");
      for (auto& p : c->params) drawParamRow(p, mod, out);
      break;
    }
  }
  drawEffects(engine, rc, selection_, mod, out);
}

void ControlPanel::drawControl(const Engine& engine, ControlState& cs, std::vector<Command>& out) {
  if (!cs.router) { ImGui::TextDisabled("Control unavailable"); return; }
  control::Router& r = *cs.router;
  ImGui::BeginChild("control", ImVec2(0, 0), ImGuiChildFlags_Borders);

  // --- MIDI ports ---
  ImGui::SeparatorText("MIDI");
  auto portCombo = [](const char* label, const std::vector<std::string>& names, int& index) {
    bool changed = false;
    const char* preview = index >= 0 && index < static_cast<int>(names.size()) ? names[static_cast<size_t>(index)].c_str() : "(none)";
    ImGui::SetNextItemWidth(-60);
    if (ImGui::BeginCombo(label, preview)) {
      if (ImGui::Selectable("(none)", index < 0)) { index = -1; changed = true; }
      for (int i = 0; i < static_cast<int>(names.size()); ++i)
        if (ImGui::Selectable(names[static_cast<size_t>(i)].c_str(), i == index)) { index = i; changed = true; }
      ImGui::EndCombo();
    }
    return changed;
  };
  cs.midiRequested |= portCombo("In", cs.midiIns, cs.midiIn);
  cs.midiRequested |= portCombo("Out", cs.midiOuts, cs.midiOut);
  if (cs.midiIns.empty()) ImGui::TextDisabled("No MIDI inputs found. Connect a controller and restart.");
  ImGui::Checkbox("Follow MIDI clock", &cs.followMidiClock);
  if (ImGui::IsItemHovered()) ImGui::SetTooltip("Take the tempo from the MIDI input's clock (24 ppq); MIDI Start resyncs the bar.");
  if (cs.followMidiClock) { ImGui::SameLine(); ImGui::TextDisabled("%s", cs.midiClockStatus.c_str()); }
  if (!cs.midiStatus.empty()) ImGui::TextDisabled("%s", cs.midiStatus.c_str());

  // --- Ableton Link ---
  ImGui::SeparatorText("Ableton Link");
  ImGui::Checkbox("Link", &cs.link);
  if (ImGui::IsItemHovered())
    ImGui::SetTooltip("Share tempo and beat phase with Link apps on the network (DAWs, DJ software).\nWhile on, the Link session sets the tempo; changing the BPM here changes it for everyone.");
  if (cs.link) {
    ImGui::SameLine();
    if (cs.linkPeers == 0) ImGui::TextDisabled("no peers yet");
    else ImGui::TextColored(ImVec4(1, 0.7f, 0.28f, 1), "%d %s", cs.linkPeers, cs.linkPeers == 1 ? "peer" : "peers");
  }

  // --- OSC ---
  ImGui::SeparatorText("OSC");
  cs.oscRequested |= ImGui::Checkbox("Enabled", &cs.oscEnabled);
  ImGui::SetNextItemWidth(90);
  if (ImGui::InputInt("In port", &cs.oscInPort, 0)) cs.oscRequested = true;
  ImGui::SetNextItemWidth(120);
  if (ImGui::InputText("##outhost", cs.oscOutHost, sizeof cs.oscOutHost)) cs.oscRequested = true;
  ImGui::SameLine();
  ImGui::SetNextItemWidth(90);
  if (ImGui::InputInt("Out port", &cs.oscOutPort, 0)) cs.oscRequested = true;
  if (!cs.oscStatus.empty()) ImGui::TextDisabled("%s", cs.oscStatus.c_str());
  if (ImGui::IsItemHovered()) ImGui::SetTooltip("Address space: /palantir/<param path>, /palantir/layers/N/clips/M/connect,\n/palantir/columns/M/connect, /palantir/tempo/tap ... (see control/router.h)");

  // --- Timecode ---
  ImGui::SeparatorText("Timecode (LTC)");
  ImGui::Checkbox("Read LTC from audio input", &cs.readTimecode);
  if (cs.readTimecode) {
    char chLabel[32];
    if (cs.ltcChannel < 0) std::snprintf(chLabel, sizeof chLabel, "All channels");
    else std::snprintf(chLabel, sizeof chLabel, "Channel %d", cs.ltcChannel + 1);
    ImGui::SetNextItemWidth(150);
    if (ImGui::BeginCombo("LTC channel", chLabel)) {
      if (ImGui::Selectable("All channels", cs.ltcChannel < 0)) cs.ltcChannel = -1;
      for (int ch = 0; ch < std::max(cs.audioChannels, cs.ltcChannel + 1); ++ch) {
        char l[32];
        std::snprintf(l, sizeof l, "Channel %d", ch + 1);
        if (ImGui::Selectable(l, cs.ltcChannel == ch)) cs.ltcChannel = ch;
      }
      ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Read LTC from one channel of the audio input, e.g. when the other channels carry music");
    ImGui::SameLine();
    if (cs.timecode.empty()) ImGui::TextDisabled("no signal");
    else ImGui::TextColored(ImVec4(1, 0.7f, 0.28f, 1), "%s  %d fps", cs.timecode.c_str(), cs.timecodeFps);
  }
  {
    const auto& cues = engine.composition().timecodeCues;
    std::vector<TimecodeCue> edited = cues;
    bool changed = false;
    int removeAt = -1;
    for (size_t i = 0; i < edited.size(); ++i) {
      ImGui::PushID(static_cast<int>(7000 + i));
      char tc[16];
      std::snprintf(tc, sizeof tc, "%s", formatTimecode(edited[i].at).c_str());
      ImGui::SetNextItemWidth(100);
      if (ImGui::InputText("##tc", tc, sizeof tc, ImGuiInputTextFlags_EnterReturnsTrue))
        if (auto t = parseTimecode(tc)) { edited[i].at = *t; changed = true; }
      ImGui::SameLine();
      ImGui::SetNextItemWidth(110);
      const auto& cols = engine.composition().columns;
      const std::string colName = edited[i].column >= 0 && edited[i].column < static_cast<int>(cols.size()) ? cols[static_cast<size_t>(edited[i].column)].name : "?";
      if (ImGui::BeginCombo("##col", colName.c_str())) {
        for (int c = 0; c < static_cast<int>(cols.size()); ++c)
          if (ImGui::Selectable(cols[static_cast<size_t>(c)].name.c_str(), c == edited[i].column)) { edited[i].column = c; changed = true; }
        ImGui::EndCombo();
      }
      ImGui::SameLine();
      if (ImGui::SmallButton("x")) removeAt = static_cast<int>(i);
      ImGui::PopID();
    }
    if (removeAt >= 0) { edited.erase(edited.begin() + removeAt); changed = true; }
    if (ImGui::SmallButton("+ Cue")) {
      TimecodeCue cue;
      if (auto t = parseTimecode(cs.timecode)) cue.at = *t;
      cue.column = std::max(0, engine.lastColumn());
      edited.push_back(cue);
      changed = true;
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Add a cue at the current timecode: it triggers a column when timecode passes it");
    if (changed) out.push_back(SetTimecodeCues{edited});
  }

  // --- Remote API ---
  ImGui::SeparatorText("Remote API");
  ImGui::TextWrapped("%s", cs.apiStatus.c_str());
  ImGui::TextDisabled("Web remote at that address; docs at /api/v1/openapi.json");

  // --- Mappings ---
  ImGui::SeparatorText("Mappings");
  if (!cs.lastInput.empty()) ImGui::TextDisabled("Last input: %s", cs.lastInput.c_str());
  {
    const bool on = r.learnMode;
    if (on) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.85f, 0.35f, 0.1f, 1));
    if (ImGui::Button(on ? "Stop learning" : "Learn")) { r.learnMode = !on; r.cancelLearn(); }
    if (on) ImGui::PopStyleColor();
  }
  ImGui::SameLine();
  if (ImGui::Button("8x8 grid template")) { r.setMappings(control::makeGridTemplate()); r.touch(); }
  if (ImGui::IsItemHovered())
    ImGui::SetTooltip("APC mini-style layout: pads 0-63 = clips (bottom row = layer 1), notes 64-71 = columns,\n82-89 = clear layer, CC 48-55 = layer opacity, CC 56 = master, note 98 = tap.\nAdjust with Learn for other controllers.");
  ImGui::SameLine();
  if (ImGui::Button("Clear")) { r.mappings().mappings.clear(); r.touch(); }

  auto& fb = r.mappings().feedback;
  ImGui::SetNextItemWidth(-1);
  int vals[4] = {fb.playing, fb.pending, fb.loaded, fb.empty};
  if (ImGui::InputInt4("##fb", vals)) {
    fb.playing = vals[0]; fb.pending = vals[1]; fb.loaded = vals[2]; fb.empty = vals[3];
    r.touch();
  }
  if (ImGui::IsItemHovered()) ImGui::SetTooltip("LED feedback velocities: playing, pending (blink), loaded, empty");

  auto& maps = r.mappings().mappings;
  if (maps.empty()) ImGui::TextDisabled("No mappings. Use Learn or the grid template.");
  int removeAt = -1;
  for (size_t i = 0; i < maps.size(); ++i) {
    ImGui::PushID(static_cast<int>(i));
    if (ImGui::SmallButton("x")) removeAt = static_cast<int>(i);
    ImGui::SameLine();
    std::string in = control::describe(maps[i].in);
    if (maps[i].in.kind == control::InputKind::Key) {
      const char* name = ImGui::GetKeyName(static_cast<ImGuiKey>(maps[i].in.number));
      if (name && *name) in = std::string("Key ") + name;
    }
    ImGui::Text("%-14s -> %s", in.c_str(), control::describe(maps[i].action).c_str());
    if (maps[i].in.kind == control::InputKind::MidiCC) {
      // Knobs and faders send a position; endless encoders send ticks in one of three encodings.
      ImGui::SameLine();
      ImGui::SetNextItemWidth(190);
      if (ImGui::BeginCombo("##ccmode", control::ccModeLabel(maps[i].ccMode))) {
        for (int k = 0; k < static_cast<int>(control::CcMode::Count); ++k) {
          const auto mode = static_cast<control::CcMode>(k);
          if (ImGui::Selectable(control::ccModeLabel(mode), mode == maps[i].ccMode)) { maps[i].ccMode = mode; r.touch(); }
        }
        ImGui::EndCombo();
      }
      if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Absolute for knobs and faders. For endless encoders pick the relative encoding your\n"
                          "controller sends (watch 'Last input': turning right gives 1 for 2's complement and sign bit,\n"
                          "65 for 64 = centre).");
      if (maps[i].ccMode != control::CcMode::Absolute) {
        ImGui::SameLine();
        ImGui::SetNextItemWidth(90);
        int ticks = static_cast<int>(std::lround(1.f / maps[i].step));
        if (ImGui::DragInt("##ticks", &ticks, 1.f, 8, 2048, "%d ticks")) { maps[i].step = 1.f / static_cast<float>(std::max(1, ticks)); r.touch(); }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Ticks for the full range");
      }
    }
    ImGui::PopID();
  }
  if (removeAt >= 0) { r.mappings().remove(static_cast<size_t>(removeAt)); r.touch(); }

  // --- Presets ---
  ImGui::SeparatorText("Presets");
  ImGui::SetNextItemWidth(160);
  ImGui::InputText("##pname", presetName_, sizeof presetName_);
  ImGui::SameLine();
  if (ImGui::Button("Save preset") && presetName_[0]) {
    std::string err;
    control::MappingSet copy = r.mappings();
    copy.name = presetName_;
    if (!control::saveMappings(copy, cs.presetDir / (std::string(presetName_) + ".json"), err)) cs.midiStatus = err;
  }
  std::error_code ec;
  for (auto& e : std::filesystem::directory_iterator(cs.presetDir, ec)) {
    if (e.path().extension() != ".json") continue;
    ImGui::PushID(e.path().string().c_str());
    if (ImGui::SmallButton("Load")) {
      control::MappingSet loaded;
      std::string err;
      if (control::loadMappings(loaded, e.path(), err)) { r.setMappings(std::move(loaded)); r.touch(); }
      else cs.midiStatus = err;
    }
    ImGui::SameLine();
    ImGui::TextUnformatted(e.path().stem().string().c_str());
    ImGui::PopID();
  }
  ImGui::TextDisabled("Folder: %s", cs.presetDir.string().c_str());
  ImGui::EndChild();
}

// ---- advanced output editor ---------------------------------------------------------------

namespace {

// Draws `tex` (GL bottom-up) in a w×h box and returns its top-left; handles drag of points.
// Points are normalized, top-left origin. Returns the index of a point being dragged, or -1.
int pointCanvas(const char* id, GLuint tex, ImVec2 size, std::vector<Vec2*> points, ImU32 color, int& active) {
  const ImVec2 p0 = ImGui::GetCursorScreenPos();
  ImDrawList* dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(p0, ImVec2(p0.x + size.x, p0.y + size.y), IM_COL32(0, 0, 0, 255));
  if (tex) dl->AddImage(texId(tex), p0, ImVec2(p0.x + size.x, p0.y + size.y), ImVec2(0, 1), ImVec2(1, 0));
  ImGui::InvisibleButton(id, size);
  const bool hovered = ImGui::IsItemHovered();
  const ImVec2 m = ImGui::GetIO().MousePos;
  if (ImGui::IsItemActivated()) {
    active = -1;
    float best = 12.f * 12.f;
    for (size_t i = 0; i < points.size(); ++i) {
      const float dx = p0.x + points[i]->x * size.x - m.x, dy = p0.y + points[i]->y * size.y - m.y;
      if (dx * dx + dy * dy < best) { best = dx * dx + dy * dy; active = static_cast<int>(i); }
    }
  }
  int dragging = -1;
  if (ImGui::IsItemActive() && active >= 0 && active < static_cast<int>(points.size())) {
    points[static_cast<size_t>(active)]->x = std::clamp((m.x - p0.x) / size.x, -0.5f, 1.5f);
    points[static_cast<size_t>(active)]->y = std::clamp((m.y - p0.y) / size.y, -0.5f, 1.5f);
    dragging = active;
  }
  if (!ImGui::IsItemActive()) active = -1;
  for (size_t i = 0; i < points.size(); ++i) {
    const ImVec2 c(p0.x + points[i]->x * size.x, p0.y + points[i]->y * size.y);
    dl->AddCircleFilled(c, static_cast<int>(i) == active ? 6.f : 4.5f, color);
    dl->AddCircle(c, 6.f, IM_COL32(0, 0, 0, 200));
  }
  (void)hovered;
  return dragging;
}

}  // namespace

void ControlPanel::drawOutputEditor(const Engine& engine, render::Compositor& rc, AppState& app, std::vector<Command>& out) {
  if (!app.showOutputEditor) return;
  const Composition& comp = engine.composition();
  // Work on a copy; while nothing is being dragged it follows the engine (undo, API edits).
  if (!editing_) edit_ = comp.output;
  OutputSetup before = edit_;
  editing_ = false;

  ImGui::SetNextWindowSize(ImVec2(980, 640), ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowBgAlpha(1.f);
  if (!ImGui::Begin("Advanced output", &app.showOutputEditor)) { ImGui::End(); return; }

  // Presets.
  if (ImGui::Button("3-projector blend")) { edit_.screens = makeProjectorBlend(3, 0.2f, 1920, 1080).screens; selScreen_ = 0; selSlice_ = 0; }
  if (ImGui::IsItemHovered()) ImGui::SetTooltip("Three projectors side by side with 20%% soft-edged overlaps (replaces the screens)");
  ImGui::SameLine();
  if (ImGui::Button("+ Screen")) {
    Screen sc;
    sc.name = "Screen " + std::to_string(edit_.screens.size() + 1);
    Slice sl;
    resetWarp(sl, 1, 1);
    sc.slices.push_back(sl);
    edit_.screens.push_back(sc);
    selScreen_ = static_cast<int>(edit_.screens.size()) - 1;
    selSlice_ = 0;
  }
  ImGui::SameLine();
  if (ImGui::Button("+ LED strip")) { LedFixture f; f.name = "LED strip " + std::to_string(edit_.fixtures.size() + 1); edit_.fixtures.push_back(f); selFixture_ = static_cast<int>(edit_.fixtures.size()) - 1; }
  ImGui::SameLine();
  if (ImGui::Button("+ LED matrix")) {
    LedFixture f;
    f.name = "LED matrix " + std::to_string(edit_.fixtures.size() + 1);
    f.layout = LedLayout::Matrix;
    f.from = {0.3f, 0.25f};
    f.to = {0.7f, 0.75f};
    edit_.fixtures.push_back(f);
    selFixture_ = static_cast<int>(edit_.fixtures.size()) - 1;
  }
  if (ImGui::IsItemHovered()) ImGui::SetTooltip("A grid of LEDs (panel or wall): columns x rows over a rectangle of the composition");
  ImGui::SameLine();
  ImGui::BeginDisabled(edit_.empty());
  if (ImGui::Button("Clear all")) { edit_ = {}; selScreen_ = selSlice_ = selFixture_ = 0; }
  ImGui::EndDisabled();
  ImGui::SameLine();
  ImGui::TextDisabled("  %s   DMX packets sent: %llu", edit_.screens.empty() ? "No screens: the output window shows the composition." : "",
                      static_cast<unsigned long long>(app.dmxPackets));

  selScreen_ = std::clamp(selScreen_, 0, std::max(0, static_cast<int>(edit_.screens.size()) - 1));
  Screen* sc = edit_.screens.empty() ? nullptr : &edit_.screens[static_cast<size_t>(selScreen_)];
  if (sc) selSlice_ = std::clamp(selSlice_, 0, std::max(0, static_cast<int>(sc->slices.size()) - 1));
  Slice* sl = sc && !sc->slices.empty() ? &sc->slices[static_cast<size_t>(selSlice_)] : nullptr;
  selFixture_ = std::clamp(selFixture_, 0, std::max(0, static_cast<int>(edit_.fixtures.size()) - 1));
  LedFixture* fx = edit_.fixtures.empty() ? nullptr : &edit_.fixtures[static_cast<size_t>(selFixture_)];

  // Left: lists and settings.
  ImGui::BeginChild("outlist", ImVec2(300, 0), ImGuiChildFlags_Borders);
  ImGui::SeparatorText("Screens");
  for (int i = 0; i < static_cast<int>(edit_.screens.size()); ++i) {
    ImGui::PushID(i);
    if (ImGui::Selectable(edit_.screens[static_cast<size_t>(i)].name.c_str(), i == selScreen_)) { selScreen_ = i; selSlice_ = 0; }
    ImGui::PopID();
  }
  if (sc) {
    char name[64];
    std::snprintf(name, sizeof name, "%s", sc->name.c_str());
    if (ImGui::InputText("Name##sc", name, sizeof name)) sc->name = name;
    ImGui::Checkbox("Enabled##sc", &sc->enabled);
    int size[2] = {sc->width, sc->height};
    if (ImGui::InputInt2("Size", size)) { sc->width = std::clamp(size[0], 16, 8192); sc->height = std::clamp(size[1], 16, 8192); }
    const std::string mon = sc->monitor < 0 ? "Palantir window only" : (sc->monitor < static_cast<int>(app.monitorNames.size()) ? app.monitorNames[static_cast<size_t>(sc->monitor)] : "Monitor " + std::to_string(sc->monitor + 1));
    if (ImGui::BeginCombo("Output to", mon.c_str())) {
      if (ImGui::Selectable("Palantir window only", sc->monitor < 0)) sc->monitor = -1;
      for (int m = 0; m < static_cast<int>(app.monitorNames.size()); ++m)
        if (ImGui::Selectable(app.monitorNames[static_cast<size_t>(m)].c_str(), m == sc->monitor)) sc->monitor = m;
      ImGui::EndCombo();
    }
    if (ImGui::SmallButton("Remove screen")) { edit_.screens.erase(edit_.screens.begin() + selScreen_); sc = nullptr; sl = nullptr; }
  }
  if (sc) {
    ImGui::SeparatorText("Slices");
    for (int i = 0; i < static_cast<int>(sc->slices.size()); ++i) {
      ImGui::PushID(100 + i);
      if (ImGui::Selectable(sc->slices[static_cast<size_t>(i)].name.c_str(), i == selSlice_)) selSlice_ = i;
      ImGui::PopID();
    }
    if (ImGui::SmallButton("+ Slice")) {
      Slice n;
      n.name = "Slice " + std::to_string(sc->slices.size() + 1);
      resetWarp(n, 1, 1, {0.25f, 0.25f}, {0.75f, 0.75f});
      sc->slices.push_back(n);
      selSlice_ = static_cast<int>(sc->slices.size()) - 1;
      sl = &sc->slices.back();
    }
    if (sl) {
      ImGui::SameLine();
      if (ImGui::SmallButton("Remove slice")) { sc->slices.erase(sc->slices.begin() + selSlice_); sl = nullptr; }
    }
  }
  if (sl) {
    ImGui::Checkbox("Enabled##sl", &sl->enabled);
    std::string src = sl->sourceLayer < 0 ? "Composition" : "Layer " + std::to_string(sl->sourceLayer + 1);
    for (auto& g : comp.groups)
      if (g.id == sl->sourceGroup) src = "Group: " + g.name;
    if (ImGui::BeginCombo("Source", src.c_str())) {
      if (ImGui::Selectable("Composition", sl->sourceLayer < 0 && !sl->sourceGroup)) { sl->sourceLayer = -1; sl->sourceGroup = 0; }
      for (int l = 0; l < static_cast<int>(comp.layers.size()); ++l)
        if (ImGui::Selectable(comp.layers[static_cast<size_t>(l)].name.c_str(), !sl->sourceGroup && l == sl->sourceLayer)) { sl->sourceLayer = l; sl->sourceGroup = 0; }
      if (!comp.groups.empty()) ImGui::SeparatorText("Layer groups");
      for (auto& g : comp.groups)
        if (ImGui::Selectable(("Group: " + g.name).c_str(), g.id == sl->sourceGroup)) { sl->sourceGroup = g.id; sl->sourceLayer = -1; }
      ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered())
      ImGui::SetTooltip("What this slice shows: the whole composition, one layer, or one layer group (its layers blended on their own)");
    float in[4] = {sl->inX, sl->inY, sl->inW, sl->inH};
    if (ImGui::DragFloat4("Input x y w h", in, 0.002f, 0.f, 1.f, "%.3f")) { sl->inX = in[0]; sl->inY = in[1]; sl->inW = std::max(0.01f, in[2]); sl->inH = std::max(0.01f, in[3]); }
    int grid[2] = {sl->gridCols, sl->gridRows};
    if (ImGui::SliderInt2("Warp grid", grid, 1, 8)) resetWarp(*sl, grid[0], grid[1]);
    ImGui::Checkbox("Smooth warp", &sl->smooth);
    ImGui::SameLine();
    if (ImGui::SmallButton("Reset warp")) resetWarp(*sl, sl->gridCols, sl->gridRows);
    ImGui::SliderFloat("Brightness", &sl->brightness, 0.f, 2.f, "%.2f");
    float e4[4] = {sl->edge.left, sl->edge.right, sl->edge.top, sl->edge.bottom};
    if (ImGui::SliderFloat4("Soft edge L R T B", e4, 0.f, 0.5f, "%.2f")) { sl->edge.left = e4[0]; sl->edge.right = e4[1]; sl->edge.top = e4[2]; sl->edge.bottom = e4[3]; }
    ImGui::SliderFloat("Edge curve", &sl->edge.power, 1.f, 4.f, "%.2f");
    ImGui::SliderFloat("Projector gamma", &sl->edge.gamma, 1.f, 3.f, "%.2f");
    ImGui::SliderFloat("Black level", &sl->blackLevel, 0.f, 0.25f, "%.3f");
    if (ImGui::IsItemHovered())
      ImGui::SetTooltip("Lifts the darks outside this slice's soft-edge zones, so black looks even where projectors overlap.\nRaise it until a black frame shows no brighter bands.");
    // Mask: a polygon on the screen; drag its points on the output canvas.
    if (sl->mask.size() < 3) {
      if (ImGui::SmallButton("+ Mask")) sl->mask = {{0.25f, 0.25f}, {0.75f, 0.25f}, {0.75f, 0.75f}, {0.25f, 0.75f}};
      if (ImGui::IsItemHovered()) ImGui::SetTooltip("Add a polygon mask: only the inside of it shows on this screen");
    } else {
      ImGui::BeginDisabled(sl->mask.size() >= kMaxMaskPoints);
      if (ImGui::SmallButton("+ Point")) {  // insert after the last point, halfway to the first
        const Vec2 a = sl->mask.back(), b = sl->mask.front();
        sl->mask.push_back({(a.x + b.x) / 2, (a.y + b.y) / 2});
      }
      ImGui::EndDisabled();
      ImGui::SameLine();
      ImGui::BeginDisabled(sl->mask.size() <= 3);
      if (ImGui::SmallButton("- Point")) sl->mask.pop_back();
      ImGui::EndDisabled();
      ImGui::SameLine();
      ImGui::Checkbox("Invert", &sl->maskInvert);
      ImGui::SameLine();
      if (ImGui::SmallButton("Remove mask")) sl->mask.clear();
      ImGui::SliderFloat("Mask feather", &sl->maskFeather, 0.f, 0.2f, "%.3f");
      if (ImGui::IsItemHovered()) ImGui::SetTooltip("Soft mask edge, as a fraction of the screen height (0 = hard edge)");
    }
  }
  ImGui::SeparatorText("LED fixtures");
  for (int i = 0; i < static_cast<int>(edit_.fixtures.size()); ++i) {
    ImGui::PushID(200 + i);
    if (ImGui::Selectable(edit_.fixtures[static_cast<size_t>(i)].name.c_str(), i == selFixture_)) selFixture_ = i;
    ImGui::PopID();
  }
  if (fx) {
    ImGui::Checkbox("Enabled##fx", &fx->enabled);
    int proto = static_cast<int>(fx->protocol);
    if (ImGui::Combo("Protocol", &proto, "Art-Net\0sACN (E1.31)\0")) fx->protocol = static_cast<DmxProtocol>(proto);
    char host[64];
    std::snprintf(host, sizeof host, "%s", fx->host.c_str());
    if (ImGui::InputText("Host", host, sizeof host)) fx->host = host;
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Node IP. Art-Net: 255.255.255.255 broadcasts. sACN: leave empty for multicast.");
    ImGui::InputInt("Universe", &fx->universe);
    ImGui::InputInt("Start channel", &fx->startChannel);
    int layout = static_cast<int>(fx->layout);
    if (ImGui::Combo("Layout", &layout, "Line\0Matrix\0")) fx->layout = static_cast<LedLayout>(layout);
    if (fx->layout == LedLayout::Line) {
      ImGui::InputInt("Pixels", &fx->pixels);
    } else {
      int size[2] = {fx->cols, fx->rows};
      if (ImGui::InputInt2("Columns x rows", size)) { fx->cols = std::clamp(size[0], 1, 256); fx->rows = std::clamp(size[1], 1, 256); }
      int start = static_cast<int>(fx->start);
      if (ImGui::Combo("First pixel", &start, "Top-left\0Top-right\0Bottom-left\0Bottom-right\0")) fx->start = static_cast<MatrixStart>(start);
      ImGui::Checkbox("Column by column", &fx->vertical);
      ImGui::SameLine();
      ImGui::Checkbox("Zig-zag", &fx->snake);
      if (ImGui::IsItemHovered()) ImGui::SetTooltip("Every other row (or column) is wired in the opposite direction");
      const int n = fixturePixelCount(*fx);
      ImGui::TextDisabled("%d pixels, %d universe(s)", n, (n + (512 / 3) - 1) / (512 / 3));
    }
    fx->universe = std::clamp(fx->universe, 0, 32767);
    fx->startChannel = std::clamp(fx->startChannel, 1, 510);
    fx->pixels = std::clamp(fx->pixels, 0, 170 * 64);
    int order = static_cast<int>(fx->order);
    if (ImGui::Combo("Colour order", &order, "RGB\0GRB\0BRG\0RBG\0GBR\0BGR\0")) fx->order = static_cast<ColorOrder>(order);
    ImGui::SliderFloat("Brightness##fx", &fx->brightness, 0.f, 1.f, "%.2f");
    if (ImGui::SmallButton("Remove fixture")) { edit_.fixtures.erase(edit_.fixtures.begin() + selFixture_); fx = nullptr; }
  }

  // Art-Net nodes on the network (ArtPoll). "Use" points the selected fixture at a node's port.
  ImGui::SeparatorText("Art-Net nodes");
  if (ImGui::Checkbox("Find nodes", &app.artnetDiscover) && app.artnetDiscover) app.artnetPollNow = true;
  if (ImGui::IsItemHovered())
    ImGui::SetTooltip("Polls the network for Art-Net devices every 3 s (ArtPoll on UDP 6454).\nLeave off when another Art-Net program on this PC must receive replies.");
  if (app.artnetDiscover) {
    ImGui::SameLine();
    if (ImGui::SmallButton("Poll now")) app.artnetPollNow = true;
  }
  if (!app.artnetStatus.empty()) ImGui::TextDisabled("%s", app.artnetStatus.c_str());
  if (app.artnetDiscover && app.artnetNodes.empty()) ImGui::TextDisabled("No nodes answered yet.");
  for (size_t i = 0; i < app.artnetNodes.size(); ++i) {
    const auto& n = app.artnetNodes[i];
    ImGui::PushID(static_cast<int>(400 + i));
    std::string ports;
    for (int u : n.outputs) ports += (ports.empty() ? "" : ", ") + std::to_string(u);
    ImGui::TextUnformatted((n.shortName.empty() ? n.ip : n.shortName).c_str());
    if (ImGui::IsItemHovered())
      ImGui::SetTooltip("%s\n%s  MAC %s\n%s", n.longName.c_str(), n.ip.c_str(), n.mac.c_str(), n.report.c_str());
    ImGui::SameLine();
    ImGui::TextDisabled("%s  %s", n.ip.c_str(), ports.empty() ? (n.style == 1 ? "(controller)" : "(no outputs)") : ("universes " + ports).c_str());
    if (fx && !n.outputs.empty()) {
      for (int u : n.outputs) {
        ImGui::SameLine();
        ImGui::PushID(u);
        if (ImGui::SmallButton(("Use " + std::to_string(u)).c_str())) {
          fx->protocol = DmxProtocol::ArtNet;
          fx->host = n.ip;
          fx->universe = u;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Send the selected fixture to %s, universe %d", n.ip.c_str(), u);
        ImGui::PopID();
      }
    }
    ImGui::PopID();
  }
  ImGui::EndChild();
  ImGui::SameLine();

  // Right: input canvas (composition + input rect + LED lines) over output canvas (screen + warp points).
  ImGui::BeginChild("outcanvas", ImVec2(0, 0));
  const float avail = ImGui::GetContentRegionAvail().x;
  const float cw = std::min(avail, 560.f), chh = cw * comp.height / std::max(1, comp.width);
  ImGui::TextDisabled("Input: the composition. Drag the slice's input corners and the LED strip ends.");
  std::vector<Vec2*> inPts;
  Vec2 inA, inB;
  if (sl) { inA = {sl->inX, sl->inY}; inB = {sl->inX + sl->inW, sl->inY + sl->inH}; inPts = {&inA, &inB}; }
  if (fx) { inPts.push_back(&fx->from); inPts.push_back(&fx->to); }
  const ImVec2 inOrigin = ImGui::GetCursorScreenPos();
  if (pointCanvas("##incanvas", rc.finalTexture(), ImVec2(cw, chh), inPts, IM_COL32(255, 179, 71, 255), dragIn_) >= 0) editing_ = true;
  ImDrawList* dl = ImGui::GetWindowDrawList();
  auto toIn = [&](Vec2 p) { return ImVec2(inOrigin.x + p.x * cw, inOrigin.y + p.y * chh); };
  if (sl) {
    inA.x = std::clamp(inA.x, 0.f, 1.f); inA.y = std::clamp(inA.y, 0.f, 1.f);
    inB.x = std::clamp(inB.x, inA.x + 0.01f, 1.f); inB.y = std::clamp(inB.y, inA.y + 0.01f, 1.f);
    sl->inX = inA.x; sl->inY = inA.y; sl->inW = inB.x - inA.x; sl->inH = inB.y - inA.y;
    dl->AddRect(toIn(inA), toIn(inB), IM_COL32(255, 179, 71, 255), 0.f, 0, 2.f);
  }
  for (auto& f : edit_.fixtures) {
    if (!f.enabled) continue;
    const auto pts = fixturePoints(f);
    if (f.layout == LedLayout::Matrix) {
      // Rectangle plus the wiring path, so the zig-zag and start corner are visible.
      dl->AddRect(toIn(f.from), toIn(f.to), IM_COL32(255, 95, 168, 255), 0.f, 0, 2.f);
      for (size_t i = 1; i < pts.size(); ++i) dl->AddLine(toIn(pts[i - 1]), toIn(pts[i]), IM_COL32(255, 95, 168, 110), 1.f);
      if (!pts.empty()) dl->AddCircleFilled(toIn(pts.front()), 4.f, IM_COL32(120, 255, 140, 255));  // pixel 0
    } else {
      dl->AddLine(toIn(f.from), toIn(f.to), IM_COL32(255, 95, 168, 255), 2.f);
    }
    for (auto& p : pts) dl->AddCircleFilled(toIn(p), 1.5f, IM_COL32(255, 255, 255, 200));
  }

  if (sc && sl) {
    const float ow = std::min(avail, 560.f), oh = ow * sc->height / std::max(1, sc->width);
    ImGui::TextDisabled("Output: %s. Drag the warp points; grid lines show the mapped slice.", sc->name.c_str());
    std::vector<Vec2*> warp;
    for (auto& p : sl->points) warp.push_back(&p);
    for (auto& p : sl->mask) warp.push_back(&p);  // mask points are draggable too
    const ImVec2 outOrigin = ImGui::GetCursorScreenPos();
    if (pointCanvas("##outcanvas", rc.screenTexture(static_cast<size_t>(selScreen_)), ImVec2(ow, oh), warp, IM_COL32(120, 200, 255, 255), dragOut_) >= 0)
      editing_ = true;
    auto toOut = [&](Vec2 p) { return ImVec2(outOrigin.x + p.x * ow, outOrigin.y + p.y * oh); };
    for (size_t i = 0; i < sl->mask.size() && sl->mask.size() >= 3; ++i)
      dl->AddLine(toOut(sl->mask[i]), toOut(sl->mask[(i + 1) % sl->mask.size()]), IM_COL32(255, 95, 168, 255), 2.f);
    const int steps = 16;
    for (int i = 0; i <= sl->gridCols * 2; ++i) {  // a few iso-lines through the warp
      const float u = static_cast<float>(i) / (sl->gridCols * 2);
      for (int k = 0; k < steps; ++k)
        dl->AddLine(toOut(warpPoint(*sl, u, static_cast<float>(k) / steps)), toOut(warpPoint(*sl, u, static_cast<float>(k + 1) / steps)), IM_COL32(120, 200, 255, 120));
    }
    for (int j = 0; j <= sl->gridRows * 2; ++j) {
      const float v = static_cast<float>(j) / (sl->gridRows * 2);
      for (int k = 0; k < steps; ++k)
        dl->AddLine(toOut(warpPoint(*sl, static_cast<float>(k) / steps, v)), toOut(warpPoint(*sl, static_cast<float>(k + 1) / steps, v)), IM_COL32(120, 200, 255, 120));
    }
  } else if (edit_.screens.empty()) {
    ImGui::TextWrapped("Add a screen (or use the 3-projector preset) to map the composition onto projectors or displays.");
  }
  ImGui::EndChild();
  ImGui::End();

  if (edit_ != before && edit_ != comp.output) out.push_back(SetOutput{edit_});
}

}  // namespace palantir::ui
