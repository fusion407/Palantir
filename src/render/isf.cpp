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
    case IsfInputType::Image:
    case IsfInputType::Audio:
    case IsfInputType::AudioFFT: return "sampler2D";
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
        "uniform int FRAMEINDEX;\nuniform vec4 DATE;\nuniform int PASSINDEX;\n";
  for (auto& in : s.meta.inputs) fs << "uniform " << glslType(in.type) << ' ' << in.name << ";\n";
  for (auto& pass : s.meta.passes) {
    if (pass.target.empty()) continue;
    bool declared = false;
    for (auto& in : s.meta.inputs) declared |= in.name == pass.target;
    if (!declared) fs << "uniform sampler2D " << pass.target << ";\n";
  }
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
  s.locPassIndex = gl::glGetUniformLocation(prog, "PASSINDEX");
  for (auto& pass : s.meta.passes)
    if (!pass.target.empty()) s.bufferUniforms.emplace_back(pass.target, gl::glGetUniformLocation(prog, pass.target.c_str()));
  std::error_code ec;
  s.mtime = std::filesystem::last_write_time(path, ec);
  for (auto& in : s.meta.inputs) {
    Uniform u{in.name, in.type, gl::glGetUniformLocation(prog, in.name.c_str()), {}};
    for (int i = 0; i < 4; ++i) u.def[i] = in.def[i];
    s.uniforms.push_back(u);
  }

  destroy(out);
  out = std::move(s);
  return true;
}

void destroyState(PassState& st) {
  for (auto& [name, b] : st.buffers) {
    for (int k = 0; k < 2; ++k) {
      if (b.fbo[k]) gl::glDeleteFramebuffers(1, &b.fbo[k]);
      if (b.tex[k]) gl::glDeleteTextures(1, &b.tex[k]);
    }
  }
  st.buffers.clear();
}

namespace {

void allocBuffer(PassState::Buffer& b, int w, int h, bool persistent, bool isFloat) {
  for (int k = 0; k < 2; ++k) {
    if (b.fbo[k]) gl::glDeleteFramebuffers(1, &b.fbo[k]);
    if (b.tex[k]) gl::glDeleteTextures(1, &b.tex[k]);
    b.fbo[k] = b.tex[k] = 0;
  }
  b.w = w; b.h = h; b.persistent = persistent; b.isFloat = isFloat; b.current = 0;
  const int n = persistent ? 2 : 1;
  for (int k = 0; k < n; ++k) {
    gl::glGenTextures(1, &b.tex[k]);
    gl::glBindTexture(GL_TEXTURE_2D, b.tex[k]);
    gl::glTexImage2D(GL_TEXTURE_2D, 0, static_cast<GLint>(isFloat ? GL_RGBA32F : GL_RGBA8), w, h, 0, GL_RGBA,
                     isFloat ? GL_FLOAT : GL_UNSIGNED_BYTE, nullptr);
    gl::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    gl::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    gl::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    gl::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    gl::glGenFramebuffers(1, &b.fbo[k]);
    gl::glBindFramebuffer(GL_FRAMEBUFFER, b.fbo[k]);
    gl::glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, b.tex[k], 0);
    gl::glClearColor(0, 0, 0, 0);
    gl::glClear(GL_COLOR_BUFFER_BIT);  // persistent buffers start black
  }
}

}  // namespace

void render(const Shader& s, PassState& st, const FrameInfo& f, const ValueLookup& values, GLuint inputImage,
            GLuint outFbo, int w, int h, const std::function<void()>& draw) {
  std::vector<core::IsfPass> passes = s.meta.passes;
  if (passes.empty()) passes.push_back({});
  for (size_t i = 0; i < passes.size(); ++i) {
    const core::IsfPass& p = passes[i];
    GLuint fbo = outFbo;
    int pw = w, ph = h;
    PassState::Buffer* target = nullptr;
    if (!p.target.empty()) {
      pw = std::max(1, static_cast<int>(core::evalIsfExpr(p.width, w, h, w)));
      ph = std::max(1, static_cast<int>(core::evalIsfExpr(p.height, w, h, h)));
      target = &st.buffers[p.target];
      if (target->w != pw || target->h != ph || target->persistent != p.persistent || target->isFloat != p.floatBuffer)
        allocBuffer(*target, pw, ph, p.persistent, p.floatBuffer);
      fbo = target->fbo[target->persistent ? 1 - target->current : 0];
    }
    gl::glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    gl::glViewport(0, 0, pw, ph);
    FrameInfo pf = f;
    pf.width = pw;
    pf.height = ph;
    isf::bind(s, pf, values, inputImage);  // qualified: ADL would otherwise pick std::bind
    if (s.locPassIndex >= 0) gl::glUniform1i(s.locPassIndex, static_cast<GLint>(i));
    // Buffers: the latest contents (for a persistent buffer being written, last frame's).
    int unit = 8;
    for (auto& [name, loc] : s.bufferUniforms) {
      if (loc < 0) continue;
      auto it = st.buffers.find(name);
      const GLuint tex = it == st.buffers.end() ? 0 : it->second.tex[it->second.persistent ? it->second.current : 0];
      gl::glActiveTexture(GL_TEXTURE0 + static_cast<GLenum>(unit));
      gl::glBindTexture(GL_TEXTURE_2D, tex);
      gl::glUniform1i(loc, unit);
      ++unit;
    }
    gl::glActiveTexture(GL_TEXTURE0);
    draw();
    if (target && target->persistent) target->current = 1 - target->current;  // later passes read the new result
  }
}

void destroy(Shader& s) {
  if (s.program) gl::glDeleteProgram(s.program);
  s.program = 0;
}

namespace {
GLuint g_audioWave = 0, g_audioFft = 0;
}

void setAudioTextures(GLuint wave, GLuint fft) {
  g_audioWave = wave;
  g_audioFft = fft;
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
    if (u.type == IsfInputType::Audio || u.type == IsfInputType::AudioFFT) {
      const int unit = nextUnit++;
      gl::glActiveTexture(GL_TEXTURE0 + static_cast<GLenum>(unit));
      gl::glBindTexture(GL_TEXTURE_2D, u.type == IsfInputType::Audio ? g_audioWave : g_audioFft);
      gl::glUniform1i(u.location, unit);
      continue;
    }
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
