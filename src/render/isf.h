// ISF (Interactive Shader Format) shader program — single pass, generators
// and effects. Spec: https://github.com/mrRay/ISF_Spec
#pragma once

#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "core/isf_meta.h"
#include "render/gl.h"

namespace palantir::render::isf {

struct Uniform {
  std::string name;
  core::IsfInputType type;
  GLint location = -1;
  float def[4] = {0, 0, 0, 0};
};

struct Shader {
  std::filesystem::path path;
  core::IsfMeta meta;
  std::vector<Uniform> uniforms;
  GLuint program = 0;
  GLint locTime = -1, locTimeDelta = -1, locRenderSize = -1, locFrameIndex = -1, locDate = -1, locPassIndex = -1;
  std::vector<std::pair<std::string, GLint>> bufferUniforms;  // pass targets as samplers
  std::filesystem::file_time_type mtime{};                    // for hot-reload
};

// Per-instance render buffers for multi-pass shaders (persistent ones ping-pong).
struct PassState {
  struct Buffer {
    GLuint fbo[2] = {0, 0}, tex[2] = {0, 0};
    int w = 0, h = 0, current = 0;
    bool persistent = false, isFloat = false;
  };
  std::map<std::string, Buffer> buffers;
};
void destroyState(PassState& st);

// Parses + compiles. On failure returns false and fills `error`; `out` is untouched.
bool load(const std::filesystem::path& path, Shader& out, std::string& error);
void destroy(Shader& s);

struct FrameInfo {
  float time = 0, timeDelta = 0;
  int width = 1, height = 1, frameIndex = 0;
};

// The textures `audio` and `audioFFT` inputs sample (set once per frame; 0 = none).
void setAudioTextures(GLuint wave, GLuint fft);

// Returns the current value for an input name, or nullptr to use the shader default.
using ValueLookup = std::function<const float*(const std::string& name)>;

// Binds the program and uploads built-ins, input values and `inputImage`
// (texture unit 0). Caller draws.
void bind(const Shader& s, const FrameInfo& f, const ValueLookup& values, GLuint inputImage = 0);

// Renders every pass; the output pass draws into `outFbo` (w×h). `draw` issues the
// fullscreen triangle with the caller's VAO.
void render(const Shader& s, PassState& st, const FrameInfo& f, const ValueLookup& values, GLuint inputImage,
            GLuint outFbo, int w, int h, const std::function<void()>& draw);

}  // namespace palantir::render::isf
