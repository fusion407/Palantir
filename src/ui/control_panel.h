// Control window UI (Dear ImGui). Reads the model, emits Commands — it never
// mutates the Composition directly.
#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "core/engine.h"
#include "render/compositor.h"

namespace palantir::ui {

struct BrowserEntry {
  std::filesystem::path path;
  core::SourceKind kind;
  std::string label;
};

struct AppState {
  bool undoRequested = false, redoRequested = false;
  int monitor = 0;
  bool fullscreen = false;
  bool toggleRequested = false;
  std::vector<std::string> monitorNames;
};

class ControlPanel {
 public:
  void setLibrary(std::vector<std::filesystem::path> dirs);
  void rescan();

  // Draws one frame of UI and appends the user's actions to `out`.
  void draw(const core::Engine& engine, render::Compositor& comp, AppState& app, double fps,
            std::vector<core::Command>& out);

  // OS drag-and-drop: assign the dropped files starting at the hovered cell.
  void onFilesDropped(const std::vector<std::filesystem::path>& files, const core::Composition& comp,
                      std::vector<core::Command>& out);

 private:
  void drawToolbar(const core::Engine& engine, AppState& app, double fps, std::vector<core::Command>& out);
  void drawGrid(const core::Composition& comp, render::Compositor& rc, std::vector<core::Command>& out);
  void drawBrowser();

  std::vector<std::filesystem::path> dirs_;
  std::vector<BrowserEntry> entries_;
  int hoveredLayer_ = -1, hoveredColumn_ = -1;
};

// Classifies a file as a clip source, or returns false if unsupported.
bool classifySource(const std::filesystem::path& p, core::SourceKind& kind);

}  // namespace palantir::ui
