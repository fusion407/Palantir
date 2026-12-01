// ISF (Interactive Shader Format) loader — single-pass generators for M0.
// Spec: https://github.com/mrRay/ISF_Spec  (JSON header in a leading /* */ comment).
#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "render/gl.h"

namespace palantir::isf {

enum class InputType { Float, Bool, Long, Color, Point2D, Event, Unsupported };

struct Input {
  std::string name;
  std::string label;
  InputType type = InputType::Unsupported;
  float value[4] = {0, 0, 0, 0};  // current value (starts at DEFAULT)
  float min[4] = {0, 0, 0, 0};
  float max[4] = {1, 1, 1, 1};
  GLint location = -1;
};

struct Shader {
  std::filesystem::path path;
  std::string description;
  std::vector<std::string> categories;
  std::vector<Input> inputs;
  GLuint program = 0;
  GLint locTime = -1, locTimeDelta = -1, locRenderSize = -1, locFrameIndex = -1, locDate = -1;
};

// Parses + compiles. On failure returns false and fills `error`; `out` is untouched.
bool load(const std::filesystem::path& path, Shader& out, std::string& error);
void destroy(Shader& s);

struct FrameInfo {
  float time = 0, timeDelta = 0;
  int width = 1, height = 1, frameIndex = 0;
};
// Binds the program and uploads built-ins + input values. Caller draws.
void bind(const Shader& s, const FrameInfo& f);

}  // namespace palantir::isf
