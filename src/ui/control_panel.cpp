#include "ui/control_panel.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>

#include <imgui.h>

namespace palantir::ui {
namespace {

constexpr float kCellW = 128, kCellH = 72;
constexpr float kLayerPanelW = 210;
constexpr const char* kCellPayload = "PLT_CELL";
constexpr const char* kFilePayload = "PLT_FILE";

struct CellRef { int layer, column; };

ImTextureID texId(GLuint t) { return static_cast<ImTextureID>(static_cast<intptr_t>(t)); }

std::string lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

}  // namespace

bool classifySource(const std::filesystem::path& p, core::SourceKind& kind) {
  const auto ext = lower(p.extension().string());
  if (ext == ".fs" || ext == ".isf") { kind = core::SourceKind::Generator; return true; }
  if (ext == ".mov") { kind = core::SourceKind::Movie; return true; }
  return false;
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
      core::SourceKind k;
      if (e.is_regular_file() && classifySource(e.path(), k))
        entries_.push_back({e.path(), k, e.path().filename().string()});
    }
  }
  std::sort(entries_.begin(), entries_.end(), [](auto& a, auto& b) {
    return a.kind != b.kind ? a.kind < b.kind : a.label < b.label;
  });
}

void ControlPanel::onFilesDropped(const std::vector<std::filesystem::path>& files, const core::Composition& comp,
                                  std::vector<core::Command>& out) {
  int layer = hoveredLayer_, column = hoveredColumn_;
  if (layer < 0 || column < 0) { layer = 0; column = 0; }
  for (auto& f : files) {
    core::SourceKind k;
    if (!classifySource(f, k)) continue;
    if (column >= static_cast<int>(comp.columns.size())) out.push_back(core::cmd::AddColumn{});
    out.push_back(core::cmd::AssignClip{layer, column, {k, f}, ""});
    ++column;
  }
}

void ControlPanel::draw(const core::Engine& engine, render::Compositor& rc, AppState& app, double fps,
                        std::vector<core::Command>& out) {
  const auto& comp = engine.composition();
  const ImGuiViewport* vp = ImGui::GetMainViewport();
  ImGui::SetNextWindowPos(vp->WorkPos);
  ImGui::SetNextWindowSize(vp->WorkSize);
  ImGui::Begin("##root", nullptr,
               ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                   ImGuiWindowFlags_NoBringToFrontOnFocus);

  // Global shortcuts (ignored while typing in a text field).
  const ImGuiIO& io = ImGui::GetIO();
  if (!io.WantTextInput) {
    for (int i = 0; i < 9; ++i)
      if (ImGui::IsKeyPressed(static_cast<ImGuiKey>(ImGuiKey_1 + i), false) && !io.KeyCtrl)
        out.push_back(core::cmd::TriggerColumn{i});
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Z, false)) (io.KeyShift ? app.redoRequested : app.undoRequested) = true;
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Y, false)) app.redoRequested = true;
    if (ImGui::IsKeyPressed(ImGuiKey_Space, false)) out.push_back(core::cmd::ClearAll{});
  }

  drawToolbar(engine, app, fps, out);
  ImGui::Separator();

  // Left column: preview + browser. Right: clip grid.
  const float leftW = 380;
  ImGui::BeginChild("left", ImVec2(leftW, 0), ImGuiChildFlags_None);
  ImGui::TextDisabled("PREVIEW  %dx%d", comp.width, comp.height);
  const float pw = leftW - 8, ph = pw * comp.height / comp.width;
  if (rc.finalTexture()) ImGui::Image(texId(rc.finalTexture()), ImVec2(pw, ph), ImVec2(0, 1), ImVec2(1, 0));
  ImGui::Spacing();
  drawBrowser();
  ImGui::EndChild();
  ImGui::SameLine();
  ImGui::BeginChild("grid", ImVec2(0, 0), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
  drawGrid(comp, rc, out);
  ImGui::EndChild();

  ImGui::End();
}

