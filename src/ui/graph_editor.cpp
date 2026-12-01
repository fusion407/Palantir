#include "ui/graph_editor.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include <imgui.h>

#include "ui/file_dialog.h"

namespace palantir::ui {
namespace {

using namespace core::graph;

constexpr float kNodeW = 190, kHeader = 24, kRow = 22, kPin = 6;
constexpr float kThumbH = (kNodeW - 16) * 9.f / 16.f;
constexpr int kPreviewW = 480, kPreviewH = 270;
constexpr size_t kUndoDepth = 100;

ImTextureID texId(GLuint t) { return static_cast<ImTextureID>(static_cast<intptr_t>(t)); }
ImU32 pinColor(PortType t) { return t == PortType::Texture ? IM_COL32(110, 170, 255, 255) : IM_COL32(240, 196, 80, 255); }

bool connectable(const PortDef& p) { return p.choices.empty(); }

}  // namespace

std::filesystem::path createGraphFile(const std::filesystem::path& dir, bool effect, std::string& error) {
  std::error_code ec;
  std::filesystem::create_directories(dir, ec);
  const char* stem = effect ? "fx-graph" : "graph";
  for (int i = 1; i < 1000; ++i) {
    const auto p = dir / (std::string(stem) + "-" + std::to_string(i) + ".pgraph");
    if (std::filesystem::exists(p)) continue;
    if (!saveGraph(makeStarterGraph(effect), p, error)) return {};
    return p;
  }
  error = "too many graphs in " + dir.string();
  return {};
}

GraphEditor::~GraphEditor() {
  flush();
  previewRT_.destroy();
  if (vao_) gl::glDeleteVertexArrays(1, &vao_);
}

bool GraphEditor::open(const std::filesystem::path& file, std::string& error) {
  flush();
  Graph g;
  if (!loadGraph(file, g, error)) return false;
  graph_ = std::move(g);
  file_ = file;
  undo_.clear();
  redo_.clear();
  selected_ = 0;
  scrollX_ = scrollY_ = 0;
  subInfo_.clear();
  dirtyAt_ = -1;
  status_ = "Opened " + file.filename().string();
  open_ = true;
  std::string err;
  preview_.setBaseFile(file_);
  preview_.reloadDependencies();
  previewValid_ = preview_.set(graph_, err);
  error_ = previewValid_ ? "" : err;
  return true;
}

void GraphEditor::pushUndo() {
  undo_.push_back(graph_);
  if (undo_.size() > kUndoDepth) undo_.erase(undo_.begin());
  redo_.clear();
}

void GraphEditor::edited() {
  dirtyAt_ = ImGui::GetCurrentContext() ? ImGui::GetTime() : 0.0;
  std::string err;
  previewValid_ = preview_.set(graph_, err) || previewValid_;
  error_ = err;
}

void GraphEditor::save() {
  std::string err;
  if (saveGraph(graph_, file_, err)) status_ = "Saved " + file_.filename().string();
  else status_ = "Save failed: " + err;
  dirtyAt_ = -1;
}

void GraphEditor::flush() {
  if (dirtyAt_ >= 0 && !file_.empty()) save();
}

GLuint GraphEditor::renderPreview(const core::ModContext& mod, GLuint input) {
  if (!vao_) gl::glGenVertexArrays(1, &vao_);
  if (!previewRT_.fbo) previewRT_.create(kPreviewW, kPreviewH);
  gl::glBindFramebuffer(GL_FRAMEBUFFER, previewRT_.fbo);
  gl::glViewport(0, 0, previewRT_.w, previewRT_.h);
  gl::glClearColor(0, 0, 0, 0);
  gl::glClear(GL_COLOR_BUFFER_BIT);
  if (previewValid_) preview_.render(mod, {}, input, previewRT_.fbo, previewRT_.w, previewRT_.h, vao_);
  gl::glBindFramebuffer(GL_FRAMEBUFFER, 0);
  return previewRT_.tex;
}

bool GraphEditor::readPreviewRGBA(std::vector<unsigned char>& rgba, int& w, int& h) {
  if (!previewRT_.fbo) return false;
  w = previewRT_.w;
  h = previewRT_.h;
  rgba.resize(static_cast<size_t>(w) * h * 4);
  gl::glBindFramebuffer(GL_FRAMEBUFFER, previewRT_.fbo);
  gl::glPixelStorei(GL_PACK_ALIGNMENT, 1);
  gl::glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
  gl::glBindFramebuffer(GL_FRAMEBUFFER, 0);
  return true;
}

void GraphEditor::draw(const core::ModContext& mod, GLuint input) {
  focused_ = false;
  if (!open_) return;
  mod_ = mod;
  // Images and sub-graphs edited elsewhere: reload them in the preview.
  if (ImGui::GetTime() - depCheckAt_ > 0.5) {
    depCheckAt_ = ImGui::GetTime();
    if (preview_.dependenciesChanged()) preview_.reloadDependencies();
  }
  renderPreview(mod, input);

  ImGui::SetNextWindowSize(ImVec2(1100, 640), ImGuiCond_FirstUseEver);
  const std::string title = "Graph: " + file_.filename().string() + "###grapheditor";
  bool keepOpen = true;
  if (!ImGui::Begin(title.c_str(), &keepOpen)) {
    ImGui::End();
    if (!keepOpen) { flush(); open_ = false; }
    return;
  }
  focused_ = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
  const ImGuiIO& io = ImGui::GetIO();
  if (focused_ && io.KeyCtrl && !io.WantTextInput) {
    const bool redo = (ImGui::IsKeyPressed(ImGuiKey_Z, false) && io.KeyShift) || ImGui::IsKeyPressed(ImGuiKey_Y, false);
    if (redo && !redo_.empty()) {
      undo_.push_back(graph_);
      graph_ = redo_.back();
      redo_.pop_back();
      edited();
    } else if (ImGui::IsKeyPressed(ImGuiKey_Z, false) && !io.KeyShift && !undo_.empty()) {
      redo_.push_back(graph_);
      graph_ = undo_.back();
      undo_.pop_back();
      edited();
    }
    if (ImGui::IsKeyPressed(ImGuiKey_S, false)) save();
  }
  if (dirtyAt_ >= 0 && ImGui::GetTime() - dirtyAt_ > 0.4 && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) save();

  ImGui::TextDisabled("%s", graph_.isEffect() ? "Effect graph" : "Generator graph");
  ImGui::SameLine();
  ImGui::TextDisabled("|  right-click: add node   drag pins: connect   middle-drag: pan   wheel: zoom   Del: delete   Ctrl+Z: undo");
  // Save status at the right, or on its own line when the window is narrow.
  const char* st = dirtyAt_ >= 0 ? "Unsaved edits" : status_.c_str();
  const float sw = ImGui::CalcTextSize(st).x;
  ImGui::SameLine();
  if (ImGui::GetContentRegionAvail().x > sw + 24) ImGui::SameLine(ImGui::GetWindowWidth() - sw - 16);
  else ImGui::NewLine();
  ImGui::TextDisabled("%s", st);
  if (!error_.empty()) ImGui::TextColored(ImVec4(1, 0.45f, 0.4f, 1), "%s", error_.c_str());

  const float sideW = 300;
  ImGui::BeginChild("canvas", ImVec2(ImGui::GetContentRegionAvail().x - sideW - 8, 0), ImGuiChildFlags_Borders,
                    ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollWithMouse);
  drawCanvas();
  ImGui::EndChild();
  ImGui::SameLine();
  ImGui::BeginChild("side", ImVec2(0, 0), ImGuiChildFlags_None);
  drawSide(input);
  ImGui::EndChild();
  ImGui::End();
  if (!keepOpen) { flush(); open_ = false; }
}

void GraphEditor::drawSide(GLuint) {
  ImGui::TextDisabled("PREVIEW");
  const float w = ImGui::GetContentRegionAvail().x;
  ImGui::Image(texId(previewRT_.tex), ImVec2(w, w * kPreviewH / kPreviewW), ImVec2(0, 1), ImVec2(1, 0));
  ImGui::Spacing();
  const auto params = exposedParams(graph_);
  ImGui::TextDisabled("PARAMETERS (%d)", static_cast<int>(params.size()));
  if (params.empty()) ImGui::TextWrapped("Add a Param node to expose a value as a parameter on the clip or effect.");
  for (auto& p : params) ImGui::BulletText("%s  [%.2f .. %.2f]  default %.2f", p.name.c_str(), p.min, p.max, p.def);
  ImGui::Spacing();
  ImGui::TextDisabled("FILE");
  ImGui::TextWrapped("%s", file_.string().c_str());
}

const SubgraphInfo& GraphEditor::subInfo(const Node& n) {
  const auto file = resolveNodeFile(file_, n.file);
  auto& [checkedAt, info] = subInfo_[file];
  const double now = ImGui::GetTime();
  if (checkedAt <= 0 || now - checkedAt > 0.5) {  // re-read now and then: the file may be edited elsewhere
    info = subgraphInfo(file);
    checkedAt = now;
  }
  return info;
}

std::vector<const PortDef*> GraphEditor::visibleInputs(const Node& n, const NodeDef& d) {
  std::vector<const PortDef*> out;
  if (n.type != "subgraph") {
    for (auto& p : d.inputs) out.push_back(&p);
    return out;
  }
  // A sub-graph shows its image input only for an effect, and one slot per inner param.
  const SubgraphInfo& info = subInfo(n);
  for (auto& p : d.inputs) {
    const int slot = subgraphSlot(p.name);
    if (slot < 0 ? info.effect : slot < static_cast<int>(info.params.size())) out.push_back(&p);
  }
  return out;
}

void GraphEditor::drawCanvas() {
  ImDrawList* dl = ImGui::GetWindowDrawList();
  const ImGuiIO& io = ImGui::GetIO();
  const ImVec2 origin0 = ImGui::GetCursorScreenPos();
  const ImVec2 size = ImGui::GetContentRegionAvail();
  const bool canvasHovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);

