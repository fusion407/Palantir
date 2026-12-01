#include "ui/control_panel.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>

#include <imgui.h>

#include "control/mapping.h"
#include "core/ffgl_meta.h"
#include "core/isf_meta.h"
#include "core/paths.h"

namespace palantir::ui {

using namespace palantir::core;
using namespace palantir::core::cmd;

namespace {

constexpr float kCellW = 128, kCellH = 72;
constexpr float kLayerPanelW = 210;
constexpr const char* kCellPayload = "PLT_CELL";
constexpr const char* kFilePayload = "PLT_FILE";
constexpr const char* kSpoutPayload = "PLT_SPOUT";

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
  if (ext == ".mov") return LibKind::Movie;
  if (ext == ".dll") {  // FFGL plugin
    FfglInfo info;
    std::string err;
    return queryFfgl(p, info, err) && info.type == ffgl::FF_EFFECT ? LibKind::Effect : LibKind::Unsupported;
  }
  if (ext == ".fs" || ext == ".isf") {
    IsfMeta meta;
    std::string err;
    if (!parseIsf(p, meta, err)) return LibKind::Generator;  // let the renderer report the error
    return meta.isEffect ? LibKind::Effect : LibKind::Generator;
  }
  return LibKind::Unsupported;
}

void ControlPanel::setLibrary(std::vector<std::filesystem::path> dirs) {
  dirs_ = std::move(dirs);
  rescan();
}

void ControlPanel::rescan() {
  entries_.clear();
  for (auto& d : dirs_) {
    std::error_code ec;
    for (auto& e : std::filesystem::recursive_directory_iterator(d, ec)) {
      if (!e.is_regular_file()) continue;
      const LibKind k = classifyFile(e.path());
      if (k != LibKind::Unsupported) entries_.push_back({e.path(), k, e.path().filename().string()});
    }
  }
  std::sort(entries_.begin(), entries_.end(), [](auto& a, auto& b) {
    return a.kind != b.kind ? a.kind < b.kind : a.label < b.label;
  });
}

void ControlPanel::onFilesDropped(const std::vector<std::filesystem::path>& files, const Composition& comp,
                                  std::vector<Command>& out) {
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

  const bool modulated = p.modulatable() && p.phase.kind != PhaseKind::Manual;
  if (p.modulatable()) {
    ImGui::SetNextItemWidth(84);
    if (ImGui::BeginCombo("##src", phaseKindName(p.phase.kind))) {
      for (PhaseKind k : {PhaseKind::Manual, PhaseKind::Timeline, PhaseKind::Bpm, PhaseKind::Audio}) {
        if (ImGui::Selectable(phaseKindName(k), k == p.phase.kind) && k != p.phase.kind) {
          PhaseSource ph = p.phase;
          ph.kind = k;
          if (k == PhaseKind::Audio) ph.shape = Shape::Sine;
          out.push_back(SetPhase{p.id, ph});
        }
      }
      ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("What drives this parameter");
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
      float c[4] = {p.value[0], p.value[1], p.value[2], p.value[3]};
      if (ImGui::ColorEdit4("##v", c, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_AlphaBar))
        out.push_back(SetParam{p.id, {c[0], c[1], c[2], c[3]}});
      break;
    }
    case ParamType::Point2D: {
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
    if (p.type != ParamType::Bool) {
      ImGui::SameLine();
      ImGui::SetNextItemWidth(-1);
      changed |= ImGui::DragFloatRange2("##range", &ph.from, &ph.to, (hi - lo) / 200.f, lo, hi, "from %.2f", "to %.2f");
    }
    ImGui::Unindent(120);
    if (changed) out.push_back(SetPhase{p.id, ph});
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
  paths_.clear();
  for (auto& r : listParams(comp)) paths_[r.param->id] = r.path;

  // Global shortcuts (ignored while typing in a text field, and while learning so keys can be mapped).
  const ImGuiIO& io = ImGui::GetIO();
  if (!io.WantTextInput && !learning()) {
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

  // Left column: preview, clock, audio, library. Right: grid over properties.
  const float leftW = 380;
  ImGui::BeginChild("left", ImVec2(leftW, 0), ImGuiChildFlags_None);
  ImGui::TextDisabled("PREVIEW  %dx%d", comp.width, comp.height);
  const float pw = leftW - 8, ph = pw * comp.height / comp.width;
  if (rc.finalTexture()) ImGui::Image(texId(rc.finalTexture()), ImVec2(pw, ph), ImVec2(0, 1), ImVec2(1, 0));
  if (ImGui::IsItemClicked()) selection_ = Target::composition();
  dropEffectTarget(Target::composition(), out);
  ImGui::Spacing();
  drawClock(engine, out);
  ImGui::Spacing();
  drawAudio(app);
  ImGui::Spacing();
  if (ImGui::BeginTabBar("lefttabs")) {
    if (ImGui::BeginTabItem("Library")) { drawBrowser(app); ImGui::EndTabItem(); }
    const ImGuiTabItemFlags ctlFlags = app.openControlTab ? ImGuiTabItemFlags_SetSelected : 0;
    app.openControlTab = false;
    if (ImGui::BeginTabItem("Control###control", nullptr, ctlFlags)) { drawControl(engine, app.control); ImGui::EndTabItem(); }
    ImGui::EndTabBar();
  }
  ImGui::EndChild();
  ImGui::SameLine();

  ImGui::BeginChild("right", ImVec2(0, 0), ImGuiChildFlags_None);
  const float gridH = std::max(200.f, ImGui::GetContentRegionAvail().y * 0.52f);
  ImGui::BeginChild("grid", ImVec2(0, gridH), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
  drawGrid(engine, rc, out);
  ImGui::EndChild();
  ImGui::Separator();
  ImGui::BeginChild("props", ImVec2(0, 0), ImGuiChildFlags_None);
  drawProperties(engine, rc, app.mod, out);
  ImGui::EndChild();
  ImGui::EndChild();

  ImGui::End();
}

void ControlPanel::drawToolbar(const Engine& engine, AppState& app, double fps, std::vector<Command>& out) {
  if (ImGui::Button("New")) app.fileAction = FileAction::New;
  ImGui::SameLine();
  if (ImGui::Button("Open")) app.fileAction = FileAction::Open;
  ImGui::SameLine();
  if (ImGui::Button("Save")) app.fileAction = FileAction::Save;
  if (ImGui::IsItemHovered()) ImGui::SetTooltip("Ctrl+S save, Ctrl+Shift+S save as, Ctrl+O open, Ctrl+N new");
  ImGui::SameLine();
  ImGui::TextDisabled("%s%s", app.fileLabel.c_str(), app.dirty ? " *" : "");
  ImGui::SameLine();
  ImGui::TextDisabled("|");
  ImGui::SameLine();
  ImGui::BeginDisabled(!engine.canUndo());
  if (ImGui::Button("Undo")) app.undoRequested = true;
  ImGui::EndDisabled();
  ImGui::SameLine();
  ImGui::BeginDisabled(!engine.canRedo());
  if (ImGui::Button("Redo")) app.redoRequested = true;
  ImGui::EndDisabled();
  ImGui::SameLine();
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
  if (router_) {
    ImGui::SameLine();
    const bool on = router_->learnMode;
    if (on) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.85f, 0.35f, 0.1f, 1));
    if (ImGui::Button("LEARN")) { router_->learnMode = !on; router_->cancelLearn(); }
    if (on) ImGui::PopStyleColor();
    if (ImGui::IsItemHovered())
      ImGui::SetTooltip("MIDI / key / OSC learn: click a target (clip, column, button, or the L next to a parameter),\nthen press or move a control.");
  }
  ImGui::SameLine();
  ImGui::TextDisabled("|");
  ImGui::SameLine();
  ImGui::SetNextItemWidth(170);
  if (!app.monitorNames.empty()) {
    app.monitor = std::clamp(app.monitor, 0, static_cast<int>(app.monitorNames.size()) - 1);
    if (ImGui::BeginCombo("##monitor", app.monitorNames[static_cast<size_t>(app.monitor)].c_str())) {
      for (int i = 0; i < static_cast<int>(app.monitorNames.size()); ++i)
        if (ImGui::Selectable(app.monitorNames[static_cast<size_t>(i)].c_str(), i == app.monitor)) app.monitor = i;
      ImGui::EndCombo();
    }
  }
  ImGui::SameLine();
  if (ImGui::Button(app.fullscreen ? "Output: windowed" : "Output: fullscreen")) app.toggleRequested = true;
  ImGui::SameLine();
  ImGui::Checkbox("Spout", &app.spoutOut);
  if (ImGui::IsItemHovered()) ImGui::SetTooltip("Share the output with other apps via Spout as \"%s\"", app.spoutName);
  ImGui::SameLine();
  if (app.recording) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.8f, 0.1f, 0.1f, 1));
  char rec[64];
  if (app.recording) std::snprintf(rec, sizeof rec, "REC %02d:%02d", static_cast<int>(app.recordSeconds) / 60, static_cast<int>(app.recordSeconds) % 60);
  else std::snprintf(rec, sizeof rec, "REC");
  if (ImGui::Button(rec)) app.recordToggle = true;
  if (app.recording) ImGui::PopStyleColor();
  if (ImGui::IsItemHovered())
    ImGui::SetTooltip("Record the output to a Hap movie (Ctrl+R)%s%s", app.recordStatus.empty() ? "" : "\n", app.recordStatus.c_str());
  ImGui::SameLine();
  ImGui::TextDisabled("  %.0f fps", fps);
  if (!app.fileStatus.empty()) { ImGui::SameLine(); ImGui::TextDisabled("  %s", app.fileStatus.c_str()); }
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

void ControlPanel::drawAudio(const AppState& app) {
  ImGui::TextDisabled("AUDIO  %s", app.audioStatus.c_str());
  ImGui::PlotHistogram("##spectrum", app.spectrum.data(), static_cast<int>(app.spectrum.size()), 0, nullptr, 0.f, 1.f,
                       ImVec2(-1, 40));
  for (int b = 0; b < kAudioBands; ++b) {
    const float w = (ImGui::GetContentRegionAvail().x - 4 * ImGui::GetStyle().ItemSpacing.x) / 5.f;
    if (b) ImGui::SameLine();
    ImGui::ProgressBar(app.mod.bands[static_cast<size_t>(b)], ImVec2(w, 14), audioBandName(static_cast<AudioBand>(b)));
  }
}

void ControlPanel::drawBrowser(AppState& app) {
  ImGui::TextDisabled("LIBRARY");
  ImGui::SameLine();
  if (ImGui::SmallButton("Rescan")) { rescan(); app.spoutRefresh = true; }
  ImGui::BeginChild("browser", ImVec2(0, 0), ImGuiChildFlags_Borders);
  spoutSenders_ = app.spoutSenders;
  for (size_t i = 0; i < spoutSenders_.size(); ++i) {
    ImGui::PushID(static_cast<int>(10000 + i));
    ImGui::Selectable(("[SPOUT] " + spoutSenders_[i]).c_str());
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Live Spout sender. Drag onto a grid cell.");
    if (ImGui::BeginDragDropSource()) {
      ImGui::SetDragDropPayload(kSpoutPayload, spoutSenders_[i].c_str(), spoutSenders_[i].size() + 1);
      ImGui::Text("%s", spoutSenders_[i].c_str());
      ImGui::EndDragDropSource();
    }
    ImGui::PopID();
  }
  if (entries_.empty()) ImGui::TextWrapped("No .fs or .mov files found. Drag files onto the grid, or run hapgen.");
  for (size_t i = 0; i < entries_.size(); ++i) {
    const auto& e = entries_[i];
    const char* tag = e.kind == LibKind::Movie ? "[MOV] " : e.kind != LibKind::Effect ? "[GEN] "
                      : e.path.extension() == ".dll" ? "[FFGL] " : "[FX]  ";
    ImGui::PushID(static_cast<int>(i));
    ImGui::Selectable((std::string(tag) + e.label).c_str());
    if (ImGui::IsItemHovered())
      ImGui::SetTooltip("%s\n%s", e.path.string().c_str(),
                        e.kind == LibKind::Effect ? "Drag onto a clip, a layer panel, or the preview (composition)"
                                                  : "Drag onto a grid cell");
    if (ImGui::BeginDragDropSource()) {
      const size_t idx = i;
      ImGui::SetDragDropPayload(kFilePayload, &idx, sizeof idx);
      ImGui::Text("%s", e.label.c_str());
      ImGui::EndDragDropSource();
    }
    ImGui::PopID();
  }
  ImGui::EndChild();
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
    if (layerSelected) ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.16f, 0.2f, 0.3f, 1));
    ImGui::BeginChild("lp", ImVec2(kLayerPanelW, kCellH + 6), ImGuiChildFlags_Borders);
    if (ImGui::Selectable(layer.name.c_str(), layerSelected, 0, ImVec2(kLayerPanelW - 118, 0))) selection_ = Target::ofLayer(li);
    if (!layer.effects.empty()) { ImGui::SameLine(); ImGui::TextDisabled("fx%zu", layer.effects.size()); }
    ImGui::SameLine(kLayerPanelW - 62);
    if (ImGui::SmallButton("X") && !learnClick({control::ActionKind::ClearLayer, li, -1, {}})) out.push_back(ClearLayer{li});
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Clear layer");
    ImGui::SameLine();
    const bool bypass = layer.bypassed;
    if (bypass) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.7f, 0.2f, 0.2f, 1));
    if (ImGui::SmallButton("B")) out.push_back(SetLayerBypass{li, !bypass});
    if (bypass) ImGui::PopStyleColor();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Bypass layer");
    ImGui::SetNextItemWidth(kLayerPanelW - 16);
    if (layer.opacity.phase.kind != PhaseKind::Manual) {
      char buf[48];
      std::snprintf(buf, sizeof buf, "Opacity: %s", phaseKindName(layer.opacity.phase.kind));
      if (ImGui::Button(buf, ImVec2(kLayerPanelW - 16, 0))) selection_ = Target::ofLayer(li);
    } else {
      float op = layer.opacity.value[0];
      if (ImGui::SliderFloat("##op", &op, 0.f, 1.f, "Opacity %.2f")) out.push_back(SetLayerOpacity{li, op});
    }
    ImGui::SetNextItemWidth(kLayerPanelW - 16);
    if (ImGui::BeginCombo("##blend", blendModeName(layer.blend))) {
      for (int m = 0; m < static_cast<int>(BlendMode::Count); ++m)
        if (ImGui::Selectable(blendModeName(static_cast<BlendMode>(m)), m == static_cast<int>(layer.blend)))
          out.push_back(SetLayerBlend{li, static_cast<BlendMode>(m)});
      ImGui::EndCombo();
    }
    ImGui::EndChild();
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
          clicked = ImGui::ImageButton("cell", texId(thumb), ImVec2(kCellW - 8, kCellH - 8), ImVec2(0, 1), ImVec2(1, 0),
                                       ImVec4(0, 0, 0, 1), active ? ImVec4(1, 1, 1, 1) : ImVec4(0.8f, 0.8f, 0.8f, 1));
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
      break;
    case Target::Kind::Layer: {
      const int li = selection_.layer;
      const auto& l = comp.layers[static_cast<size_t>(li)];
      ImGui::TextDisabled("LAYER  %s", l.name.c_str());
      drawParamRow(l.opacity, mod, out);
      ImGui::SeparatorText("Transition & autopilot");
      float tr = l.transitionSeconds;
      ImGui::SetNextItemWidth(220);
      if (ImGui::SliderFloat("Crossfade", &tr, 0.f, 5.f, tr <= 0.f ? "cut" : "%.2f s")) out.push_back(SetLayerTransition{li, tr});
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

void ControlPanel::drawControl(const Engine& engine, ControlState& cs) {
  (void)engine;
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
  if (!cs.midiStatus.empty()) ImGui::TextDisabled("%s", cs.midiStatus.c_str());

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

}  // namespace palantir::ui
