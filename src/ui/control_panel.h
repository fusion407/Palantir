// Control window UI (Dear ImGui). Reads the model, emits Commands — it never
// mutates the Composition directly.
#pragma once

#include <array>
#include <filesystem>
#include <map>
#include <memory>
#include <future>
#include <optional>
#include <string>
#include <vector>

#include "control/artnet.h"
#include "control/router.h"
#include "core/engine.h"
#include "core/media_relink.h"
#include "render/compositor.h"

namespace palantir::ui {

enum class LibKind { Unsupported, Generator, Movie, Effect, Mixer };  // Mixer: an FFGL mixer, used as a blend mode

// Classifies a file for the library / drag-and-drop (parses ISF headers).
LibKind classifyFile(const std::filesystem::path& p);

// Library folders (next to the exe by default). Files dropped on the library are copied
// into the folder for their kind.
struct LibraryDirs {
  std::filesystem::path shaders, effects, graphs, media, plugins;
};

struct BrowserEntry {
  std::filesystem::path path;
  LibKind kind;
  std::string label;            // path inside its library folder, e.g. "test/clip.mp4"
  std::filesystem::path root;   // the library folder it is in
};

// Live-control settings and status shared between the shell and the UI.
struct ControlState {
  control::Router* router = nullptr;
  std::vector<std::string> midiIns, midiOuts;
  int midiIn = -1, midiOut = -1;
  bool midiRequested = false;  // UI picked new ports
  std::string midiStatus;
  bool oscEnabled = true;
  int oscInPort = 7000;
  char oscOutHost[64] = "127.0.0.1";
  int oscOutPort = 7001;
  bool oscRequested = false;  // UI changed OSC settings
  std::string oscStatus;
  std::filesystem::path presetDir;  // controller mapping presets (*.json)
  std::string lastInput;            // most recent controller input, for display
  std::string apiStatus;            // REST/WebSocket server status
  bool followMidiClock = false;     // take tempo and Start from the MIDI input's clock
  bool link = false;                // Ableton Link session on
  int linkPeers = 0;
  bool readTimecode = false;        // decode LTC from the audio input
  std::string timecode;             // current LTC ("" when not locked)
  int timecodeFps = 0;
  int ltcChannel = -1;              // audio input channel carrying LTC (-1 = all channels mixed)
  int audioChannels = 0;            // channels of the open audio input
  std::string midiClockStatus;
};

enum class FileAction { None, New, Open, Save, SaveAs };

// State shared between the app shell and the UI.
struct AppState {
  // Files.
  FileAction fileAction = FileAction::None;
  std::string fileLabel = "Untitled";  // shown in the toolbar
  bool dirty = false;
  std::string fileStatus;
  std::string perfReport;  // per-stage timing and movie decode health, refreshed every second
  // Recording.
  bool recordToggle = false;
  bool recording = false;
  double recordSeconds = 0;
  uint64_t recordDropped = 0;
  std::string recordStatus;
  // Spout.
  bool spoutOut = false;
  char spoutName[64] = "Palantir";
  std::vector<std::string> spoutSenders;
  bool spoutRefresh = true;
  bool ndiOut = false;              // send the output over NDI
  bool ndiAudio = true;             // ... with the audio input as its sound
  int ndiFps = 60;                  // ... at this many frames a second
  char ndiName[64] = "Palantir";
  std::vector<std::string> ndiSources;
  bool ndiAvailable = false;
  std::string ndiStatus;
  std::vector<std::string> cameras;  // capture devices            // why NDI is unavailable, or the connection count
  bool undoRequested = false, redoRequested = false;
  int monitor = 0;
  bool fullscreen = false;
  bool toggleRequested = false;
  std::vector<std::string> monitorNames;
  // Read-only inputs for display.
  core::ModContext mod;
  std::string audioStatus;
  bool audioListRequested = false;  // the input list was opened: look for devices again
  // Sound out: movie clips' sound tracks.
  std::vector<std::string> soundDevices;
  int soundDevice = -1;          // -1 = the system default output
  bool soundRequested = false;   // UI picked another output
  std::string soundStatus;
  float soundVolume = 1.f;
  float soundPeak = 0.f;
  // Preview sound: its own volume; by default muted while the output is playing sound.
  float previewVolume = 1.f;
  bool previewAutoMute = true;
  bool previewMutedByOutput = false;  // set by the app each frame
  bool previewHasSound = false;       // the previewed clip has a sound track
  std::vector<std::string> audioDevices;
  int audioDevice = -1;          // -1 = system default
  bool audioRequested = false;   // UI picked another device
  std::array<float, 48> spectrum{};
  ControlState control;
  bool openControlTab = false;  // select the Control tab on the next frame
  bool showOutputEditor = false;
  // Node graphs.
  std::filesystem::path editGraph;   // UI asked to open this graph in the editor
  std::filesystem::path graphDir;    // where new graphs are created
  bool graphEditorFocused = false;   // the editor has the keyboard: skip global shortcuts
  uint64_t dmxPackets = 0;
  // Art-Net discovery (off until asked: it listens on the shared port 6454).
  // Missing media (files the composition uses that are not on disk).
  std::vector<core::MissingFile> missingMedia;
  bool showMissing = false;  // the relink window
  // Crash recovery: shown while non-empty; the window sets recoveryAction (1 open, 2 discard).
  bool cameraModesChanged = false;  // a camera mode was picked: the app saves them
  std::string recoveryText;
  int recoveryAction = 0;
  bool artnetDiscover = false;
  bool artnetPollNow = false;
  std::vector<control::ArtNode> artnetNodes;
  std::string artnetStatus;
};

class ControlPanel {
 public:
  void setLibrary(LibraryDirs dirs);
  void rescan();

