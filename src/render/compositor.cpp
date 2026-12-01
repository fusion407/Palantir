#include "render/compositor.h"

#include <cmath>
#include <cstdio>

namespace palantir::render {
namespace {

constexpr const char* kFullscreenVS = R"(#version 410 core
out vec2 uv;
void main() {
  vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
  uv = p;
  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
})";

// Hap frame → straight RGBA. Hap stores the top row first, so V is flipped.
constexpr const char* kMovieFS = R"(#version 410 core
in vec2 uv;
out vec4 color;
uniform sampler2D tex;
uniform int kind;        // 0 = RGB/RGBA, 1 = scaled YCoCg (Hap Q)
uniform vec2 fitScale;   // aspect fit inside the target
uniform vec2 texScale;   // content size / padded texture size
void main() {
  vec2 s = (uv - 0.5) / fitScale + 0.5;
  if (any(lessThan(s, vec2(0.0))) || any(greaterThan(s, vec2(1.0)))) { color = vec4(0.0); return; }
  vec2 t = vec2(s.x, 1.0 - s.y) * texScale;
  vec4 c = texture(tex, t);
  if (kind == 1) {
    c += vec4(-0.50196078431373, -0.50196078431373, 0.0, 0.0);
    float scale = c.z * (255.0 / 8.0) + 1.0;
    float co = c.x / scale, cg = c.y / scale, y = c.w;
    c = vec4(y + co - cg, y + cg, y - co - cg, 1.0);
  }
  color = c;
})";

// Layer over base with a blend mode; straight alpha.
constexpr const char* kBlendFS = R"(#version 410 core
in vec2 uv;
out vec4 color;
uniform sampler2D base;
uniform sampler2D layer;
uniform float opacity;
uniform int mode;
vec3 overlay(vec3 b, vec3 l) {
  return mix(2.0 * b * l, 1.0 - 2.0 * (1.0 - b) * (1.0 - l), step(0.5, b));
}
void main() {
  vec4 b = texture(base, uv);
  vec4 l = texture(layer, uv);
  vec3 m;
  if      (mode == 1) m = b.rgb + l.rgb;                       // Add
  else if (mode == 2) m = 1.0 - (1.0 - b.rgb) * (1.0 - l.rgb); // Screen
  else if (mode == 3) m = b.rgb * l.rgb;                       // Multiply
  else if (mode == 4) m = overlay(b.rgb, l.rgb);               // Overlay
  else if (mode == 5) m = abs(b.rgb - l.rgb);                  // Difference
  else if (mode == 6) m = max(b.rgb, l.rgb);                   // Lighten
  else if (mode == 7) m = min(b.rgb, l.rgb);                   // Darken
  else if (mode == 8) m = b.rgb - l.rgb;                       // Subtract
  else                m = l.rgb;                               // Normal
  float a = l.a * opacity;
  // Over an empty (transparent) base every mode degrades to Normal.
  vec3 blended = mix(l.rgb, clamp(m, 0.0, 1.0), b.a);
  color = vec4(mix(b.rgb, blended, a), max(b.a, a));
})";

constexpr const char* kMasterFS = R"(#version 410 core
in vec2 uv;
out vec4 color;
uniform sampler2D tex;
uniform float master;
void main() {
  vec4 c = texture(tex, uv);
  // comp rgb was already mixed over the black, transparent start (i.e. over black).
  color = vec4(c.rgb * master, 1.0);
})";

constexpr const char* kBlitFS = R"(#version 410 core
in vec2 uv;
out vec4 color;
uniform sampler2D tex;
uniform vec2 fitScale;
void main() {
  vec2 s = (uv - 0.5) / fitScale + 0.5;
  if (any(lessThan(s, vec2(0.0))) || any(greaterThan(s, vec2(1.0)))) { color = vec4(0.0, 0.0, 0.0, 1.0); return; }
  color = vec4(texture(tex, s).rgb, 1.0);
})";

GLuint compileStage(GLenum stage, const char* src, std::string& err) {
  GLuint s = gl::glCreateShader(stage);
  gl::glShaderSource(s, 1, &src, nullptr);
  gl::glCompileShader(s);
  GLint ok = 0;
  gl::glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    char log[2048] = {};
    gl::glGetShaderInfoLog(s, sizeof log, nullptr, log);
    err = log;
    gl::glDeleteShader(s);
    return 0;
  }
  return s;
}

