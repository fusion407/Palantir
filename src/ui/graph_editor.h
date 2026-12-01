// Node-graph editor window (Dear ImGui): edits a .pgraph file with a live
// preview. Edits are saved automatically shortly after they happen; the
// compositor hot-reloads the file wherever it is used, and the engine rebuilds
// the parameters of clips and effects that use it.
#pragma once

#include <filesystem>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "core/graph.h"
#include "render/compositor.h"
#include "render/graph_renderer.h"

namespace palantir::ui {

// Writes a starter graph to a new file in `dir` and returns its path (empty on failure).
std::filesystem::path createGraphFile(const std::filesystem::path& dir, bool effect, std::string& error);

class GraphEditor {
 public:
  ~GraphEditor();
  bool open(const std::filesystem::path& file, std::string& error);
  bool isOpen() const { return open_; }
  const std::filesystem::path& file() const { return file_; }
  // Draws the window. `input` feeds an effect graph's Input node in the preview.
  void draw(const core::ModContext& mod, GLuint input);
  // True while the editor window has keyboard focus (the app then skips its global shortcuts).
  bool focused() const { return focused_; }
  // Writes pending edits now.
  void flush();
  // Renders the preview once without UI (tests / capture). Returns the preview texture.
  GLuint renderPreview(const core::ModContext& mod, GLuint input);
  bool readPreviewRGBA(std::vector<unsigned char>& rgba, int& w, int& h);
  core::graph::Graph& graph() { return graph_; }
  void edited();  // call after changing graph() directly
  void setZoom(float z) { zoom_ = z < 0.3f ? 0.3f : z > 2.f ? 2.f : z; }

 private:
  struct PinRef {
    uint64_t node = 0;
    std::string port;
    bool input = false;
    core::graph::PortType type = core::graph::PortType::Float;
  };
  void pushUndo();
  void save();
  void drawCanvas();
  void drawSide(GLuint input);
  const core::graph::SubgraphInfo& subInfo(const core::graph::Node& n);
  std::vector<const core::graph::PortDef*> visibleInputs(const core::graph::Node& n, const core::graph::NodeDef& d);

  bool open_ = false, focused_ = false;
  std::filesystem::path file_;
  core::graph::Graph graph_;
  std::vector<core::graph::Graph> undo_, redo_;
  double dirtyAt_ = -1;
  std::string status_, error_;
  // Canvas.
  float scrollX_ = 0, scrollY_ = 0;
  float zoom_ = 1;
  std::map<std::filesystem::path, std::pair<double, core::graph::SubgraphInfo>> subInfo_;  // checked at, info
  double depCheckAt_ = 0;
  uint64_t selected_ = 0;
  bool draggingNode_ = false;
  bool linking_ = false;
  PinRef linkFrom_;
  float addX_ = 0, addY_ = 0;  // where the add menu puts a node
  uint64_t menuNode_ = 0;
  // Preview.
  render::GraphInstance preview_;
  render::RenderTarget previewRT_;
  GLuint vao_ = 0;
  bool previewValid_ = false;
  core::ModContext mod_;
};

}  // namespace palantir::ui
