// Palantir M0 — one output window rendering ISF generators.
//
//   palantir [shader-dir] [--monitor N] [--fullscreen] [--frames N] [--capture out.ppm]
//
// Keys: Left/Right = previous/next shader, F = toggle fullscreen, R = reload, Esc = quit.
// Shaders hot-reload when their file changes on disk.

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "render/gl.h"
#include "render/isf.h"

namespace fs = std::filesystem;
using namespace palantir;

namespace {

struct Options {
  fs::path shaderDir;
  int monitor = 0;
  bool fullscreen = false;
  int frames = 0;  // 0 = run until closed
  fs::path capture;
};

struct App {
  Options opt;
  GLFWwindow* window = nullptr;
  std::vector<fs::path> shaders;
  int current = 0;
  isf::Shader shader;
  fs::file_time_type loadedMtime{};
  std::string lastError;
  bool fullscreen = false;
  int windowedX = 100, windowedY = 100, windowedW = 1280, windowedH = 720;
};

std::vector<fs::path> listShaders(const fs::path& dir) {
  std::vector<fs::path> out;
  std::error_code ec;
  for (auto& e : fs::directory_iterator(dir, ec)) {
    auto ext = e.path().extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (e.is_regular_file() && (ext == ".fs" || ext == ".isf")) out.push_back(e.path());
  }
  std::sort(out.begin(), out.end());
  return out;
}

void loadCurrent(App& a) {
  if (a.shaders.empty()) return;
  const auto& p = a.shaders[static_cast<size_t>(a.current)];
  std::error_code ec;
  a.loadedMtime = fs::last_write_time(p, ec);
  std::string err;
  if (isf::load(p, a.shader, err)) {
    a.lastError.clear();
    std::printf("[isf] loaded %s (%zu inputs)\n", p.filename().string().c_str(), a.shader.inputs.size());
  } else {
    a.lastError = err;
    std::fprintf(stderr, "[isf] %s: %s\n", p.filename().string().c_str(), err.c_str());
  }
}

GLFWmonitor* pickMonitor(int index) {
  int count = 0;
  GLFWmonitor** mons = glfwGetMonitors(&count);
  if (count == 0) return nullptr;
  return mons[std::clamp(index, 0, count - 1)];
}

void setFullscreen(App& a, bool on) {
  if (on == a.fullscreen) return;
  if (on) {
    glfwGetWindowPos(a.window, &a.windowedX, &a.windowedY);
    glfwGetWindowSize(a.window, &a.windowedW, &a.windowedH);
    GLFWmonitor* m = pickMonitor(a.opt.monitor);
    const GLFWvidmode* mode = glfwGetVideoMode(m);
    glfwSetWindowMonitor(a.window, m, 0, 0, mode->width, mode->height, mode->refreshRate);
  } else {
    glfwSetWindowMonitor(a.window, nullptr, a.windowedX, a.windowedY, a.windowedW, a.windowedH, 0);
  }
  a.fullscreen = on;
}

void onKey(GLFWwindow* w, int key, int, int action, int) {
  if (action != GLFW_PRESS) return;
  auto& a = *static_cast<App*>(glfwGetWindowUserPointer(w));
  const int n = static_cast<int>(a.shaders.size());
  switch (key) {
    case GLFW_KEY_ESCAPE: glfwSetWindowShouldClose(w, GLFW_TRUE); break;
    case GLFW_KEY_RIGHT: if (n) { a.current = (a.current + 1) % n; loadCurrent(a); } break;
    case GLFW_KEY_LEFT: if (n) { a.current = (a.current + n - 1) % n; loadCurrent(a); } break;
    case GLFW_KEY_R: a.shaders = listShaders(a.opt.shaderDir); loadCurrent(a); break;
    case GLFW_KEY_F: setFullscreen(a, !a.fullscreen); break;
    default: break;
  }
}

bool writePPM(const fs::path& path, int w, int h) {
  std::vector<unsigned char> px(static_cast<size_t>(w) * h * 3);
  gl::glFinish();
  gl::glReadPixels(0, 0, w, h, GL_RGB, GL_UNSIGNED_BYTE, px.data());
  std::ofstream f(path, std::ios::binary);
  if (!f) return false;
  f << "P6\n" << w << ' ' << h << "\n255\n";
  for (int y = h - 1; y >= 0; --y)  // GL origin is bottom-left
    f.write(reinterpret_cast<const char*>(&px[static_cast<size_t>(y) * w * 3]), w * 3);
  return true;
}

Options parseArgs(int argc, char** argv) {
  Options o;
  for (int i = 1; i < argc; ++i) {
    std::string s = argv[i];
    auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : ""; };
    if (s == "--monitor") o.monitor = std::stoi(next());
    else if (s == "--fullscreen") o.fullscreen = true;
    else if (s == "--frames") o.frames = std::stoi(next());
    else if (s == "--capture") o.capture = next();
    else o.shaderDir = s;
  }
  if (o.shaderDir.empty()) {
    fs::path exeDir = fs::absolute(argv[0]).parent_path();
    o.shaderDir = exeDir / "shaders";
  }
  return o;
}

}  // namespace

