// Palantir M1 — clip grid + Hap playback + layer compositing.
//
//   palantir [--shaders DIR] [--media DIR] [--empty] [--output-monitor N] [--fullscreen]
//            [--trigger-column N] [--frames N] [--capture out.ppm] [--capture-ui ui.ppm]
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
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "core/engine.h"
#include "media/hap_player.h"
#include "render/compositor.h"
#include "render/gl.h"
#include "ui/control_panel.h"

namespace fs = std::filesystem;
using namespace palantir;

namespace {

struct Options {
  fs::path shaders, media;
  bool empty = false;
  int outputMonitor = -1;  // -1 = last monitor
  bool fullscreen = false;
  int triggerColumn = -1;  // 1-based on the command line
  int frames = 0;
  fs::path capture, captureUi;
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
    else if (s == "--media") o.media = next();
    else if (s == "--empty") o.empty = true;
    else if (s == "--output-monitor") o.outputMonitor = std::stoi(next());
    else if (s == "--fullscreen") o.fullscreen = true;
    else if (s == "--trigger-column") o.triggerColumn = std::stoi(next());
    else if (s == "--frames") o.frames = std::stoi(next());
    else if (s == "--capture") o.capture = next();
    else if (s == "--capture-ui") o.captureUi = next();
    else std::fprintf(stderr, "unknown argument: %s\n", s.c_str());
  }
  const fs::path exeDir = fs::absolute(argv[0]).parent_path();
  if (o.shaders.empty()) o.shaders = findDir(exeDir, "shaders");
  if (o.media.empty()) o.media = findDir(exeDir, "media");
  return o;
}

std::vector<fs::path> listFiles(const fs::path& dir, core::SourceKind want) {
  std::vector<fs::path> out;
  std::error_code ec;
  for (auto& e : fs::recursive_directory_iterator(dir, ec)) {
    core::SourceKind k;
    if (e.is_regular_file() && ui::classifySource(e.path(), k) && k == want) out.push_back(e.path());
  }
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

struct Output {
  GLFWwindow* window = nullptr;
  GLuint vao = 0;
  bool fullscreen = false;
  int wx = 120, wy = 120, ww = 960, wh = 540;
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
  } else if (o.fullscreen) {
    glfwSetWindowMonitor(o.window, nullptr, o.wx, o.wy, o.ww, o.wh, 0);
  }
  o.fullscreen = on;
}

std::vector<fs::path> g_dropped;

}  // namespace