  // Zoom with the wheel, keeping the point under the mouse in place.
  if (canvasHovered && io.MouseWheel != 0 && !ImGui::IsAnyItemActive()) {
    const float z = std::clamp(zoom_ * std::pow(1.12f, io.MouseWheel), 0.3f, 2.0f);
    const float wx = (io.MousePos.x - origin0.x - scrollX_) / zoom_, wy = (io.MousePos.y - origin0.y - scrollY_) / zoom_;
    scrollX_ = io.MousePos.x - origin0.x - wx * z;
    scrollY_ = io.MousePos.y - origin0.y - wy * z;
    zoom_ = z;
  }
  const float z = zoom_;
  const ImVec2 origin(origin0.x + scrollX_, origin0.y + scrollY_);
  auto S = [z](float v) { return v * z; };
  ImGui::SetWindowFontScale(z);
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(4 * z, 3 * z));
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8 * z, 4 * z));
  const float fontSize = ImGui::GetFontSize();
  ImFont* font = ImGui::GetFont();
  auto text = [&](ImVec2 p, ImU32 col, const char* s) { dl->AddText(font, fontSize, p, col, s); };

  // Grid.
  dl->AddRectFilled(origin0, ImVec2(origin0.x + size.x, origin0.y + size.y), IM_COL32(24, 25, 30, 255));
  const float step = S(32);
  for (float x = std::fmod(scrollX_, step); x < size.x; x += step)
    dl->AddLine(ImVec2(origin0.x + x, origin0.y), ImVec2(origin0.x + x, origin0.y + size.y), IM_COL32(40, 42, 50, 255));
  for (float y = std::fmod(scrollY_, step); y < size.y; y += step)
    dl->AddLine(ImVec2(origin0.x, origin0.y + y), ImVec2(origin0.x + size.x, origin0.y + y), IM_COL32(40, 42, 50, 255));

  if (canvasHovered && ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 0)) {
    scrollX_ += io.MouseDelta.x;
    scrollY_ += io.MouseDelta.y;
  }

  std::map<std::pair<uint64_t, std::string>, ImVec2> inPins, outPins;
  bool hoveredPinValid = false;
  PinRef hoveredPin;
  bool nodeHovered = false;
  bool changed = false;  // value edits this frame
  const float nodeW = S(kNodeW), header = S(kHeader), row = S(kRow), pin = S(kPin), thumbH = S(kThumbH);

  dl->ChannelsSplit(2);
  dl->ChannelsSetCurrent(1);
  std::vector<uint64_t> ids;
  for (auto& n : graph_.nodes) ids.push_back(n.id);
  for (uint64_t id : ids) {
    Node* n = graph_.node(id);
    if (!n) continue;
    const NodeDef* d = findDef(n->type);
    if (!d) continue;
    ImGui::PushID(static_cast<int>(id));
    const bool hasFile = n->type == "image" || n->type == "subgraph";
    const std::vector<const PortDef*> inputs = visibleInputs(*n, *d);
    const SubgraphInfo* sub = n->type == "subgraph" ? &subInfo(*n) : nullptr;
    float rows = static_cast<float>(d->outputs.size() + inputs.size()) + (n->type == "param" || hasFile ? 1.f : 0.f);
    float h = header + row * rows + S(6);
    if (d->gpu && n->type != "output") h += thumbH + S(6);
    const ImVec2 p0(origin.x + S(n->x), origin.y + S(n->y));
    const ImVec2 p1(p0.x + nodeW, p0.y + h);
    const bool sel = selected_ == id;
    dl->AddRectFilled(p0, p1, IM_COL32(44, 46, 56, 245), S(6));
    const ImU32 head = n->type == "subgraph" ? IM_COL32(70, 110, 80, 255) : d->gpu ? IM_COL32(52, 84, 140, 255) : IM_COL32(120, 92, 36, 255);
    dl->AddRectFilled(p0, ImVec2(p1.x, p0.y + header), head, S(6), ImDrawFlags_RoundCornersTop);
    dl->AddRect(p0, p1, sel ? IM_COL32(255, 255, 255, 220) : IM_COL32(80, 84, 98, 255), S(6), 0, sel ? 2.f : 1.f);
    std::string title = d->label;
    if (n->type == "param" && !n->name.empty()) title = "Param: " + n->name;
    else if (hasFile && !n->file.empty()) title = d->label + ": " + std::filesystem::path(reinterpret_cast<const char8_t*>(n->file.c_str())).stem().string();
    dl->PushClipRect(p0, ImVec2(p1.x - S(4), p0.y + header), true);
    text(ImVec2(p0.x + S(8), p0.y + S(4)), IM_COL32(240, 240, 245, 255), title.c_str());
    dl->PopClipRect();
    if (ImGui::IsMouseHoveringRect(p0, p1)) nodeHovered = true;

    // Title bar: select + drag.
    ImGui::SetCursorScreenPos(p0);
    ImGui::InvisibleButton("title", ImVec2(nodeW, header));
    if (ImGui::IsItemActivated()) { selected_ = id; pushUndo(); draggingNode_ = false; }
    if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 1)) {
      n->x += io.MouseDelta.x / z;
      n->y += io.MouseDelta.y / z;
      draggingNode_ = true;
    }
    if (ImGui::IsItemDeactivated()) {
      if (draggingNode_) edited();
      else if (!undo_.empty()) undo_.pop_back();  // a click, not a move
      draggingNode_ = false;
    }
    if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) { menuNode_ = id; selected_ = id; ImGui::OpenPopup("##nodemenu"); }

    float y = p0.y + header + S(2);
    auto pinButton = [&](const char* tag, const PortDef& port, bool isInput, ImVec2 c) {
      ImGui::SetCursorScreenPos(ImVec2(c.x - pin - S(3), c.y - pin - S(3)));
      ImGui::PushID(tag);
      ImGui::PushID(port.name.c_str());
      ImGui::InvisibleButton("pin", ImVec2(2 * pin + S(6), 2 * pin + S(6)));
      const bool hov = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
      if (hov) { hoveredPinValid = true; hoveredPin = {id, port.name, isInput, port.type}; }
      if (ImGui::IsItemActivated()) {
        if (isInput) {
          if (const Link* l = graph_.linkInto(id, port.name)) {  // pick the link up from its input end
            const Node* from = graph_.node(l->fromNode);
            const PortDef* fp = from ? findDef(from->type)->output(l->fromPort) : nullptr;
            pushUndo();
            linkFrom_ = {l->fromNode, l->fromPort, false, fp ? fp->type : port.type};
            graph_.disconnect(id, port.name);
            edited();
          } else {
            linkFrom_ = {id, port.name, true, port.type};
          }
        } else {
          linkFrom_ = {id, port.name, false, port.type};
        }
        linking_ = true;
      }
      ImGui::PopID();
      ImGui::PopID();
      const bool linked = isInput ? graph_.linkInto(id, port.name) != nullptr
                                  : std::any_of(graph_.links.begin(), graph_.links.end(), [&](const Link& l) {
                                      return l.fromNode == id && l.fromPort == port.name;
                                    });
      dl->AddCircleFilled(c, hov ? pin + S(1.5f) : pin, linked ? pinColor(port.type) : IM_COL32(30, 32, 38, 255));
      dl->AddCircle(c, hov ? pin + S(1.5f) : pin, pinColor(port.type), 0, 1.5f);
    };

    // Outputs (right side), with the live value of Float outputs.
    for (auto& port : d->outputs) {
      const ImVec2 c(p1.x, y + row * 0.5f);
      outPins[{id, port.name}] = c;
      char label[96];
      if (port.type == PortType::Float && previewValid_)
        std::snprintf(label, sizeof label, "%s  %.3f", port.name.c_str(), preview_.values().output(id, port.name));
      else
        std::snprintf(label, sizeof label, "%s", port.name.c_str());
      const float tw = ImGui::CalcTextSize(label).x;
      text(ImVec2(p1.x - S(14) - tw, y + S(3)), IM_COL32(200, 202, 210, 255), label);
      pinButton("out", port, false, c);
      y += row;
    }
    // Param node: its name.
    if (n->type == "param") {
      ImGui::SetCursorScreenPos(ImVec2(p0.x + S(10), y + S(1)));
      ImGui::SetNextItemWidth(nodeW - S(20));
      char buf[64];
      std::snprintf(buf, sizeof buf, "%s", n->name.c_str());
      if (ImGui::InputText("##name", buf, sizeof buf, ImGuiInputTextFlags_CharsNoBlank)) {
        std::string nm = buf;
        const bool taken = std::any_of(graph_.nodes.begin(), graph_.nodes.end(),
                                       [&](const Node& o) { return o.id != id && o.type == "param" && o.name == nm; });
        if (!nm.empty() && !taken) {
          n->name = nm;
          changed = true;
        }
      }
      if (ImGui::IsItemActivated()) pushUndo();
      y += row;
    }
    // Image / Sub-graph: the file (click to choose) and why it shows nothing, if it doesn't.
    if (hasFile) {
      ImGui::SetCursorScreenPos(ImVec2(p0.x + S(10), y + S(1)));
      const std::string err = previewValid_ ? preview_.nodeError(id) : std::string();
      const std::string shown = n->file.empty() ? "Choose file..." : std::filesystem::path(reinterpret_cast<const char8_t*>(n->file.c_str())).filename().string();
      if (!err.empty()) ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(255, 120, 110, 255));
      if (ImGui::Button((shown + "##file").c_str(), ImVec2(nodeW - S(20), 0))) {
        const bool img = n->type == "image";
        if (auto f = openFileDialog(img ? "Images" : "Palantir graph", img ? "png;*.jpg;*.jpeg;*.bmp;*.tga;*.gif" : "pgraph")) {
          if (!img && resolveNodeFile(file_, relativeNodeFile(file_, *f)) == file_.lexically_normal()) {
            status_ = "A graph cannot contain itself";
          } else {
            pushUndo();
            graph_.node(id)->file = relativeNodeFile(file_, *f);
            changed = true;
          }
        }
        n = graph_.node(id);
      }
      if (!err.empty()) ImGui::PopStyleColor();
      if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", !err.empty() ? err.c_str() : n->file.empty() ? "Choose the file this node uses" : n->file.c_str());
      y += row;
    }
    // Inputs (left side): pin + label + inline value when unconnected.
    for (const PortDef* pp : inputs) {
      const PortDef& port = *pp;
      const ImVec2 c(p0.x, y + row * 0.5f);
      const bool linked = graph_.linkInto(id, port.name) != nullptr;
      if (connectable(port)) {
        inPins[{id, port.name}] = c;
        pinButton("in", port, true, c);
      }
      // A sub-graph slot is labelled, ranged and defaulted by the inner graph's param.
      std::string label = port.name;
      float lo = port.min, hi = port.max, def = port.def;
      if (sub) {
        const int slot = subgraphSlot(port.name);
        if (slot >= 0 && slot < static_cast<int>(sub->params.size())) {
          const auto& ip = sub->params[static_cast<size_t>(slot)];
          label = ip.name;
          lo = std::min(ip.min, ip.max);
          hi = std::max(ip.min, ip.max);
          def = ip.def;
        }
      }
      dl->PushClipRect(ImVec2(p0.x, y), ImVec2(p0.x + S(84), y + row), true);
      text(ImVec2(p0.x + S(12), y + S(3)), IM_COL32(200, 202, 210, 255), label.c_str());
      dl->PopClipRect();
      if (port.type == PortType::Float && !linked) {
        ImGui::SetCursorScreenPos(ImVec2(p0.x + S(86), y + S(1)));
        ImGui::SetNextItemWidth(nodeW - S(96));
        if (!port.choices.empty()) {
          const int cur = std::clamp(static_cast<int>(n->input(port.name)), 0, static_cast<int>(port.choices.size()) - 1);
          if (ImGui::BeginCombo(("##" + port.name).c_str(), port.choices[static_cast<size_t>(cur)].c_str())) {
            for (int k = 0; k < static_cast<int>(port.choices.size()); ++k)
              if (ImGui::Selectable(port.choices[static_cast<size_t>(k)].c_str(), k == cur)) {
                pushUndo();
                n->values[port.name] = static_cast<float>(k);
                changed = true;
              }
            ImGui::EndCombo();
          }
        } else {
          float v = sub && !n->values.count(port.name) ? def : n->input(port.name);
          const float speed = std::max(0.001f, (hi - lo) / 300.f);
          if (ImGui::DragFloat(("##" + port.name).c_str(), &v, speed, lo, hi, "%.3f")) {
            n->values[port.name] = v;
            changed = true;
          }
          if (ImGui::IsItemActivated()) pushUndo();
        }
      }
      y += row;
    }
    if (d->gpu && n->type != "output") {
      const GLuint t = previewValid_ ? preview_.nodeTexture(id) : 0;
      const ImVec2 a(p0.x + S(8), y + S(2)), b(p1.x - S(8), y + S(2) + thumbH);
      dl->AddRectFilled(a, b, IM_COL32(0, 0, 0, 255));
      if (t) dl->AddImage(texId(t), a, b, ImVec2(0, 1), ImVec2(1, 0));
    }
    ImGui::PopID();
  }

  // Links (under the nodes).
  dl->ChannelsSetCurrent(0);
  auto bezier = [&](ImVec2 a, ImVec2 b, ImU32 col, float thick) {
    const float dx = std::max(S(40), std::abs(b.x - a.x) * 0.5f);
    dl->AddBezierCubic(a, ImVec2(a.x + dx, a.y), ImVec2(b.x - dx, b.y), b, col, thick);
  };
  for (auto& l : graph_.links) {
    auto a = outPins.find({l.fromNode, l.fromPort});
    auto b = inPins.find({l.toNode, l.toPort});
    if (a == outPins.end() || b == inPins.end()) continue;
    const Node* from = graph_.node(l.fromNode);
    const PortDef* fp = from ? findDef(from->type)->output(l.fromPort) : nullptr;
    const bool fb = graph_.node(l.toNode) && graph_.node(l.toNode)->type == "feedback";
    bezier(a->second, b->second, fp ? pinColor(fp->type) : IM_COL32_WHITE, std::max(1.f, (fb ? 1.5f : 2.5f) * z));
  }
  if (linking_) {
    const auto& pins = linkFrom_.input ? inPins : outPins;
    auto it = pins.find({linkFrom_.node, linkFrom_.port});
    const ImVec2 m = io.MousePos;
    if (it != pins.end()) {
      if (linkFrom_.input) bezier(m, it->second, pinColor(linkFrom_.type), 2);
      else bezier(it->second, m, pinColor(linkFrom_.type), 2);
    }
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
      linking_ = false;
      if (hoveredPinValid && hoveredPin.input != linkFrom_.input && hoveredPin.node != linkFrom_.node) {
        const PinRef& out = linkFrom_.input ? hoveredPin : linkFrom_;
        const PinRef& in = linkFrom_.input ? linkFrom_ : hoveredPin;
        Graph before = graph_;
        std::string err;
        if (graph_.connect(out.node, out.port, in.node, in.port, &err)) {
          undo_.push_back(std::move(before));
          redo_.clear();
          edited();
        } else {
          status_ = "Can't connect: " + err;
        }
      }
    }
  }
  dl->ChannelsMerge();
  ImGui::PopStyleVar(2);
  ImGui::SetWindowFontScale(1.f);

  // Zoom readout and reset.
  {
    char zl[32];
    std::snprintf(zl, sizeof zl, "%d%%", static_cast<int>(std::lround(z * 100)));
    ImGui::SetCursorScreenPos(ImVec2(origin0.x + 8, origin0.y + size.y - ImGui::GetFrameHeight() - 6));
    if (ImGui::SmallButton(zl)) {
      zoom_ = 1;
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Mouse wheel zooms; click to reset to 100%%");
  }

  // Menus.
  if (canvasHovered && !nodeHovered && ImGui::IsMouseReleased(ImGuiMouseButton_Right) &&
      !ImGui::IsMouseDragging(ImGuiMouseButton_Right, 4)) {
    addX_ = (io.MousePos.x - origin.x) / z;
    addY_ = (io.MousePos.y - origin.y) / z;
    ImGui::OpenPopup("##addmenu");
  }
  if (canvasHovered && !nodeHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) selected_ = 0;
  if (ImGui::BeginPopup("##addmenu")) {
    for (const char* cat : {"Values", "Textures", "Graphs", "AI"}) {
      if (!ImGui::BeginMenu(cat)) continue;
      for (auto& d : nodeDefs()) {
        if (d.category != cat) continue;
        if (d.type == "output" && std::any_of(graph_.nodes.begin(), graph_.nodes.end(), [](const Node& n) { return n.type == "output"; }))
          continue;
        if (ImGui::MenuItem(d.label.c_str())) {
          pushUndo();
          selected_ = graph_.add(d.type, addX_, addY_).id;
          edited();
        }
      }
      ImGui::EndMenu();
    }
    ImGui::EndPopup();
  }
  if (ImGui::BeginPopup("##nodemenu")) {
    const Node* n = graph_.node(menuNode_);
    if (n && ImGui::MenuItem("Duplicate")) {
      pushUndo();
      Node copy = *n;
      Node& added = graph_.add(copy.type, copy.x + 30, copy.y + 30);
      added.values = copy.values;
      added.file = copy.file;
      selected_ = added.id;
      edited();
    }
    n = graph_.node(menuNode_);
    if (n && n->type == "subgraph" && !n->file.empty() && ImGui::MenuItem("Open sub-graph")) {
      const auto f = resolveNodeFile(file_, n->file);
      std::string err;
      if (!open(f, err)) status_ = "Can't open: " + err;
      ImGui::EndPopup();
      ImGui::SetCursorScreenPos(origin0);
      ImGui::Dummy(size);
      return;
    }
    n = graph_.node(menuNode_);
    if (n && ImGui::MenuItem("Delete", "Del", false, n->type != "output")) {
      pushUndo();
      graph_.remove(menuNode_);
      selected_ = 0;
      edited();
    }
    ImGui::EndPopup();
  }
  if (selected_ && ImGui::IsWindowFocused() && !io.WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Delete, false)) {
    const Node* n = graph_.node(selected_);
    if (n && n->type != "output") {
      pushUndo();
      graph_.remove(selected_);
      selected_ = 0;
      edited();
    }
  }
  if (changed) edited();
  // Reserve the canvas area so the child window doesn't scroll.
  ImGui::SetCursorScreenPos(origin0);
  ImGui::Dummy(size);
}

}  // namespace palantir::ui
