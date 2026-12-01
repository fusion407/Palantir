#include "render/isf.h"

#include <ctime>
#include <sstream>

namespace palantir::render::isf {
namespace {

using core::IsfInputType;

constexpr const char* kVertexSrc = R"(#version 410 core
out vec2 isf_FragNormCoord;
void main() {
  // Fullscreen triangle from gl_VertexID, no vertex buffer needed.
  vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
  isf_FragNormCoord = p;
  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)";

const char* glslType(IsfInputType t) {
  switch (t) {
    case IsfInputType::Float: return "float";
    case IsfInputType::Bool: return "bool";
    case IsfInputType::Long: return "int";
    case IsfInputType::Color: return "vec4";
    case IsfInputType::Point2D: return "vec2";
    case IsfInputType::Event: return "bool";
    case IsfInputType::Image: return "sampler2D";
    default: return nullptr;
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
  Shader s;
  s.path = path;
  if (!core::parseIsf(path, s.meta, error)) return false;

  std::ostringstream fs;
  fs << "#version 410 core\n"
        "in vec2 isf_FragNormCoord;\n"
        "out vec4 isf_FragColor;\n"
        "#define gl_FragColor isf_FragColor\n"
        "#define texture2D texture\n"
        "#define IMG_SIZE(img) vec2(textureSize(img, 0))\n"
        "#define IMG_NORM_PIXEL(img, c) texture(img, c)\n"
        "#define IMG_PIXEL(img, c) texture(img, (c) / IMG_SIZE(img))\n"
        "#define IMG_THIS_NORM_PIXEL(img) texture(img, isf_FragNormCoord)\n"
        "#define IMG_THIS_PIXEL(img) texture(img, isf_FragNormCoord)\n"
        "uniform float TIME;\nuniform float TIMEDELTA;\nuniform vec2 RENDERSIZE;\n"
        "uniform int FRAMEINDEX;\nuniform vec4 DATE;\n";
  for (auto& in : s.meta.inputs) fs << "uniform " << glslType(in.type) << ' ' << in.name << ";\n";
  fs << "#line 1\n" << s.meta.body;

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
  for (auto& in : s.meta.inputs) {
    Uniform u{in.name, in.type, gl::glGetUniformLocation(prog, in.name.c_str()), {}};
    for (int i = 0; i < 4; ++i) u.def[i] = in.def[i];
    s.uniforms.push_back(u);
  }

  destroy(out);
  out = std::move(s);
  return true;
}

void destroy(Shader& s) {
  if (s.program) gl::glDeleteProgram(s.program);
  s.program = 0;
}

void bind(const Shader& s, const FrameInfo& f, const ValueLookup& values, GLuint inputImage) {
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
    gl::glUniform4f(s.locDate, static_cast<float>(lt.tm_year + 1900), static_cast<float>(lt.tm_mon + 1),
                    static_cast<float>(lt.tm_mday), secs);
  }
  int nextUnit = 1;  // unit 0 is reserved for inputImage
  for (auto& u : s.uniforms) {
    if (u.location < 0) continue;
    if (u.type == IsfInputType::Image) {
      const bool isInput = u.name == "inputImage";
      const int unit = isInput ? 0 : nextUnit++;
      gl::glActiveTexture(GL_TEXTURE0 + static_cast<GLenum>(unit));
      gl::glBindTexture(GL_TEXTURE_2D, isInput ? inputImage : 0);
      gl::glUniform1i(u.location, unit);
      continue;
    }
    const float* found = values ? values(u.name) : nullptr;
    const float* v = found ? found : u.def;
    switch (u.type) {
      case IsfInputType::Float: gl::glUniform1f(u.location, v[0]); break;
      case IsfInputType::Bool:
      case IsfInputType::Event: gl::glUniform1i(u.location, v[0] >= 0.5f); break;
      case IsfInputType::Long: gl::glUniform1i(u.location, static_cast<GLint>(v[0] + 0.5f)); break;
      case IsfInputType::Color: gl::glUniform4f(u.location, v[0], v[1], v[2], v[3]); break;
      case IsfInputType::Point2D: gl::glUniform2f(u.location, v[0], v[1]); break;
      default: break;
    }
  }
  gl::glActiveTexture(GL_TEXTURE0);
}

}  // namespace palantir::render::isf