GLuint makeProgram(const char* fs, std::string& err) {
  GLuint v = compileStage(GL_VERTEX_SHADER, kFullscreenVS, err);
  if (!v) return 0;
  GLuint f = compileStage(GL_FRAGMENT_SHADER, fs, err);
  if (!f) { gl::glDeleteShader(v); return 0; }
  GLuint p = gl::glCreateProgram();
  gl::glAttachShader(p, v);
  gl::glAttachShader(p, f);
  gl::glLinkProgram(p);
  gl::glDeleteShader(v);
  gl::glDeleteShader(f);
  GLint ok = 0;
  gl::glGetProgramiv(p, GL_LINK_STATUS, &ok);
  if (!ok) {
    char log[2048] = {};
    gl::glGetProgramInfoLog(p, sizeof log, nullptr, log);
    err = log;
    gl::glDeleteProgram(p);
    return 0;
  }
  return p;
}

void setFit(GLint loc, int srcW, int srcH, int dstW, int dstH) {
  float sx = 1, sy = 1;
  const float src = float(srcW) / float(srcH), dst = float(dstW) / float(dstH);
  if (src > dst) sy = dst / src; else sx = src / dst;
  gl::glUniform2f(loc, sx, sy);
}

void bindTarget(const RenderTarget& t) {
  gl::glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);
  gl::glViewport(0, 0, t.w, t.h);
}

void clearTarget(const RenderTarget& t) {
  bindTarget(t);
  gl::glClearColor(0, 0, 0, 0);
  gl::glClear(GL_COLOR_BUFFER_BIT);
}

}  // namespace

bool RenderTarget::create(int width, int height) {
  w = width; h = height;
  gl::glGenTextures(1, &tex);
  gl::glBindTexture(GL_TEXTURE_2D, tex);
  gl::glTexImage2D(GL_TEXTURE_2D, 0, static_cast<GLint>(GL_RGBA8), w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
  gl::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  gl::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  gl::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  gl::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  gl::glGenFramebuffers(1, &fbo);
  gl::glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  gl::glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
  const bool ok = gl::glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
  gl::glBindFramebuffer(GL_FRAMEBUFFER, 0);
  return ok;
}

void RenderTarget::destroy() {
  if (fbo) gl::glDeleteFramebuffers(1, &fbo);
  if (tex) gl::glDeleteTextures(1, &tex);
  fbo = tex = 0;
}

bool Compositor::init(std::string& error) {
  movieProg_ = makeProgram(kMovieFS, error);
  if (!movieProg_) { error = "movie shader: " + error; return false; }
  blendProg_ = makeProgram(kBlendFS, error);
  if (!blendProg_) { error = "blend shader: " + error; return false; }
  masterProg_ = makeProgram(kMasterFS, error);
  if (!masterProg_) { error = "master shader: " + error; return false; }
  blitProg_ = makeProgram(kBlitFS, error);
  if (!blitProg_) { error = "blit shader: " + error; return false; }
  gl::glGenVertexArrays(1, &vao_);
  return true;
}

void Compositor::shutdown() {
  for (auto& [id, r] : res_) {
    if (r.isf) isf::destroy(*r.isf);
    if (r.hapTex) gl::glDeleteTextures(1, &r.hapTex);
    r.thumb.destroy();
  }
  res_.clear();
  for (auto* t : {&compA_, &compB_, &scratch_, &final_}) t->destroy();
  for (GLuint p : {movieProg_, blendProg_, masterProg_, blitProg_}) if (p) gl::glDeleteProgram(p);
  if (vao_) gl::glDeleteVertexArrays(1, &vao_);
}

Compositor::ClipRes& Compositor::resFor(const core::Clip& clip) {
  auto [it, inserted] = res_.try_emplace(clip.id);
  ClipRes& r = it->second;
  if (!inserted) return r;
  std::string err;
  if (clip.source.kind == core::SourceKind::Generator) {
    r.isf = std::make_unique<isf::Shader>();
    if (!isf::load(clip.source.path, *r.isf, err)) { r.failed = true; r.error = err; r.isf.reset(); }
  } else {
    r.hap = std::make_unique<media::HapPlayer>();
    if (!r.hap->open(clip.source.path, err)) {
      r.failed = true; r.error = err; r.hap.reset();
    } else {
      const auto& info = r.hap->info();
      r.texW = (info.width + 3) / 4 * 4;
      r.texH = (info.height + 3) / 4 * 4;
      gl::glGenTextures(1, &r.hapTex);
      gl::glBindTexture(GL_TEXTURE_2D, r.hapTex);
      gl::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
      gl::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
      gl::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
      gl::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
      gl::glCompressedTexImage2D(GL_TEXTURE_2D, 0, info.glFormat, r.texW, r.texH, 0,
                                 static_cast<GLsizei>(info.bytesPerFrame), nullptr);
      r.hap->request(0);
    }
  }
  if (r.failed) std::fprintf(stderr, "[clip] %s: %s\n", clip.source.path.filename().string().c_str(), r.error.c_str());
  return r;
}

void Compositor::pumpMovie(ClipRes& r, size_t frame) {
  r.hap->request(frame);
  size_t got = 0;
  if (r.hap->takeReady(r.dxt, got) && r.dxt.size() >= r.hap->info().bytesPerFrame) {
    const auto& info = r.hap->info();
    gl::glBindTexture(GL_TEXTURE_2D, r.hapTex);
    gl::glCompressedTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, r.texW, r.texH, info.glFormat,
                                  static_cast<GLsizei>(info.bytesPerFrame), r.dxt.data());
    r.hasFrame = true;
  }
}

