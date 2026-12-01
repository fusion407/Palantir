#include "ui/graph_editor.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include <imgui.h>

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

float nodeHeight(const Node& n, const NodeDef& d) {
  float h = kHeader + kRow * static_cast<float>(d.outputs.size() + d.inputs.size()) + 6;
  if (n.type == "param") h += kRow;
  if (d.gpu && n.type != "output") h += kThumbH + 6;
  return h;
}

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
  dirtyAt_ = -1;
  status_ = "Opened " + file.filename().string();
  open_ = true;
  std::string err;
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
  ImGui::TextDisabled("|  right-click: add node   drag pins: connect   middle-drag: pan   Del: delete   Ctrl+Z: undo");
  ImGui::SameLine(ImGui::GetWindowWidth() - 260);
  ImGui::TextDisabled("%s", dirtyAt_ >= 0 ? "Unsaved edits" : status_.c_str());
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

void GraphEditor::drawCanvas() {
  ImDrawList* dl = ImGui::GetWindowDrawList();
  const ImGuiIO& io = ImGui::GetIO();
  const ImVec2 origin0 = ImGui::GetCursorScreenPos();
  const ImVec2 size = ImGui::GetContentRegionAvail();
  const ImVec2 origin(origin0.x + scrollX_, origin0.y + scrollY_);
  const bool canvasHovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);

  // Grid.
  dl->AddRectFilled(origin0, ImVec2(origin0.x + size.x, origin0.y + size.y), IM_COL32(24, 25, 30, 255));
  const float step = 32;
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
    const ImVec2 p0(origin.x + n->x, origin.y + n->y);
    const float h = nodeHeight(*n, *d);
    const ImVec2 p1(p0.x + kNodeW, p0.y + h);
    const bool sel = selected_ == id;
    dl->AddRectFilled(p0, p1, IM_COL32(44, 46, 56, 245), 6);
    const ImU32 head = d->gpu ? IM_COL32(52, 84, 140, 255) : IM_COL32(120, 92, 36, 255);
    dl->AddRectFilled(p0, ImVec2(p1.x, p0.y + kHeader), head, 6, ImDrawFlags_RoundCornersTop);
    dl->AddRect(p0, p1, sel ? IM_COL32(255, 255, 255, 220) : IM_COL32(80, 84, 98, 255), 6, 0, sel ? 2.f : 1.f);
    dl->AddText(ImVec2(p0.x + 8, p0.y + 4), IM_COL32(240, 240, 245, 255),
                n->type == "param" && !n->name.empty() ? ("Param: " + n->name).c_str() : d->label.c_str());
    if (ImGui::IsMouseHoveringRect(p0, p1)) nodeHovered = true;

    // Title bar: select + drag.
    ImGui::SetCursorScreenPos(p0);
    ImGui::InvisibleButton("title", ImVec2(kNodeW, kHeader));
    if (ImGui::IsItemActivated()) { selected_ = id; pushUndo(); draggingNode_ = false; }
    if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 1)) {
      n->x += io.MouseDelta.x;
      n->y += io.MouseDelta.y;
      draggingNode_ = true;
    }
    if (ImGui::IsItemDeactivated()) {
      if (draggingNode_) edited();
      else if (!undo_.empty()) undo_.pop_back();  // a click, not a move
      draggingNode_ = false;
    }
    if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) { menuNode_ = id; selected_ = id; ImGui::OpenPopup("##nodemenu"); }

    float y = p0.y + kHeader + 2;
    auto pinButton = [&](const char* tag, const PortDef& port, bool isInput, ImVec2 c) {
      ImGui::SetCursorScreenPos(ImVec2(c.x - kPin - 3, c.y - kPin - 3));
      ImGui::PushID(tag);
      ImGui::PushID(port.name.c_str());
      ImGui::InvisibleButton("pin", ImVec2(2 * kPin + 6, 2 * kPin + 6));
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
      dl->AddCircleFilled(c, hov ? kPin + 1.5f : kPin, linked ? pinColor(port.type) : IM_COL32(30, 32, 38, 255));
      dl->AddCircle(c, hov ? kPin + 1.5f : kPin, pinColor(port.type), 0, 1.5f);
    };

    // Outputs (right side), with the live value of Float outputs.
    for (auto& port : d->outputs) {
      const ImVec2 c(p1.x, y + kRow * 0.5f);
      outPins[{id, port.name}] = c;
      char label[96];
      if (port.type == PortType::Float && previewValid_)
        std::snprintf(label, sizeof label, "%s  %.3f", port.name.c_str(), preview_.values().output(id, port.name));
      else
        std::snprintf(label, sizeof label, "%s", port.name.c_str());
      const float tw = ImGui::CalcTextSize(label).x;
      dl->AddText(ImVec2(p1.x - 14 - tw, y + 3), IM_COL32(200, 202, 210, 255), label);
      pinButton("out", port, false, c);
      y += kRow;
    }
    // Param node: its name.
    if (n->type == "param") {
      ImGui::SetCursorScreenPos(ImVec2(p0.x + 10, y + 1));
      ImGui::SetNextItemWidth(kNodeW - 20);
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
      y += kRow;
    }
    // Inputs (left side): pin + label + inline value when unconnected.
    for (auto& port : d->inputs) {
      const ImVec2 c(p0.x, y + kRow * 0.5f);
      const bool linked = graph_.linkInto(id, port.name) != nullptr;
      if (connectable(port)) {
        inPins[{id, port.name}] = c;
        pinButton("in", port, true, c);
      }
      dl->AddText(ImVec2(p0.x + 12, y + 3), IM_COL32(200, 202, 210, 255), port.name.c_str());
      if (port.type == PortType::Float && !linked) {
        ImGui::SetCursorScreenPos(ImVec2(p0.x + 86, y + 1));
        ImGui::SetNextItemWidth(kNodeW - 96);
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
          float v = n->input(port.name);
          const float speed = std::max(0.001f, (port.max - port.min) / 300.f);
          if (ImGui::DragFloat(("##" + port.name).c_str(), &v, speed, port.min, port.max, "%.3f")) {
            n->values[port.name] = v;
            changed = true;
          }
          if (ImGui::IsItemActivated()) pushUndo();
        }
      }
      y += kRow;
    }
    if (d->gpu && n->type != "output") {
      const GLuint t = previewValid_ ? preview_.nodeTexture(id) : 0;
      const ImVec2 a(p0.x + 8, y + 2), b(p1.x - 8, y + 2 + kThumbH);
      dl->AddRectFilled(a, b, IM_COL32(0, 0, 0, 255));
      if (t) dl->AddImage(texId(t), a, b, ImVec2(0, 1), ImVec2(1, 0));
    }
    ImGui::PopID();
    n = graph_.node(id);  // (vector may not reallocate here, but stay safe)
  }

  // Links (under the nodes).
  dl->ChannelsSetCurrent(0);
  auto bezier = [&](ImVec2 a, ImVec2 b, ImU32 col, float thick) {
    const float dx = std::max(40.f, std::abs(b.x - a.x) * 0.5f);
    dl->AddBezierCubic(a, ImVec2(a.x + dx, a.y), ImVec2(b.x - dx, b.y), b, col, thick);
  };
  for (auto& l : graph_.links) {
    auto a = outPins.find({l.fromNode, l.fromPort});
    auto b = inPins.find({l.toNode, l.toPort});
    if (a == outPins.end() || b == inPins.end()) continue;
    const Node* from = graph_.node(l.fromNode);
    const PortDef* fp = from ? findDef(from->type)->output(l.fromPort) : nullptr;
    const bool fb = graph_.node(l.toNode) && graph_.node(l.toNode)->type == "feedback";
    bezier(a->second, b->second, fp ? pinColor(fp->type) : IM_COL32_WHITE, fb ? 1.5f : 2.5f);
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

  // Menus.
  if (canvasHovered && !nodeHovered && ImGui::IsMouseReleased(ImGuiMouseButton_Right) &&
      !ImGui::IsMouseDragging(ImGuiMouseButton_Right, 4)) {
    addX_ = io.MousePos.x - origin.x;
    addY_ = io.MousePos.y - origin.y;
    ImGui::OpenPopup("##addmenu");
  }
  if (canvasHovered && !nodeHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) selected_ = 0;
  if (ImGui::BeginPopup("##addmenu")) {
    for (const char* cat : {"Values", "Textures"}) {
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
      selected_ = added.id;
      edited();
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