int main(int argc, char** argv) {
  App a;
  a.opt = parseArgs(argc, argv);

  glfwSetErrorCallback([](int code, const char* msg) { std::fprintf(stderr, "[glfw %d] %s\n", code, msg); });
  if (!glfwInit()) return 1;

  glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
  glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 1);
  glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
  glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GLFW_TRUE);
  a.window = glfwCreateWindow(a.windowedW, a.windowedH, "Palantir", nullptr, nullptr);
  if (!a.window) { glfwTerminate(); return 1; }
  glfwMakeContextCurrent(a.window);
  glfwSwapInterval(1);

  const char* missing = nullptr;
  if (!gl::load(reinterpret_cast<gl::ProcLoader>(glfwGetProcAddress), &missing)) {
    std::fprintf(stderr, "OpenGL function missing: %s\n", missing);
    return 1;
  }
  std::printf("[gl] %s | %s\n", reinterpret_cast<const char*>(gl::glGetString(GL_VERSION)),
              reinterpret_cast<const char*>(gl::glGetString(GL_RENDERER)));

  glfwSetWindowUserPointer(a.window, &a);
  glfwSetKeyCallback(a.window, onKey);
  if (a.opt.fullscreen) setFullscreen(a, true);

  a.shaders = listShaders(a.opt.shaderDir);
  std::printf("[isf] %zu shader(s) in %s\n", a.shaders.size(), a.opt.shaderDir.string().c_str());
  loadCurrent(a);

  GLuint vao = 0;
  gl::glGenVertexArrays(1, &vao);  // core profile requires a bound VAO even with no attributes

  const double start = glfwGetTime();
  double last = start, fpsTimer = start, reloadTimer = start;
  int frame = 0, fpsFrames = 0;

  while (!glfwWindowShouldClose(a.window)) {
    const double now = glfwGetTime();
    int w = 0, h = 0;
    glfwGetFramebufferSize(a.window, &w, &h);
    gl::glViewport(0, 0, w, h);
    gl::glClearColor(0, 0, 0, 1);
    gl::glClear(GL_COLOR_BUFFER_BIT);

    if (a.shader.program && w > 0 && h > 0) {
      isf::bind(a.shader, {static_cast<float>(now - start), static_cast<float>(now - last), w, h, frame});
      gl::glBindVertexArray(vao);
      gl::glDrawArrays(GL_TRIANGLES, 0, 3);
    }

    const bool lastFrame = a.opt.frames > 0 && frame + 1 >= a.opt.frames;
    if (lastFrame && !a.opt.capture.empty())
      std::printf("[capture] %s %s\n", a.opt.capture.string().c_str(), writePPM(a.opt.capture, w, h) ? "ok" : "FAILED");

    glfwSwapBuffers(a.window);
    glfwPollEvents();

    // Hot-reload: poll the current shader's mtime twice a second.
    if (now - reloadTimer > 0.5 && !a.shaders.empty()) {
      reloadTimer = now;
      std::error_code ec;
      auto mt = fs::last_write_time(a.shaders[static_cast<size_t>(a.current)], ec);
      if (!ec && mt != a.loadedMtime) loadCurrent(a);
    }

    ++fpsFrames;
    if (now - fpsTimer >= 1.0) {
      const double fps = fpsFrames / (now - fpsTimer);
      std::string name = a.shaders.empty() ? "(no shaders)" : a.shaders[static_cast<size_t>(a.current)].stem().string();
      std::string title = "Palantir — " + name + "  |  " + std::to_string(static_cast<int>(fps + 0.5)) + " fps" +
                          (a.lastError.empty() ? "" : "  |  SHADER ERROR (see console)");
      glfwSetWindowTitle(a.window, title.c_str());
      if (a.opt.frames > 0) std::printf("[fps] %.1f\n", fps);
      fpsTimer = now;
      fpsFrames = 0;
    }

    last = now;
    ++frame;
    if (lastFrame) break;
  }

  gl::glDeleteVertexArrays(1, &vao);
  isf::destroy(a.shader);
  glfwDestroyWindow(a.window);
  glfwTerminate();
  return a.lastError.empty() ? 0 : 2;
}