int main(int argc, char** argv) {
  const Options opt = parseArgs(argc, argv);

  glfwSetErrorCallback([](int code, const char* msg) { std::fprintf(stderr, "[glfw %d] %s\n", code, msg); });
  if (!glfwInit()) return 1;
  glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
  glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 1);
  glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
  glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GLFW_TRUE);

  GLFWwindow* control = glfwCreateWindow(1500, 860, "Palantir — Control", nullptr, nullptr);
  if (!control) { glfwTerminate(); return 1; }
  Output out;
  out.window = glfwCreateWindow(out.ww, out.wh, "Palantir — Output", nullptr, control);  // shares textures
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
  ImGui::StyleColorsDark();
  ImGui_ImplGlfw_InitForOpenGL(control, true);
  ImGui_ImplOpenGL3_Init("#version 410 core");

  glfwSetDropCallback(control, [](GLFWwindow*, int n, const char** paths) {
    for (int i = 0; i < n; ++i) g_dropped.emplace_back(reinterpret_cast<const char8_t*>(paths[i]));
  });

  // Model.
  core::Engine engine(core::makeDefaultComposition(3, 6));
  if (!opt.empty) {
    // Build the demo on a scratch engine, then adopt its composition so it carries no undo history.
    core::Engine scratch(core::makeDefaultComposition(3, 6));
    std::vector<fs::path> opaque, alpha;
    for (auto& p : listFiles(opt.media, core::SourceKind::Movie)) {
      media::HapInfo info;
      std::string e;
      if (media::probeHap(p, info, e)) (info.kind == media::HapKind::DXT5 ? alpha : opaque).push_back(p);
      else std::fprintf(stderr, "[media] skip %s: %s\n", p.filename().string().c_str(), e.c_str());
    }
    const auto gens = listFiles(opt.shaders, core::SourceKind::Generator);
    auto fill = [&](int layer, const std::vector<fs::path>& files, core::SourceKind kind) {
      for (int c = 0; c < 6 && !files.empty(); ++c)
        scratch.apply(core::cmd::AssignClip{layer, c, {kind, files[static_cast<size_t>(c) % files.size()]}, ""});
    };
    fill(0, opaque, core::SourceKind::Movie);
    fill(1, gens, core::SourceKind::Generator);
    fill(2, alpha, core::SourceKind::Movie);
    scratch.apply(core::cmd::SetLayerBlend{1, core::BlendMode::Screen});
    scratch.apply(core::cmd::SetLayerOpacity{1, 0.6f});
    engine = core::Engine(scratch.composition());
    std::printf("[demo] %zu opaque movies, %zu generators, %zu alpha movies\n", opaque.size(), gens.size(), alpha.size());
  }
  if (opt.triggerColumn > 0) engine.apply(core::cmd::TriggerColumn{opt.triggerColumn - 1});

  ui::ControlPanel panel;
  panel.setLibrary({opt.shaders, opt.media});
  ui::AppState app;
  {
    int n = 0;
    GLFWmonitor** mons = glfwGetMonitors(&n);
    for (int i = 0; i < n; ++i) app.monitorNames.push_back(std::to_string(i + 1) + ": " + glfwGetMonitorName(mons[i]));
    app.monitor = opt.outputMonitor >= 0 ? opt.outputMonitor : n - 1;
  }
  if (opt.fullscreen) { setOutputFullscreen(out, true, app.monitor); app.fullscreen = true; }

  uint64_t seenRevision = engine.revision();
  double fpsTimer = glfwGetTime(), fps = 0;
  int fpsFrames = 0, frame = 0;
  std::vector<core::Command> commands;

  while (!glfwWindowShouldClose(control) && !glfwWindowShouldClose(out.window)) {
    glfwPollEvents();
    const double now = glfwGetTime();
    engine.setTime(now);

    // ---- UI → commands → engine ------------------------------------------
    glfwMakeContextCurrent(control);
    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    ImGui::NewFrame();
    commands.clear();
    panel.draw(engine, compositor, app, fps, commands);
    if (!g_dropped.empty()) { panel.onFilesDropped(g_dropped, engine.composition(), commands); g_dropped.clear(); }
    for (auto& c : commands) engine.apply(c);
    if (app.undoRequested) engine.undo();
    if (app.redoRequested) engine.redo();
    app.undoRequested = app.redoRequested = false;
    if (app.toggleRequested) {
      setOutputFullscreen(out, !app.fullscreen, app.monitor);
      app.fullscreen = out.fullscreen;
      app.toggleRequested = false;
    }
    if (engine.revision() != seenRevision) { compositor.collect(engine.composition()); seenRevision = engine.revision(); }

    // ---- render ------------------------------------------------------------
    compositor.render(engine.composition(), now);

    const bool lastFrame = opt.frames > 0 && frame + 1 >= opt.frames;
    if (lastFrame && !opt.capture.empty()) {
      std::vector<unsigned char> rgb;
      const bool ok = compositor.readFinalPixels(rgb) &&
                      writePPM(opt.capture, rgb, compositor.width(), compositor.height());
      std::printf("[capture] %s %s\n", opt.capture.string().c_str(), ok ? "ok" : "FAILED");
    }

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
    glfwSwapBuffers(control);

    // ---- output window -------------------------------------------------------
    glfwMakeContextCurrent(out.window);
    int ow, oh;
    glfwGetFramebufferSize(out.window, &ow, &oh);
    if (ow > 0 && oh > 0)
      compositor.drawTexture(compositor.finalTexture(), out.vao, ow, oh, true, compositor.width(), compositor.height());
    glfwSwapBuffers(out.window);

    ++fpsFrames;
    if (now - fpsTimer >= 1.0) {
      fps = fpsFrames / (now - fpsTimer);
      if (opt.frames > 0) std::printf("[fps] %.1f\n", fps);
      fpsTimer = now;
      fpsFrames = 0;
    }
    ++frame;
    if (lastFrame) break;
  }

  glfwMakeContextCurrent(out.window);
  gl::glDeleteVertexArrays(1, &out.vao);
  glfwMakeContextCurrent(control);
  ImGui_ImplOpenGL3_Shutdown();
  ImGui_ImplGlfw_Shutdown();
  ImGui::DestroyContext();
  compositor.shutdown();
  glfwDestroyWindow(out.window);
  glfwDestroyWindow(control);
  glfwTerminate();
  return 0;
}