  // Draws one frame of UI and appends the user's actions to `out`.
  void draw(const core::Engine& engine, render::Compositor& comp, AppState& app, double fps,
            std::vector<core::Command>& out);

  // OS drag-and-drop at window position (x, y): files dropped on the library are copied
  // into it; anywhere else they are assigned starting at the hovered cell.
  void onFilesDropped(const std::vector<std::filesystem::path>& files, const core::Composition& comp,
                      std::vector<core::Command>& out, float x = -1, float y = -1);
  // Copies files into the library folders (in the background); returns how many were accepted.
  int importFiles(const std::vector<std::filesystem::path>& files);
  // Messages from finished imports (for the UI and tests). Rescans when an import finished.
  std::vector<std::string> pollImports();
  const std::vector<BrowserEntry>& entries() const { return entries_; }
  // Shows a video or generator file in the preview (as clicking it in the library does).
  bool previewFile(const std::filesystem::path& file);

 private:
  void drawMissingMedia(AppState& app, std::vector<core::Command>& out);
  char relinkFolder_[512] = "";
  std::string relinkStatus_;
  void drawToolbar(const core::Engine& engine, AppState& app, double fps, std::vector<core::Command>& out);
  void drawClock(const core::Engine& engine, std::vector<core::Command>& out);
  void drawAudio(AppState& app);
  void drawGrid(const core::Engine& engine, render::Compositor& rc, std::vector<core::Command>& out);
  void drawBrowser(const core::Composition& comp, AppState& app, std::vector<core::Command>& out);
  void drawLibraryEntry(size_t i, AppState& app, const char* shown = nullptr);
  // One folder level of a library section ("" = its top), as a tree.
  void drawLibraryFolder(LibKind kind, const std::filesystem::path& primary, const std::string& prefix,
                         const core::Composition& comp, AppState& app, std::vector<core::Command>& out);
  // Moves a library file into `dir`; clips using it follow it.
  void moveLibraryFile(size_t entry, const std::filesystem::path& dir, const core::Composition& comp,
                       std::vector<core::Command>& out);
  // Drop target for library files on the last item: moves the dropped file into `dir` (relative to its library folder).
  void acceptFileMove(const std::string& relDir, const core::Composition& comp, std::vector<core::Command>& out);
  void drawPreviewAndOutput(const core::Engine& engine, render::Compositor& rc, AppState& app, std::vector<core::Command>& out);
  void previewLibraryEntry(const BrowserEntry& e);
  bool libraryChangedOnDisk();  // (walks the folders now; after the app's own changes)
  void pollLibraryOnDisk();     // every 2 s, in the background
  void drawControl(const core::Engine& engine, ControlState& cs, std::vector<core::Command>& out);
  void drawProperties(const core::Engine& engine, render::Compositor& rc, const core::ModContext& mod,
                      std::vector<core::Command>& out);
  void drawEffects(const core::Engine& engine, render::Compositor& rc, const core::Target& target,
                   const core::ModContext& mod, std::vector<core::Command>& out);
  void dropEffectTarget(const core::Target& target, std::vector<core::Command>& out);
  void drawOutputEditor(const core::Engine& engine, render::Compositor& rc, AppState& app, std::vector<core::Command>& out);
  void drawParamRow(const core::Param& p, const core::ModContext& mod, std::vector<core::Command>& out);
  // In learn mode, arms `a` and returns true (the click must not perform the action).
  bool learnClick(const control::Action& a);
  bool learning() const { return router_ && router_->learnMode; }