bool Compositor::renderClip(const core::Clip& clip, ClipRes& r, double clipTime, const RenderTarget& target) {
  if (r.failed) return false;
  if (r.isf) {
    bindTarget(target);
    isf::bind(*r.isf, {static_cast<float>(clipTime), static_cast<float>(1.0 / 60.0), target.w, target.h, frameIndex_});
    gl::glBindVertexArray(vao_);
    gl::glDrawArrays(GL_TRIANGLES, 0, 3);
    return true;
  }
  if (r.hap) {
    const auto& info = r.hap->info();
    const double pos = std::max(0.0, clipTime) * info.fps * clip.speed;
    pumpMovie(r, static_cast<size_t>(pos) % info.frames);
    if (!r.hasFrame) return false;
    bindTarget(target);
    gl::glUseProgram(movieProg_);
    gl::glActiveTexture(GL_TEXTURE0);
    gl::glBindTexture(GL_TEXTURE_2D, r.hapTex);
    gl::glUniform1i(gl::glGetUniformLocation(movieProg_, "tex"), 0);
    gl::glUniform1i(gl::glGetUniformLocation(movieProg_, "kind"), info.kind == media::HapKind::YCoCgDXT5 ? 1 : 0);
    setFit(gl::glGetUniformLocation(movieProg_, "fitScale"), info.width, info.height, target.w, target.h);
    gl::glUniform2f(gl::glGetUniformLocation(movieProg_, "texScale"), float(info.width) / r.texW,
                    float(info.height) / r.texH);
    gl::glBindVertexArray(vao_);
    gl::glDrawArrays(GL_TRIANGLES, 0, 3);
    return true;
  }
  return false;
}

