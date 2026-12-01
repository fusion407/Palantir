#include "render/isf.h"

#include <chrono>
#include <ctime>
#include <fstream>
#include <sstream>

#include <nlohmann/json.hpp>

namespace palantir::isf {
namespace {

constexpr const char* kVertexSrc = R"(#version 410 core
out vec2 isf_FragNormCoord;
void main() {
  // Fullscreen triangle from gl_VertexID, no vertex buffer needed.
  vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
  isf_FragNormCoord = p;
  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)";

InputType parseType(const std::string& t) {
  if (t == "float") return InputType::Float;
  if (t == "bool") return InputType::Bool;
  if (t == "long") return InputType::Long;
  if (t == "color") return InputType::Color;
  if (t == "point2D") return InputType::Point2D;
  if (t == "event") return InputType::Event;
  return InputType::Unsupported;
}

const char* glslType(InputType t) {
  switch (t) {
    case InputType::Float: return "float";
    case InputType::Bool: return "bool";
    case InputType::Long: return "int";
    case InputType::Color: return "vec4";
    case InputType::Point2D: return "vec2";
    case InputType::Event: return "bool";
    default: return nullptr;
  }
}

void readVec(const nlohmann::json& j, float* dst, int n) {
  if (j.is_number() || j.is_boolean()) {
    dst[0] = j.is_boolean() ? (j.get<bool>() ? 1.f : 0.f) : j.get<float>();
  } else if (j.is_array()) {
    for (int i = 0; i < n && i < static_cast<int>(j.size()); ++i) dst[i] = j[i].get<float>();
  }
}

GLuint compile(GLenum stage, const std::string& src, std::string& error) {
  GLuint sh = gl::glCreateShader(stage);
  const char* p = src.c_str();
  gl::glShaderSource(sh, 1, &p, nullptr);
  gl::glCompileShader(sh);
  GLint ok = 0;
  gl::glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    GLint len = 0;
    gl::glGetShaderiv(sh, GL_INFO_LOG_LENGTH, &len);
    std::string log(static_cast<size_t>(len > 0 ? len : 1), '\0');
    gl::glGetShaderInfoLog(sh, len, nullptr, log.data());
    error = (stage == GL_VERTEX_SHADER ? "vertex: " : "fragment: ") + log;
    gl::glDeleteShader(sh);
    return 0;
  }
  return sh;
}

}  // namespace