void ControlPanel::drawToolbar(const core::Engine& engine, AppState& app, double fps, std::vector<core::Command>& out) {
  const auto& comp = engine.composition();
  ImGui::BeginDisabled(!engine.canUndo());
  if (ImGui::Button("Undo")) app.undoRequested = true;
  ImGui::EndDisabled();
  ImGui::SameLine();
  ImGui::BeginDisabled(!engine.canRedo());
  if (ImGui::Button("Redo")) app.redoRequested = true;
  ImGui::EndDisabled();
  ImGui::SameLine();
  if (ImGui::Button("+ Layer")) out.push_back(core::cmd::AddLayer{});
  ImGui::SameLine();
  if (ImGui::Button("+ Column")) out.push_back(core::cmd::AddColumn{});
  ImGui::SameLine();
  if (ImGui::Button("Clear All")) out.push_back(core::cmd::ClearAll{});
  ImGui::SameLine();
  ImGui::SetNextItemWidth(160);
  float master = comp.masterOpacity;
  if (ImGui::SliderFloat("Master", &master, 0.f, 1.f, "%.2f")) out.push_back(core::cmd::SetMasterOpacity{master});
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
  ImGui::TextDisabled("  %.0f fps   1-9 column · Space clear · Ctrl+Z/Y undo/redo", fps);
}