  LibraryDirs libDirs_;
  std::vector<std::filesystem::path> dirs_;
  std::vector<BrowserEntry> entries_;
  char libFilter_[64] = "";
  std::vector<std::pair<std::filesystem::path, std::string>> folders_;  // (library folder, "sub/dir") incl. empty ones
  std::filesystem::path newFolderParent_;  // the New folder popup makes a folder here
  bool openNewFolder_ = false;
  char newFolderName_[96] = "";
  std::string newFolderError_;
  std::vector<std::filesystem::path> pendingDeletes_;  // moved files still open somewhere: removed once released
  float libRect_[4] = {0, 0, 0, 0};  // library list on screen (x0, y0, x1, y1), for OS drops
  uint64_t libSignature_ = 0;
  std::future<uint64_t> libScan_;
  double nextLibCheck_ = 0;
  std::string libStatus_;
  struct ImportJob;
  std::shared_ptr<ImportJob> import_;
  // Preview: a library file or the selected grid clip, playing on its own.
  enum class PreviewFrom { None, Library, Grid };
  PreviewFrom previewFrom_ = PreviewFrom::None;
  std::filesystem::path previewPath_;      // library file being previewed
  std::optional<core::Clip> previewClip_;  // the library file as a clip
  core::Composition previewScratch_;       // gives the preview clip's params ids
  uint64_t previewKey_ = 0;                // what is previewed (restarts it on change)
  double previewStart_ = 0;
  int lastSelLayer_ = -1, lastSelColumn_ = -1;
  int outputView_ = -1;                    // -1 = composition, else screen index
  float libW_ = 0, viewW_ = 0;             // column widths (0 = pick from the window size)
  std::vector<std::string> spoutSenders_;  // snapshot for drag payloads
  std::vector<std::string> ndiSources_;
  std::vector<std::string> cameras_;
  int hoveredLayer_ = -1, hoveredColumn_ = -1;
  core::Target selection_ = core::Target::composition();
  control::Router* router_ = nullptr;
  AppState* app_ = nullptr;
  // Toolbar groups' widths from the last frame: a group that no longer fits moves to the next row.
  static constexpr int kToolbarGroups = 8;
  float toolbarW_[kToolbarGroups] = {};
  std::map<uint64_t, std::string> paths_;  // param id -> address, refreshed each frame
  char presetName_[64] = "my-controller";
  char deckName_[64] = "";
  // Advanced output editor state.
  core::OutputSetup edit_;
  bool editing_ = false;
  int selScreen_ = 0, selSlice_ = 0, selFixture_ = 0, dragIn_ = -1, dragOut_ = -1;
};

// Draws one parameter row (value + modulation source). Exposed for reuse.
void drawParam(const core::Param& p, const core::ModContext& mod, std::vector<core::Command>& out);

}  // namespace palantir::ui