void Compositor::render(const core::Composition& comp, double now) {
  if (final_.w != comp.width || final_.h != comp.height) {
    for (auto* t : {&compA_, &compB_, &scratch_, &final_}) { t->destroy(); t->create(comp.width, comp.height); }
  }
  gl::glDisable(GL_BLEND);
  gl::glDisable(GL_SCISSOR_TEST);
  clearTarget(compA_);
  RenderTarget* src = &compA_;
  RenderTarget* dst = &compB_;

  for (const auto& layer : comp.layers) {
    if (layer.bypassed || layer.activeColumn < 0 || layer.opacity <= 0.f) continue;
    const auto& slot = layer.clips[static_cast<size_t>(layer.activeColumn)];
    if (!slot) continue;
    clearTarget(scratch_);
    if (!renderClip(*slot, resFor(*slot), now - layer.triggeredAt, scratch_)) continue;

    bindTarget(*dst);
    gl::glUseProgram(blendProg_);
    gl::glActiveTexture(GL_TEXTURE0);
    gl::glBindTexture(GL_TEXTURE_2D, src->tex);
    gl::glActiveTexture(GL_TEXTURE0 + 1);
    gl::glBindTexture(GL_TEXTURE_2D, scratch_.tex);
    gl::glUniform1i(gl::glGetUniformLocation(blendProg_, "base"), 0);
    gl::glUniform1i(gl::glGetUniformLocation(blendProg_, "layer"), 1);
    gl::glUniform1f(gl::glGetUniformLocation(blendProg_, "opacity"), layer.opacity);
    gl::glUniform1i(gl::glGetUniformLocation(blendProg_, "mode"), static_cast<int>(layer.blend));
    gl::glBindVertexArray(vao_);
    gl::glDrawArrays(GL_TRIANGLES, 0, 3);
    gl::glActiveTexture(GL_TEXTURE0);
    std::swap(src, dst);
  }

  bindTarget(final_);
  gl::glUseProgram(masterProg_);
  gl::glActiveTexture(GL_TEXTURE0);
  gl::glBindTexture(GL_TEXTURE_2D, src->tex);
  gl::glUniform1i(gl::glGetUniformLocation(masterProg_, "tex"), 0);
  gl::glUniform1f(gl::glGetUniformLocation(masterProg_, "master"), comp.masterOpacity);
  gl::glBindVertexArray(vao_);
  gl::glDrawArrays(GL_TRIANGLES, 0, 3);
  gl::glBindFramebuffer(GL_FRAMEBUFFER, 0);
  ++frameIndex_;
  lastNow_ = now;
}

GLuint Compositor::thumbnail(const core::Clip& clip) {
  ClipRes& r = resFor(clip);
  if (r.thumbDone) return r.thumb.tex;
  if (r.failed) return 0;
  if (!r.thumb.tex) r.thumb.create(192, 108);
  clearTarget(r.thumb);
  // Generators: snapshot at t = 1 s. Movies: first decoded frame (arrives asynchronously).
  const bool drawn = renderClip(clip, r, r.isf ? 1.0 : 0.0, r.thumb);
  gl::glBindFramebuffer(GL_FRAMEBUFFER, 0);
  if (drawn) r.thumbDone = true;
  return drawn ? r.thumb.tex : 0;
}

std::string Compositor::clipError(uint64_t clipId) const {
  auto it = res_.find(clipId);
  return it == res_.end() ? std::string() : it->second.error;
}

void Compositor::collect(const core::Composition& comp) {
  std::map<uint64_t, bool> live;
  for (auto& l : comp.layers)
    for (auto& c : l.clips)
      if (c) live[c->id] = true;
  for (auto it = res_.begin(); it != res_.end();) {
    if (live.count(it->first)) { ++it; continue; }
    if (it->second.isf) isf::destroy(*it->second.isf);
    if (it->second.hapTex) gl::glDeleteTextures(1, &it->second.hapTex);
    it->second.thumb.destroy();
    it = res_.erase(it);
  }
}

void Compositor::drawTexture(GLuint tex, GLuint vao, int vw, int vh, bool fit, int srcW, int srcH) {
  gl::glBindFramebuffer(GL_FRAMEBUFFER, 0);
  gl::glViewport(0, 0, vw, vh);
  gl::glUseProgram(blitProg_);
  gl::glActiveTexture(GL_TEXTURE0);
  gl::glBindTexture(GL_TEXTURE_2D, tex);
  gl::glUniform1i(gl::glGetUniformLocation(blitProg_, "tex"), 0);
  if (fit) setFit(gl::glGetUniformLocation(blitProg_, "fitScale"), srcW, srcH, vw, vh);
  else gl::glUniform2f(gl::glGetUniformLocation(blitProg_, "fitScale"), 1.f, 1.f);
  gl::glBindVertexArray(vao);
  gl::glDrawArrays(GL_TRIANGLES, 0, 3);
}

bool Compositor::readFinalPixels(std::vector<unsigned char>& rgb) {
  if (!final_.fbo) return false;
  rgb.resize(size_t(final_.w) * final_.h * 3);
  gl::glBindFramebuffer(GL_FRAMEBUFFER, final_.fbo);
  gl::glPixelStorei(GL_PACK_ALIGNMENT, 1);
  gl::glReadPixels(0, 0, final_.w, final_.h, GL_RGB, GL_UNSIGNED_BYTE, rgb.data());
  gl::glBindFramebuffer(GL_FRAMEBUFFER, 0);
  return true;
}

}  // namespace palantir::render