void ControlPanel::drawBrowser() {
  ImGui::TextDisabled("LIBRARY");
  ImGui::SameLine();
  if (ImGui::SmallButton("Rescan")) rescan();
  ImGui::BeginChild("browser", ImVec2(0, 0), ImGuiChildFlags_Borders);
  if (entries_.empty()) ImGui::TextWrapped("No .fs or .mov files found. Drag files onto the grid, or run hapgen.");
  for (size_t i = 0; i < entries_.size(); ++i) {
    const auto& e = entries_[i];
    ImGui::PushID(static_cast<int>(i));
    ImGui::Selectable((std::string(e.kind == core::SourceKind::Movie ? "[MOV] " : "[ISF] ") + e.label).c_str());
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s\nDrag onto a grid cell", e.path.string().c_str());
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

void ControlPanel::drawGrid(const core::Composition& comp, render::Compositor& rc, std::vector<core::Command>& out) {
  hoveredLayer_ = hoveredColumn_ = -1;
  const int nLayers = static_cast<int>(comp.layers.size());
  const int nCols = static_cast<int>(comp.columns.size());

  // Column trigger row.
  ImGui::Dummy(ImVec2(kLayerPanelW, 0));
  for (int c = 0; c < nCols; ++c) {
    ImGui::SameLine();
    ImGui::PushID(c);
    if (ImGui::Button(comp.columns[static_cast<size_t>(c)].name.c_str(), ImVec2(kCellW, 0)))
      out.push_back(core::cmd::TriggerColumn{c});
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Trigger every clip in this column (key %d)", c + 1);
    ImGui::PopID();
  }

  // Layers, top of the stack first (like a timeline of layers).
  for (int li = nLayers - 1; li >= 0; --li) {
    const auto& layer = comp.layers[static_cast<size_t>(li)];
    ImGui::PushID(static_cast<int>(layer.id));

    ImGui::BeginGroup();
    ImGui::BeginChild("lp", ImVec2(kLayerPanelW, kCellH + 6), ImGuiChildFlags_Borders);
    ImGui::Text("%s", layer.name.c_str());
    ImGui::SameLine(kLayerPanelW - 62);
    if (ImGui::SmallButton("X")) out.push_back(core::cmd::ClearLayer{li});
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Clear layer");
    ImGui::SameLine();
    bool bypass = layer.bypassed;
    if (bypass) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.7f, 0.2f, 0.2f, 1));
    if (ImGui::SmallButton("B")) out.push_back(core::cmd::SetLayerBypass{li, !bypass});
    if (bypass) ImGui::PopStyleColor();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Bypass layer");
    ImGui::SetNextItemWidth(kLayerPanelW - 16);
    float op = layer.opacity;
    if (ImGui::SliderFloat("##op", &op, 0.f, 1.f, "Opacity %.2f")) out.push_back(core::cmd::SetLayerOpacity{li, op});
    ImGui::SetNextItemWidth(kLayerPanelW - 16);
    if (ImGui::BeginCombo("##blend", core::blendModeName(layer.blend))) {
      for (int m = 0; m < static_cast<int>(core::BlendMode::Count); ++m)
        if (ImGui::Selectable(core::blendModeName(static_cast<core::BlendMode>(m)), m == static_cast<int>(layer.blend)))
          out.push_back(core::cmd::SetLayerBlend{li, static_cast<core::BlendMode>(m)});
      ImGui::EndCombo();
    }
    ImGui::EndChild();
    ImGui::EndGroup();

    for (int c = 0; c < nCols; ++c) {
      ImGui::SameLine();
      ImGui::PushID(c);
      const auto& slot = layer.clips[static_cast<size_t>(c)];
      const bool active = layer.activeColumn == c;
      if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.15f, 0.55f, 0.95f, 1));
      bool clicked;
      if (slot) {
        const GLuint thumb = rc.thumbnail(*slot);
        const std::string err = rc.clipError(slot->id);
        if (thumb) {
          clicked = ImGui::ImageButton("cell", texId(thumb), ImVec2(kCellW - 8, kCellH - 8), ImVec2(0, 1),
                                       ImVec2(1, 0), ImVec4(0, 0, 0, 1),
                                       active ? ImVec4(1, 1, 1, 1) : ImVec4(0.8f, 0.8f, 0.8f, 1));
        } else {
          clicked = ImGui::Button(err.empty() ? (slot->name + "\n(loading)").c_str() : (slot->name + "\n(error)").c_str(),
                                  ImVec2(kCellW, kCellH));
        }
        if (ImGui::IsItemHovered())
          ImGui::SetTooltip("%s\n%s%s%s", slot->name.c_str(), slot->source.path.string().c_str(),
                            err.empty() ? "" : "\n\n", err.c_str());
        if (ImGui::BeginPopupContextItem("ctx")) {
          if (ImGui::MenuItem("Remove clip")) out.push_back(core::cmd::RemoveClip{li, c});
          ImGui::EndPopup();
        }
        if (ImGui::BeginDragDropSource()) {
          CellRef ref{li, c};
          ImGui::SetDragDropPayload(kCellPayload, &ref, sizeof ref);
          ImGui::Text("Move %s", slot->name.c_str());
          ImGui::EndDragDropSource();
        }
      } else {
        clicked = ImGui::Button("##empty", ImVec2(kCellW, kCellH));
        if (clicked) out.push_back(core::cmd::ClearLayer{li});  // empty cell stops the layer, like Arena
        clicked = false;
      }
      if (active) ImGui::PopStyleColor();
      if (clicked) out.push_back(core::cmd::TriggerClip{li, c});
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)) { hoveredLayer_ = li; hoveredColumn_ = c; }

      if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kFilePayload)) {
          size_t idx;
          std::memcpy(&idx, p->Data, sizeof idx);
          if (idx < entries_.size())
            out.push_back(core::cmd::AssignClip{li, c, {entries_[idx].kind, entries_[idx].path}, ""});
        }
        if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kCellPayload)) {
          CellRef ref;
          std::memcpy(&ref, p->Data, sizeof ref);
          out.push_back(core::cmd::MoveClip{ref.layer, ref.column, li, c});
        }
        ImGui::EndDragDropTarget();
      }
      ImGui::PopID();
    }
    ImGui::PopID();
  }
  ImGui::TextDisabled("Click a clip to play · click an empty cell to stop the layer · drag to move · right-click to remove");
}

}  // namespace palantir::ui