bool load(const std::filesystem::path& path, Shader& out, std::string& error) {
  std::ifstream f(path, std::ios::binary);
  if (!f) { error = "cannot open " + path.string(); return false; }
  std::stringstream ss; ss << f.rdbuf();
  const std::string text = ss.str();

  // 1. Split JSON header (first /* ... */ block) from GLSL body.
  const auto open = text.find("/*");
  const auto close = open == std::string::npos ? std::string::npos : text.find("*/", open + 2);
  if (open == std::string::npos || close == std::string::npos) {
    error = "no ISF JSON header comment found"; return false;
  }
  Shader s;
  s.path = path;
  try {
    const auto j = nlohmann::json::parse(text.substr(open + 2, close - open - 2));
    s.description = j.value("DESCRIPTION", "");
    if (j.contains("CATEGORIES"))
      for (auto& c : j["CATEGORIES"]) s.categories.push_back(c.get<std::string>());
    if (j.contains("PASSES") && j["PASSES"].size() > 1) {
      error = "multi-pass ISF not supported yet"; return false;
    }
    if (j.contains("INPUTS")) {
      for (auto& ij : j["INPUTS"]) {
        Input in;
        in.name = ij.at("NAME").get<std::string>();
        in.label = ij.value("LABEL", in.name);
        in.type = parseType(ij.value("TYPE", ""));
        if (in.type == InputType::Unsupported) {
          error = "input '" + in.name + "' has unsupported type '" + ij.value("TYPE", "") +
                  "' (image/audio inputs arrive in a later milestone)";
          return false;
        }
        const int n = in.type == InputType::Color ? 4 : in.type == InputType::Point2D ? 2 : 1;
        if (ij.contains("DEFAULT")) readVec(ij["DEFAULT"], in.value, n);
        if (ij.contains("MIN")) readVec(ij["MIN"], in.min, n);
        if (ij.contains("MAX")) readVec(ij["MAX"], in.max, n);
        s.inputs.push_back(in);
      }
    }
  } catch (const std::exception& e) {
    error = std::string("ISF JSON: ") + e.what(); return false;
  }

  // 2. Build the fragment shader: ISF built-ins + declared inputs + body.
  std::string body = text.substr(close + 2);
  std::ostringstream fs;
  fs << "#version 410 core\n"
        "in vec2 isf_FragNormCoord;\n"
        "out vec4 isf_FragColor;\n"
        "#define gl_FragColor isf_FragColor\n"
        "#define texture2D texture\n"
        "uniform float TIME;\nuniform float TIMEDELTA;\nuniform vec2 RENDERSIZE;\n"
        "uniform int FRAMEINDEX;\nuniform vec4 DATE;\n";
  for (auto& in : s.inputs) fs << "uniform " << glslType(in.type) << ' ' << in.name << ";\n";
  fs << "#line 1\n" << body;

  std::string err;
  GLuint vs = compile(GL_VERTEX_SHADER, kVertexSrc, err);
  if (!vs) { error = err; return false; }
  GLuint frag = compile(GL_FRAGMENT_SHADER, fs.str(), err);
  if (!frag) { gl::glDeleteShader(vs); error = err; return false; }

  GLuint prog = gl::glCreateProgram();
  gl::glAttachShader(prog, vs);
  gl::glAttachShader(prog, frag);
  gl::glLinkProgram(prog);
  gl::glDeleteShader(vs);
  gl::glDeleteShader(frag);
  GLint ok = 0;
  gl::glGetProgramiv(prog, GL_LINK_STATUS, &ok);
  if (!ok) {
    GLint len = 0;
    gl::glGetProgramiv(prog, GL_INFO_LOG_LENGTH, &len);
    std::string log(static_cast<size_t>(len > 0 ? len : 1), '\0');
    gl::glGetProgramInfoLog(prog, len, nullptr, log.data());
    gl::glDeleteProgram(prog);
    error = "link: " + log;
    return false;
  }

  s.program = prog;
  s.locTime = gl::glGetUniformLocation(prog, "TIME");
  s.locTimeDelta = gl::glGetUniformLocation(prog, "TIMEDELTA");
  s.locRenderSize = gl::glGetUniformLocation(prog, "RENDERSIZE");
  s.locFrameIndex = gl::glGetUniformLocation(prog, "FRAMEINDEX");
  s.locDate = gl::glGetUniformLocation(prog, "DATE");
  for (auto& in : s.inputs) in.location = gl::glGetUniformLocation(prog, in.name.c_str());

  destroy(out);
  out = std::move(s);
  return true;
}

void destroy(Shader& s) {
  if (s.program) gl::glDeleteProgram(s.program);
  s.program = 0;
}

void bind(const Shader& s, const FrameInfo& f) {
  gl::glUseProgram(s.program);
  if (s.locTime >= 0) gl::glUniform1f(s.locTime, f.time);
  if (s.locTimeDelta >= 0) gl::glUniform1f(s.locTimeDelta, f.timeDelta);
  if (s.locRenderSize >= 0)
    gl::glUniform2f(s.locRenderSize, static_cast<float>(f.width), static_cast<float>(f.height));
  if (s.locFrameIndex >= 0) gl::glUniform1i(s.locFrameIndex, f.frameIndex);
  if (s.locDate >= 0) {
    const std::time_t now = std::time(nullptr);
    std::tm lt{};
#ifdef _WIN32
    localtime_s(&lt, &now);
#else
    localtime_r(&now, &lt);
#endif
    const float secs = static_cast<float>(lt.tm_hour * 3600 + lt.tm_min * 60 + lt.tm_sec);
    gl::glUniform4f(s.locDate, static_cast<float>(lt.tm_year + 1900),
                    static_cast<float>(lt.tm_mon + 1), static_cast<float>(lt.tm_mday), secs);
  }
  for (auto& in : s.inputs) {
    if (in.location < 0) continue;
    const float* v = in.value;
    switch (in.type) {
      case InputType::Float: gl::glUniform1f(in.location, v[0]); break;
      case InputType::Bool:
      case InputType::Event: gl::glUniform1i(in.location, v[0] != 0.f); break;
      case InputType::Long: gl::glUniform1i(in.location, static_cast<GLint>(v[0])); break;
      case InputType::Color: gl::glUniform4f(in.location, v[0], v[1], v[2], v[3]); break;
      case InputType::Point2D: gl::glUniform2f(in.location, v[0], v[1]); break;
      default: break;
    }
  }
}

}  // namespace palantir::isf
