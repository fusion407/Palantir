#include "render/compositor.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <thread>
#include <cstdio>

#include "core/ffgl_meta.h"
#include "core/sources.h"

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
uniform sampler2D alphaTex;  // Hap Q Alpha
uniform int kind;        // 0 = RGB/RGBA, 1 = scaled YCoCg (Hap Q), 2 = YCoCg + separate alpha (Hap Q Alpha), 3 = NV12 (tex = Y, alphaTex = UV)
uniform int yuvMode;     // NV12: bit 0 = BT.601 (else BT.709), bit 1 = full range (else 16-235)
uniform vec2 fitScale;   // aspect fit inside the target
uniform vec2 texScale;   // content size / padded texture size
void main() {
  vec2 s = (uv - 0.5) / fitScale + 0.5;
  if (any(lessThan(s, vec2(0.0))) || any(greaterThan(s, vec2(1.0)))) { color = vec4(0.0); return; }
  vec2 t = vec2(s.x, 1.0 - s.y) * texScale;
  vec4 c = texture(tex, t);
  if (kind == 3) {
    float Y = c.r;
    vec2 UV = texture(alphaTex, t).rg - 0.5;
    if ((yuvMode & 2) == 0) { Y = (Y - 16.0 / 255.0) * (255.0 / 219.0); UV *= 255.0 / 224.0; }
    float kr = (yuvMode & 1) != 0 ? 0.299 : 0.2126, kb = (yuvMode & 1) != 0 ? 0.114 : 0.0722;
    float R = Y + 2.0 * (1.0 - kr) * UV.y, B = Y + 2.0 * (1.0 - kb) * UV.x;
    float G = (Y - kr * R - kb * B) / (1.0 - kr - kb);
    color = vec4(clamp(vec3(R, G, B), 0.0, 1.0), 1.0);
    return;
  }
  if (kind == 1 || kind == 2) {
    c += vec4(-0.50196078431373, -0.50196078431373, 0.0, 0.0);
    float scale = c.z * (255.0 / 8.0) + 1.0;
    float co = c.x / scale, cg = c.y / scale, y = c.w;
    c = vec4(y + co - cg, y + cg, y - co - cg, kind == 2 ? texture(alphaTex, t).r : 1.0);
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

// Clip-to-clip transition: t = 0 shows `from`, t = 1 shows `to`.
constexpr const char* kTransitionFS = R"(#version 410 core
in vec2 uv;
out vec4 color;
uniform sampler2D from;
uniform sampler2D to;
uniform float t;
uniform int style;  // 0 crossfade, 1 additive, 2 dip to black, 3 wipe
void main() {
  vec4 a = texture(from, uv), b = texture(to, uv);
  if (style == 1) {         // both at full strength mid-way, then the old one fades
    color = a * clamp(2.0 - 2.0 * t, 0.0, 1.0) + b * clamp(2.0 * t, 0.0, 1.0);
  } else if (style == 2) {  // out to black, then in
    color = t < 0.5 ? a * (1.0 - 2.0 * t) : b * (2.0 * t - 1.0);
  } else if (style == 3) {  // left to right, soft edge
    const float w = 0.04;
    color = mix(a, b, smoothstep(uv.x, uv.x + w, t * (1.0 + w)));
  } else {
    color = mix(a, b, t);
  }
})";

// Dry/wet crossfade between an effect's input and output.
constexpr const char* kMixFS = R"(#version 410 core
in vec2 uv;
out vec4 color;
uniform sampler2D dry;
uniform sampler2D wet;
uniform float amount;
void main() { color = mix(texture(dry, uv), texture(wet, uv), amount); })";

// Slice: warped mesh sampling an input rect of a source, with soft edges.
constexpr const char* kSliceVS = R"(#version 410 core
layout(location = 0) in vec2 pos;
layout(location = 1) in vec2 uv;
out vec2 vuv;
void main() { vuv = uv; gl_Position = vec4(pos, 0.0, 1.0); })";

constexpr const char* kSliceFS = R"(#version 410 core
in vec2 vuv;
out vec4 color;
uniform sampler2D src;
uniform vec4 inRect;   // x, y, w, h (top-left origin)
uniform vec4 edge;     // left, right, top, bottom widths
uniform vec2 curve;    // power, gamma
uniform float gain;
uniform int straight;  // layer images carry straight alpha
uniform vec2 maskPts[32];  // screen polygon (top-left origin)
uniform int maskCount;
uniform int maskInvert;
uniform float maskFeather;  // fraction of the screen height
uniform float blackLevel;
uniform vec2 screenSize;
float segDist(vec2 p, vec2 a, vec2 b) {
  vec2 d = b - a;
  float t = clamp(dot(p - a, d) / max(dot(d, d), 1e-12), 0.0, 1.0);
  return length(a + d * t - p);
}
// Mirrors core::maskFactor: 0 hidden, 1 shown, smoothed over maskFeather on the shown side.
float maskFactor(vec2 p);
bool inMask(vec2 p) {
  bool inside = false;
  for (int i = 0, j = maskCount - 1; i < maskCount; j = i++) {
    vec2 a = maskPts[i], b = maskPts[j];
    if ((a.y > p.y) != (b.y > p.y) && p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x) inside = !inside;
  }
  return inside;
}
float maskFactor(vec2 p) {
  if (inMask(p) == (maskInvert == 1)) return 0.0;
  if (maskFeather <= 0.0) return 1.0;
  float asp = screenSize.x / max(screenSize.y, 1.0);
  vec2 q = vec2(p.x * asp, p.y);
  float d = 1e9;
  for (int i = 0, j = maskCount - 1; i < maskCount; j = i++)
    d = min(d, segDist(q, vec2(maskPts[i].x * asp, maskPts[i].y), vec2(maskPts[j].x * asp, maskPts[j].y)));
  return smoothstep(0.0, 1.0, d / maskFeather);
}
float ramp(float x) {
  x = clamp(x, 0.0, 1.0);
  float a = pow(x, curve.x), b = pow(1.0 - x, curve.x);
  return a + b > 0.0 ? a / (a + b) : 1.0;
}
void main() {
  vec2 c = inRect.xy + vuv * inRect.zw;
  vec4 s = texture(src, vec2(c.x, 1.0 - c.y));
  vec3 rgb = straight == 1 ? s.rgb * s.a : s.rgb;
  float f = 1.0;
  if (edge.x > 0.0) f *= ramp(vuv.x / edge.x);
  if (edge.y > 0.0) f *= ramp((1.0 - vuv.x) / edge.y);
  if (edge.z > 0.0) f *= ramp(vuv.y / edge.z);
  if (edge.w > 0.0) f *= ramp((1.0 - vuv.y) / edge.w);
  f = pow(f, 1.0 / max(curve.y, 0.1));
  float m = 1.0;
  if (maskCount >= 3) m = maskFactor(vec2(gl_FragCoord.x / screenSize.x, 1.0 - gl_FragCoord.y / screenSize.y));
  vec3 lit = rgb * f * gain;
  // Black level: outside the blend zones, lift the darks to match the overlap's doubled black.
  bool inBlend = (edge.x > 0.0 && vuv.x < edge.x) || (edge.y > 0.0 && vuv.x > 1.0 - edge.y) ||
                 (edge.z > 0.0 && vuv.y < edge.z) || (edge.w > 0.0 && vuv.y > 1.0 - edge.w);
  float lift = inBlend ? 0.0 : blackLevel;
  lit = lit + lift * (1.0 - clamp(lit, 0.0, 1.0));
  color = vec4(lit * m, 1.0);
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

GLuint makeProgram(const char* fs, std::string& err, const char* vs = kFullscreenVS) {
  GLuint v = compileStage(GL_VERTEX_SHADER, vs, err);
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
  struct { GLuint* prog; const char* src; const char* name; } progs[] = {
      {&movieProg_, kMovieFS, "movie"}, {&blendProg_, kBlendFS, "blend"}, {&masterProg_, kMasterFS, "master"},
      {&blitProg_, kBlitFS, "blit"},    {&mixProg_, kMixFS, "mix"},       {&transProg_, kTransitionFS, "transition"}};
  for (auto& p : progs) {
    *p.prog = makeProgram(p.src, error);
    if (!*p.prog) { error = std::string(p.name) + " shader: " + error; return false; }
  }
  gl::glGenVertexArrays(1, &vao_);
  sliceProg_ = makeProgram(kSliceFS, error, kSliceVS);
  if (!sliceProg_) { error = "slice shader: " + error; return false; }
  gl::glGenVertexArrays(1, &sliceVao_);
  gl::glGenBuffers(1, &sliceVbo_);
  gl::glBindVertexArray(sliceVao_);
  gl::glBindBuffer(GL_ARRAY_BUFFER, sliceVbo_);
  gl::glVertexAttribPointer(0, 2, GL_FLOAT, 0, 4 * sizeof(float), nullptr);
  gl::glVertexAttribPointer(1, 2, GL_FLOAT, 0, 4 * sizeof(float), reinterpret_cast<const void*>(2 * sizeof(float)));
  gl::glEnableVertexAttribArray(0);
  gl::glEnableVertexAttribArray(1);
  gl::glBindVertexArray(0);
  return true;
}

void Compositor::setAudio(const std::vector<float>& stereo, const std::vector<float>& spectrum) {
  // Two rows each (channel 0 = left, 1 = right), as R32F, sampled with linear filtering.
  auto upload = [&](GLuint& tex, int w, auto value) {
    if (w <= 0) return;
    if (!tex) {
      gl::glGenTextures(1, &tex);
      gl::glBindTexture(GL_TEXTURE_2D, tex);
      gl::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
      gl::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
      gl::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
      gl::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    audioUpload_.resize(static_cast<size_t>(w) * 2);
    for (int row = 0; row < 2; ++row)
      for (int x = 0; x < w; ++x) audioUpload_[static_cast<size_t>(row * w + x)] = value(row, x);
    gl::glBindTexture(GL_TEXTURE_2D, tex);
    gl::glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    gl::glTexImage2D(GL_TEXTURE_2D, 0, static_cast<GLint>(GL_R32F), w, 2, 0, GL_RED, GL_FLOAT, audioUpload_.data());
  };
  const int frames = static_cast<int>(stereo.size() / 2);
  upload(audioWaveTex_, frames, [&](int row, int x) { return 0.5f + 0.5f * std::clamp(stereo[static_cast<size_t>(x) * 2 + static_cast<size_t>(row)], -1.f, 1.f); });
  upload(audioFftTex_, static_cast<int>(spectrum.size()), [&](int, int x) { return spectrum[static_cast<size_t>(x)]; });
  gl::glBindTexture(GL_TEXTURE_2D, 0);
  isf::setAudioTextures(audioWaveTex_, audioFftTex_);
}

void Compositor::blendLayer(const core::Layer& layer, GLuint base, GLuint layerTex, float opacity, const RenderTarget& dst) {
  GLuint over = layerTex;
  int mode = static_cast<int>(layer.blend);
  if (!layer.blendPlugin.empty()) {
    MixerRes& m = mixers_[layer.id];
    if (m.path != layer.blendPlugin) {  // (re)load
      m.path = layer.blendPlugin;
      m.error.clear();
      m.ffgl = std::make_unique<FfglInstance>();
      std::string err;
      if (!m.ffgl->create(layer.blendPlugin, dst.w, dst.h, err)) { m.error = err; m.ffgl.reset(); }
      else if (!m.ffgl->isMixer()) { m.error = "this FFGL plugin is not a mixer"; m.ffgl.reset(); }
      if (!m.error.empty()) std::fprintf(stderr, "[ffgl] mixer %s: %s\n", layer.blendPlugin.string().c_str(), m.error.c_str());
    }
    if (m.ffgl) {
      // The plugin mixes the layers below with this layer; opacity then fades its result in.
      clearTarget(mixOut_);
      m.ffgl->processMix(base, layerTex, mixOut_.w, mixOut_.h, mixOut_.fbo, layer.blendParams, mod_);
      over = mixOut_.tex;
      mode = 0;  // Normal
    }
  }
  bindTarget(dst);
  gl::glUseProgram(blendProg_);
  gl::glActiveTexture(GL_TEXTURE0);
  gl::glBindTexture(GL_TEXTURE_2D, base);
  gl::glActiveTexture(GL_TEXTURE0 + 1);
  gl::glBindTexture(GL_TEXTURE_2D, over);
  gl::glUniform1i(gl::glGetUniformLocation(blendProg_, "base"), 0);
  gl::glUniform1i(gl::glGetUniformLocation(blendProg_, "layer"), 1);
  gl::glUniform1f(gl::glGetUniformLocation(blendProg_, "opacity"), opacity);
  gl::glUniform1i(gl::glGetUniformLocation(blendProg_, "mode"), mode);
  drawFullscreen();
  gl::glActiveTexture(GL_TEXTURE0);
}

bool Compositor::mixerTransition(const core::Layer& layer, GLuint from, GLuint to, float t, const RenderTarget& target) {
  TransMixerRes& m = transMixers_[layer.id];
  if (m.path != layer.fadePlugin) {  // (re)load
    m = TransMixerRes{};
    m.path = layer.fadePlugin;
    core::FfglInfo info;
    std::string err;
    if (!core::queryFfgl(m.path, info, err)) m.error = err;
    else if (info.type != ffgl::FF_MIXER) m.error = "this FFGL plugin is not a mixer";
    else {
      core::Composition ids;  // gives the params ids; only their values matter here
      m.params = core::paramsFromFfgl(info, ids);
      // The parameter that drives the transition: one named like it, else the first.
      for (const char* want : {"progress", "transition", "mix", "fade", "crossfade", "balance", "amount", "phase", "position"}) {
        for (size_t i = 0; i < m.params.size() && m.progress < 0; ++i) {
          std::string n = m.params[i].name;
          std::transform(n.begin(), n.end(), n.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
          if (n.find(want) != std::string::npos) m.progress = static_cast<int>(i);
        }
        if (m.progress >= 0) break;
      }
      if (m.progress < 0 && !m.params.empty()) m.progress = 0;
      m.ffgl = std::make_unique<FfglInstance>();
      if (!m.ffgl->create(m.path, target.w, target.h, err)) { m.error = err; m.ffgl.reset(); }
    }
    if (!m.error.empty()) std::fprintf(stderr, "[ffgl] transition %s: %s\n", m.path.string().c_str(), m.error.c_str());
  }
  if (!m.ffgl) return false;
  if (m.progress >= 0) m.params[static_cast<size_t>(m.progress)].value[0] = t;
  clearTarget(target);
  m.ffgl->processMix(from, to, target.w, target.h, target.fbo, m.params, mod_);
  return true;
}

std::string Compositor::transitionMixerError(uint64_t layerId) const {
  auto it = transMixers_.find(layerId);
  return it == transMixers_.end() ? std::string() : it->second.error;
}

std::string Compositor::mixerError(uint64_t layerId) const {
  auto it = mixers_.find(layerId);
  return it == mixers_.end() ? std::string() : it->second.error;
}

void Compositor::shutdown() {
  mixers_.clear();
  transMixers_.clear();
  for (auto& [id, g] : groupOut_) { g.t[0].destroy(); g.t[1].destroy(); }
  groupOut_.clear();
  mixOut_.destroy();
  if (audioWaveTex_) gl::glDeleteTextures(1, &audioWaveTex_);
  if (audioFftTex_) gl::glDeleteTextures(1, &audioFftTex_);
  audioWaveTex_ = audioFftTex_ = 0;
  isf::setAudioTextures(0, 0);
  for (auto& [id, r] : clips_) {
    isf::destroyState(r.pass);
    if (r.isf) isf::destroy(*r.isf);
    if (r.hapTex) gl::glDeleteTextures(1, &r.hapTex);
    if (r.hapAlphaTex) gl::glDeleteTextures(1, &r.hapAlphaTex);
    r.thumb.destroy();
  }
  clips_.clear();
  for (auto& [id, e] : effects_) { isf::destroyState(e.pass); if (e.isf) isf::destroy(*e.isf); }
  effects_.clear();
  destroyGraphPrograms();
  timer_.destroy();
  for (auto& t : preview_) t.destroy();
  for (auto* t : {&compA_, &compB_, &scratch_, &fxA_, &fxB_, &trans_, &final_, &ledRT_}) t->destroy();
  for (auto& t : screens_) t.destroy();
  for (auto& [i, t] : layerOut_) t.destroy();
  for (GLuint p : {movieProg_, blendProg_, masterProg_, blitProg_, mixProg_, transProg_, sliceProg_}) if (p) gl::glDeleteProgram(p);
  if (sliceVao_) gl::glDeleteVertexArrays(1, &sliceVao_);
  if (sliceVbo_) gl::glDeleteBuffers(1, &sliceVbo_);
  if (vao_) gl::glDeleteVertexArrays(1, &vao_);
}

void Compositor::drawFullscreen() {
  gl::glBindVertexArray(vao_);
  gl::glDrawArrays(GL_TRIANGLES, 0, 3);
}

void Compositor::destroyRes(ClipRes& r) {
  isf::destroyState(r.pass);
  if (r.isf) isf::destroy(*r.isf);
  if (r.hapTex) gl::glDeleteTextures(1, &r.hapTex);
  if (r.hapAlphaTex) gl::glDeleteTextures(1, &r.hapAlphaTex);
  r.thumb.destroy();
}

void Compositor::destroyRes(EffectRes& r) {
  isf::destroyState(r.pass);
  if (r.isf) isf::destroy(*r.isf);
}

void Compositor::retryFailed() {
  for (auto it = clips_.begin(); it != clips_.end();) {
    if (!it->second.failed) { ++it; continue; }
    destroyRes(it->second);
    it = clips_.erase(it);
  }
  for (auto it = effects_.begin(); it != effects_.end();) {
    if (it->second.error.empty()) { ++it; continue; }
    destroyRes(it->second);
    it = effects_.erase(it);
  }
}

Compositor::ClipRes& Compositor::resFor(const core::Clip& clip) {
  auto found = clips_.find(clip.id);
  if (found != clips_.end() && (found->second.source.path != clip.source.path || found->second.source.kind != clip.source.kind)) {
    destroyRes(found->second);  // relinked or reassigned: load the new source
    clips_.erase(found);
  }
  auto [it, inserted] = clips_.try_emplace(clip.id);
  ClipRes& r = it->second;
  if (!inserted) return r;
  r.source = clip.source;
  std::string err;
  if (clip.source.kind == core::SourceKind::Spout) {
    r.spout = std::make_unique<video::SpoutReceiver>();
  } else if (clip.source.kind == core::SourceKind::Camera) {
    r.camera = std::make_unique<video::CameraReceiver>();
  } else if (clip.source.kind == core::SourceKind::Ndi) {
    r.ndi = std::make_unique<video::NdiReceiver>();
    std::string why;
    if (!video::ndiAvailable(&why)) r.error = why;
  } else if (clip.source.kind == core::SourceKind::Generator && clip.source.path.extension() == ".dll") {
    r.ffgl = std::make_unique<FfglInstance>();
    if (!r.ffgl->create(clip.source.path, std::max(1, final_.w), std::max(1, final_.h), err)) { r.failed = true; r.error = err; r.ffgl.reset(); }
    else if (!r.ffgl->isSource()) { r.failed = true; r.error = "this FFGL plugin is an effect, not a source"; r.ffgl.reset(); }
  } else if (clip.source.kind == core::SourceKind::Generator && core::isGraphFile(clip.source.path)) {
    r.graph = std::make_unique<GraphInstance>();
    if (!r.graph->load(clip.source.path, err)) { r.failed = true; r.error = err; }
  } else if (clip.source.kind == core::SourceKind::Generator) {
    r.isf = std::make_unique<isf::Shader>();
    if (!isf::load(clip.source.path, *r.isf, err)) { r.failed = true; r.error = err; r.isf.reset(); }
  } else {
    r.hap = std::make_unique<media::HapPlayer>();
    std::string hapErr;
    const bool isMov = clip.source.path.extension() == ".mov" || clip.source.path.extension() == ".MOV";
    if (!isMov || !r.hap->open(clip.source.path, hapErr)) {
      r.hap.reset();
      // Not Hap: an ordinary video file, decoded by Windows (H.264, HEVC, ...).
      r.video = std::make_unique<media::VideoFilePlayer>();
      if (!r.video->open(clip.source.path, err)) {
        r.failed = true;
        r.error = isMov && !hapErr.empty() ? err + " (and not Hap: " + hapErr + ")" : err;
        r.video.reset();
      } else {
        r.video->request(0);  // it opens in the background; textures are made once its size is known
      }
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
      if (info.alphaGlFormat) {
        gl::glGenTextures(1, &r.hapAlphaTex);
        gl::glBindTexture(GL_TEXTURE_2D, r.hapAlphaTex);
        gl::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        gl::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        gl::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        gl::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        gl::glCompressedTexImage2D(GL_TEXTURE_2D, 0, info.alphaGlFormat, r.texW, r.texH, 0,
                                   static_cast<GLsizei>(info.alphaBytes), nullptr);
      }
      r.hap->request(0, false);
    }
  }
  if (r.failed) std::fprintf(stderr, "[clip] %s: %s\n", clip.source.path.filename().string().c_str(), r.error.c_str());
  return r;
}

Compositor::EffectRes& Compositor::resFor(const core::Effect& fx) {
  if (auto found = effects_.find(fx.id); found != effects_.end() && found->second.path != fx.path) {
    destroyRes(found->second);
    effects_.erase(found);
  }
  auto [it, inserted] = effects_.try_emplace(fx.id);
  EffectRes& r = it->second;
  if (!inserted) return r;
  r.path = fx.path;
  if (core::isGraphFile(fx.path)) {
    r.graph = std::make_unique<GraphInstance>();
    r.graph->load(fx.path, r.error);  // kept on failure so a fixed file reloads
  } else if (fx.path.extension() == ".dll") {
    r.ffgl = std::make_unique<FfglInstance>();
    if (!r.ffgl->create(fx.path, std::max(1, final_.w), std::max(1, final_.h), r.error)) r.ffgl.reset();
    else if (r.ffgl->isSource()) { r.error = "this FFGL plugin is a source (generator): use it as a clip"; r.ffgl.reset(); }
  } else {
    r.isf = std::make_unique<isf::Shader>();
    if (!isf::load(fx.path, *r.isf, r.error)) r.isf.reset();
  }
  if (!r.error.empty()) std::fprintf(stderr, "[effect] %s: %s\n", fx.path.filename().string().c_str(), r.error.c_str());
  return r;
}

// True once the video file is open (its textures made); false while it opens or if it failed.
bool Compositor::videoReady(ClipRes& r) {
  if (r.vinfoReady) return true;
  if (!r.video->hasInfo()) {
    if (std::string e = r.video->error(); !e.empty()) {
      r.failed = true;
      r.error = e;
      std::fprintf(stderr, "[clip] %s: %s\n", r.source.path.filename().string().c_str(), e.c_str());
    }
    return false;
  }
  r.vinfo = r.video->info();
  r.vinfoReady = true;
  r.texW = r.vinfo.width;
  r.texH = r.vinfo.height;
  auto makeTex = [](GLuint& tex, GLenum internal, int w, int h, GLenum format) {
    gl::glGenTextures(1, &tex);
    gl::glBindTexture(GL_TEXTURE_2D, tex);
    gl::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    gl::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    gl::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    gl::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    gl::glTexImage2D(GL_TEXTURE_2D, 0, internal, w, h, 0, format, GL_UNSIGNED_BYTE, nullptr);
  };
  if (r.vinfo.format == media::VideoPixelFormat::NV12) {
    makeTex(r.hapTex, GL_R8, r.texW, r.texH, GL_RED);                            // Y
    makeTex(r.hapAlphaTex, GL_RG8, (r.texW + 1) / 2, (r.texH + 1) / 2, GL_RG);  // interleaved U,V at half size
  } else {
    makeTex(r.hapTex, GL_RGBA8, r.texW, r.texH, GL_BGRA);
    gl::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_A, GL_ONE);  // RGB32's 4th byte is padding
  }
  std::printf("[video] %s: %dx%d %.2f fps, %s, %s decoding\n", r.source.path.filename().string().c_str(), r.vinfo.width,
              r.vinfo.height, r.vinfo.fps, r.vinfo.format == media::VideoPixelFormat::NV12 ? "NV12" : "BGRA",
              r.vinfo.hardware ? "hardware" : "software");
  return true;
}

void Compositor::pumpVideo(ClipRes& r, size_t frame) {
  r.video->request(frame);
  size_t got = 0;
  if (r.video->takeReady(r.dxt, got) && r.dxt.size() >= r.vinfo.frameBytes()) {
    r.shownFrame = got;
    gl::glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    gl::glBindTexture(GL_TEXTURE_2D, r.hapTex);
    if (r.vinfo.format == media::VideoPixelFormat::NV12) {
      gl::glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, r.texW, r.texH, GL_RED, GL_UNSIGNED_BYTE, r.dxt.data());
      gl::glBindTexture(GL_TEXTURE_2D, r.hapAlphaTex);
      gl::glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, (r.texW + 1) / 2, (r.texH + 1) / 2, GL_RG, GL_UNSIGNED_BYTE,
                          r.dxt.data() + static_cast<size_t>(r.texW) * static_cast<size_t>(r.texH));
    } else {
      gl::glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, r.texW, r.texH, GL_BGRA, GL_UNSIGNED_BYTE, r.dxt.data());
    }
    gl::glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    r.hasFrame = true;
  }
  if (const std::string e = r.video->error(); !e.empty()) r.error = e;
}

void Compositor::pumpMovie(ClipRes& r, size_t frame, bool readAhead) {
  r.hap->request(frame, readAhead);
  size_t got = 0;
  const auto& info = r.hap->info();
  if (r.hap->takeReady(r.dxt, got) && r.dxt.size() >= info.bytesPerFrame + info.alphaBytes) {
    r.shownFrame = got;
    gl::glBindTexture(GL_TEXTURE_2D, r.hapTex);
    gl::glCompressedTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, r.texW, r.texH, info.glFormat,
                                  static_cast<GLsizei>(info.bytesPerFrame), r.dxt.data());
    if (r.hapAlphaTex) {
      gl::glBindTexture(GL_TEXTURE_2D, r.hapAlphaTex);
      gl::glCompressedTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, r.texW, r.texH, info.alphaGlFormat,
                                    static_cast<GLsizei>(info.alphaBytes), r.dxt.data() + info.bytesPerFrame);
    }
    r.hasFrame = true;
  }
}

namespace {
// Evaluates `params` once and serves them to isf::bind by name.
struct ParamValues {
  std::vector<std::pair<const std::string*, std::array<float, 4>>> v;
  ParamValues(const std::vector<core::Param>& params, const core::ModContext& mod) {
    v.reserve(params.size());
    for (auto& p : params) {
      std::array<float, 4> out{};
      core::evaluate(p, mod, out.data());
      v.emplace_back(&p.name, out);
    }
  }
  core::graph::ValueEvaluator::ParamLookup graphLookup() const {
    return [this](const std::string& name, float& out) {
      for (auto& [n, val] : v) if (*n == name) { out = val[0]; return true; }
      return false;
    };
  }
  isf::ValueLookup lookup() const {
    return [this](const std::string& name) -> const float* {
      for (auto& [n, val] : v) if (*n == name) return val.data();
      return nullptr;
    };
  }
};
}  // namespace

double Compositor::clipDuration(const core::Clip& clip) {
  ClipRes& r = resFor(clip);
  if (r.video) return videoReady(r) ? static_cast<double>(r.vinfo.frames) / r.vinfo.fps : 0.0;
  return r.hap ? static_cast<double>(r.hap->info().frames) / r.hap->info().fps : 0.0;
}

std::shared_ptr<const media::PcmTrack> Compositor::audioTrack(const std::filesystem::path& path) {
  auto& slot = audioLoads_[path];
  if (!slot) {
    slot = std::make_shared<AudioLoad>();
    std::thread([load = slot, path] {
      auto pcm = std::make_shared<media::PcmTrack>();
      std::string err;
      if (media::loadAudioTrack(path, *pcm, err)) load->pcm = std::move(pcm);
      else load->error = err;
      load->done = true;
    }).detach();
  }
  return slot->done ? slot->pcm : nullptr;
}

void Compositor::addVoice(const core::Clip& clip, double triggeredAt, double pos, float gain) {
  audio::Voice v;
  if (makeVoice(clip, triggeredAt, pos, gain, v)) voices_.push_back(std::move(v));
}

bool Compositor::makeVoice(const core::Clip& clip, double triggeredAt, double pos, float gain, audio::Voice& v) {
  if (clip.source.kind != core::SourceKind::Movie) return false;
  ClipRes& r = resFor(clip);
  size_t frames = 0;
  double fps = 30;
  if (r.video) {
    if (!videoReady(r)) return false;
    frames = r.vinfo.frames;
    fps = r.vinfo.fps;
  }
  else if (r.hap) { frames = r.hap->info().frames; fps = r.hap->info().fps; }
  if (!frames || fps <= 0) return false;
  auto pcm = audioTrack(clip.source.path);
  if (!pcm) return false;
  const double dur = static_cast<double>(frames) / fps;
  double speed = core::evaluate1(clip.speed, mod_) * (clip.reverse ? -1.0 : 1.0);
  double at;
  switch (clip.playMode) {
    case core::PlayMode::Loop: at = pos - std::floor(pos / dur) * dur; break;
    case core::PlayMode::Bounce: {
      const double lap = std::floor(pos / dur);
      at = pos - lap * dur;
      if (static_cast<long long>(lap) % 2) { at = dur - at; speed = -speed; }
      break;
    }
    case core::PlayMode::RandomBeat: speed = 0; at = 0; break;  // jumps every beat: no sound
    default: at = static_cast<double>(core::movieFrame(clip.playMode, pos, frames, fps, mod_.beats)) / fps; break;
  }
  if (clip.chaseTimecode) speed = tcSeconds_ ? 1.0 : 0.0;
  if (clip.volume.id) gain *= core::evaluate1(clip.volume, mod_);
  uint64_t bits = 0;
  std::memcpy(&bits, &triggeredAt, sizeof bits);
  v.key = clip.id * 0x9E3779B97F4A7C15ull ^ bits;
  // Lip sync: frame 0 is the file's first picture; the sound is placed by the same clock.
  const double offset = r.video ? r.vinfo.startSeconds - pcm->startSeconds : 0.0;
  v.pcm = std::move(pcm);
  v.position = at + offset;
  v.speed = speed;
  v.gain = gain;
  return true;
}

const audio::Voice* Compositor::previewVoice() const {
  // Only while the preview is being drawn (it was, during this frame's UI).
  return previewVoiceFrame_ >= frameIndex_ - 1 && previewVoice_.pcm ? &previewVoice_ : nullptr;
}

double Compositor::playhead(uint64_t layerId) const {
  auto it = layerPlayhead_.find(layerId);
  return it == layerPlayhead_.end() ? 0.0 : it->second;
}

double Compositor::advance(const core::Clip& clip, double triggeredAt, double startOffset, double now) {
  auto [it, inserted] = play_.try_emplace({clip.id, triggeredAt});
  PlayState& ps = it->second;
  if (inserted) {
    ps.pos = startOffset;
    // Reverse playback of a movie from the top starts at its last frame.
    if (clip.reverse && startOffset <= 0.0) ps.pos = std::max(0.0, clipDuration(clip) - 1e-6);
    ps.lastNow = triggeredAt;
  }
  if (clip.chaseTimecode) {
    // The playhead is the timecode; without a signal it holds where it is.
    if (tcSeconds_) ps.pos = core::chasePosition(clip.chaseStart, *tcSeconds_, tcFps_);
    ps.lastNow = now;
    ps.used = true;
    return ps.pos;
  }
  const double speed = core::evaluate1(clip.speed, mod_) * (clip.reverse ? -1.0 : 1.0);
  ps.pos += (now - ps.lastNow) * speed;
  ps.lastNow = now;
  ps.used = true;
  return ps.pos;
}

void Compositor::transitionInto(GLuint from, GLuint to, float t, core::TransitionStyle style, const RenderTarget& target) {
  bindTarget(target);
  gl::glUseProgram(transProg_);
  gl::glActiveTexture(GL_TEXTURE0);
  gl::glBindTexture(GL_TEXTURE_2D, from);
  gl::glActiveTexture(GL_TEXTURE0 + 1);
  gl::glBindTexture(GL_TEXTURE_2D, to);
  gl::glUniform1i(gl::glGetUniformLocation(transProg_, "from"), 0);
  gl::glUniform1i(gl::glGetUniformLocation(transProg_, "to"), 1);
  gl::glUniform1f(gl::glGetUniformLocation(transProg_, "t"), t);
  gl::glUniform1i(gl::glGetUniformLocation(transProg_, "style"), static_cast<int>(style));
  drawFullscreen();
  gl::glActiveTexture(GL_TEXTURE0);
}

void Compositor::mixInto(GLuint dry, GLuint wet, float amount, const RenderTarget& target) {
  bindTarget(target);
  gl::glUseProgram(mixProg_);
  gl::glActiveTexture(GL_TEXTURE0);
  gl::glBindTexture(GL_TEXTURE_2D, dry);
  gl::glActiveTexture(GL_TEXTURE0 + 1);
  gl::glBindTexture(GL_TEXTURE_2D, wet);
  gl::glUniform1i(gl::glGetUniformLocation(mixProg_, "dry"), 0);
  gl::glUniform1i(gl::glGetUniformLocation(mixProg_, "wet"), 1);
  gl::glUniform1f(gl::glGetUniformLocation(mixProg_, "amount"), amount);
  drawFullscreen();
  gl::glActiveTexture(GL_TEXTURE0);
}

bool Compositor::renderClip(const core::Clip& clip, ClipRes& r, double position, const RenderTarget& target) {
  if (r.failed) return false;
  if (r.ffgl) {
    core::ModContext m = mod_;
    m.time = position;  // sources run on clip time, like ISF and graph generators
    bindTarget(target);
    gl::glClearColor(0, 0, 0, 0);
    gl::glClear(GL_COLOR_BUFFER_BIT);
    r.ffgl->process(0, target.w, target.h, target.fbo, clip.params, m);
    return true;
  }
  if (r.graph) {
    const ParamValues values(clip.params, mod_);
    core::ModContext m = mod_;
    m.time = position;  // generators run on clip time, like ISF TIME
    bindTarget(target);
    gl::glClearColor(0, 0, 0, 0);
    gl::glClear(GL_COLOR_BUFFER_BIT);
    r.graph->render(m, values.graphLookup(), 0, target.fbo, target.w, target.h, vao_);
    return true;
  }
  if (r.isf) {
    const ParamValues values(clip.params, mod_);
    isf::render(*r.isf, r.pass, {static_cast<float>(position), static_cast<float>(1.0 / 60.0), target.w, target.h, frameIndex_},
                values.lookup(), 0, target.fbo, target.w, target.h, [this] { drawFullscreen(); });
    return true;
  }
  if (r.spout || r.ndi || r.camera) {
    // Live sources: all deliver a top-down RGBA texture.
    const auto u8 = clip.source.path.u8string();
    const std::string name(reinterpret_cast<const char*>(u8.c_str()), u8.size());
    GLuint tex = 0;
    int tw = 0, th = 0;
    if (r.spout) {
      if (!r.spout->receive(name)) return false;
      tex = r.spout->texture(); tw = r.spout->width(); th = r.spout->height();
    } else if (r.ndi) {
      if (!r.ndi->receive(name)) return false;
      tex = r.ndi->texture(); tw = r.ndi->width(); th = r.ndi->height();
    } else {
      const bool ok = r.camera->receive(name);
      r.error = r.camera->status().error;
      if (!ok) return false;
      tex = r.camera->texture(); tw = r.camera->width(); th = r.camera->height();
    }
    bindTarget(target);
    gl::glUseProgram(movieProg_);
    gl::glActiveTexture(GL_TEXTURE0);
    gl::glBindTexture(GL_TEXTURE_2D, tex);
    gl::glUniform1i(gl::glGetUniformLocation(movieProg_, "tex"), 0);
    gl::glUniform1i(gl::glGetUniformLocation(movieProg_, "kind"), 0);
    setFit(gl::glGetUniformLocation(movieProg_, "fitScale"), tw, th, target.w, target.h);
    gl::glUniform2f(gl::glGetUniformLocation(movieProg_, "texScale"), 1.f, 1.f);
    drawFullscreen();
    return true;
  }
  if (r.video) {
    if (!videoReady(r)) return false;
    const auto& info = r.vinfo;
    const size_t want = core::movieFrame(clip.playMode, position, info.frames, info.fps, mod_.beats);
    const bool playback = &target != &r.thumb;
    if (playback) { r.lastPlayed = frameIndex_; r.videoIdle = false; }
    r.startFrame = clip.reverse && info.frames ? info.frames - 1 : 0;
    // A thumbnail asks for the first frame; playback (which may share the clip) moves on from there.
    if (playback || !r.hasFrame) pumpVideo(r, want);
    if (!r.hasFrame) return false;
    if (playback) ++(r.shownFrame == want ? movieStats_.onTime : movieStats_.late);
    bindTarget(target);
    gl::glUseProgram(movieProg_);
    gl::glActiveTexture(GL_TEXTURE0);
    gl::glBindTexture(GL_TEXTURE_2D, r.hapTex);
    gl::glUniform1i(gl::glGetUniformLocation(movieProg_, "tex"), 0);
    const bool nv12 = info.format == media::VideoPixelFormat::NV12;
    gl::glUniform1i(gl::glGetUniformLocation(movieProg_, "kind"), nv12 ? 3 : 0);
    if (nv12) {
      gl::glActiveTexture(GL_TEXTURE0 + 1);
      gl::glBindTexture(GL_TEXTURE_2D, r.hapAlphaTex);
      gl::glUniform1i(gl::glGetUniformLocation(movieProg_, "alphaTex"), 1);
      gl::glUniform1i(gl::glGetUniformLocation(movieProg_, "yuvMode"), (info.yuv709 ? 0 : 1) | (info.fullRange ? 2 : 0));
      gl::glActiveTexture(GL_TEXTURE0);
    }
    setFit(gl::glGetUniformLocation(movieProg_, "fitScale"), info.width, info.height, target.w, target.h);
    gl::glUniform2f(gl::glGetUniformLocation(movieProg_, "texScale"), 1.f, 1.f);
    drawFullscreen();
    return true;
  }
  if (r.hap) {
    const auto& info = r.hap->info();
    const size_t want = core::movieFrame(clip.playMode, position, info.frames, info.fps, mod_.beats);
    const bool playback = &target != &r.thumb;
    if (playback) { r.lastPlayed = frameIndex_; r.trimmed = false; }
    pumpMovie(r, want, playback);
    if (!r.hasFrame) return false;
    if (&target != &r.thumb) ++(r.shownFrame == want ? movieStats_.onTime : movieStats_.late);
    bindTarget(target);
    gl::glUseProgram(movieProg_);
    gl::glActiveTexture(GL_TEXTURE0);
    gl::glBindTexture(GL_TEXTURE_2D, r.hapTex);
    gl::glUniform1i(gl::glGetUniformLocation(movieProg_, "tex"), 0);
    gl::glUniform1i(gl::glGetUniformLocation(movieProg_, "kind"),
                    info.kind == media::HapKind::YCoCgAlpha ? 2 : info.kind == media::HapKind::YCoCgDXT5 ? 1 : 0);
    gl::glActiveTexture(GL_TEXTURE0 + 1);
    gl::glBindTexture(GL_TEXTURE_2D, r.hapAlphaTex);
    gl::glUniform1i(gl::glGetUniformLocation(movieProg_, "alphaTex"), 1);
    gl::glActiveTexture(GL_TEXTURE0);
    setFit(gl::glGetUniformLocation(movieProg_, "fitScale"), info.width, info.height, target.w, target.h);
    gl::glUniform2f(gl::glGetUniformLocation(movieProg_, "texScale"), float(info.width) / r.texW,
                    float(info.height) / r.texH);
    drawFullscreen();
    return true;
  }
  return false;
}

int Compositor::applyChain(const std::vector<core::Effect>& chain, RenderTarget* rts[3], int cur, double now) {
  for (const auto& fx : chain) {
    if (fx.bypassed) continue;
    EffectRes& r = resFor(fx);
    if (!r.isf && !r.ffgl && !(r.graph && r.graph->ready())) continue;
    const float mix = core::evaluate1(fx.mix, mod_);
    if (mix <= 0.001f) continue;
    const int a = (cur + 1) % 3, b = (cur + 2) % 3;

    // Effect pass: rts[cur] -> rts[a]
    clearTarget(*rts[a]);
    if (r.graph) {
      const ParamValues values(fx.params, mod_);
      r.graph->render(mod_, values.graphLookup(), rts[cur]->tex, rts[a]->fbo, rts[a]->w, rts[a]->h, vao_);
      if (mix >= 0.999f) { cur = a; continue; }
      mixInto(rts[cur]->tex, rts[a]->tex, mix, *rts[b]);
      cur = b;
      continue;
    }
    if (r.ffgl) {
      r.ffgl->process(rts[cur]->tex, rts[a]->w, rts[a]->h, rts[a]->fbo, fx.params, mod_);
      if (mix >= 0.999f) { cur = a; continue; }
      mixInto(rts[cur]->tex, rts[a]->tex, mix, *rts[b]);
      cur = b;
      continue;
    }
    const ParamValues values(fx.params, mod_);
    isf::render(*r.isf, r.pass, {static_cast<float>(now), static_cast<float>(1.0 / 60.0), rts[a]->w, rts[a]->h, frameIndex_},
                values.lookup(), rts[cur]->tex, rts[a]->fbo, rts[a]->w, rts[a]->h, [this] { drawFullscreen(); });
    if (mix >= 0.999f) { cur = a; continue; }

    // Dry/wet: mix(rts[cur], rts[a]) -> rts[b]
    mixInto(rts[cur]->tex, rts[a]->tex, mix, *rts[b]);
    cur = b;
  }
  return cur;
}

void Compositor::render(const core::Composition& comp, double now, const core::ModContext& mod) {
  mod_ = mod;
  layerPlayhead_.clear();
  voices_.clear();
  if (final_.w != comp.width || final_.h != comp.height) {
    for (auto* t : {&compA_, &compB_, &scratch_, &fxA_, &fxB_, &trans_, &final_, &mixOut_}) { t->destroy(); t->create(comp.width, comp.height); }
  }
  // Layer groups routed to a slice get their own composite.
  std::vector<uint64_t> routedGroups;
  for (auto& sc : comp.output.screens)
    for (auto& sl : sc.slices)
      if (sc.enabled && sl.enabled && sl.sourceGroup && std::find(routedGroups.begin(), routedGroups.end(), sl.sourceGroup) == routedGroups.end())
        routedGroups.push_back(sl.sourceGroup);
  for (auto it = groupOut_.begin(); it != groupOut_.end();) {
    if (std::find(routedGroups.begin(), routedGroups.end(), it->first) == routedGroups.end()) {
      it->second.t[0].destroy();
      it->second.t[1].destroy();
      it = groupOut_.erase(it);
    } else {
      ++it;
    }
  }
  for (uint64_t g : routedGroups) {
    GroupOut& go = groupOut_[g];
    for (auto& t : go.t)
      if (t.w != comp.width || t.h != comp.height) { t.destroy(); t.create(comp.width, comp.height); }
    go.front = 0;
    clearTarget(go.t[0]);
  }
  // Mixer plugins of layers that no longer use one are released.
  for (auto it = mixers_.begin(); it != mixers_.end();) {
    const bool used = std::any_of(comp.layers.begin(), comp.layers.end(),
                                  [&](const core::Layer& l) { return l.id == it->first && !l.blendPlugin.empty(); });
    it = used ? std::next(it) : mixers_.erase(it);
  }
  for (auto it = transMixers_.begin(); it != transMixers_.end();) {
    const bool used = std::any_of(comp.layers.begin(), comp.layers.end(), [&](const core::Layer& l) {
      return l.id == it->first && (!l.transitionPlugin.empty() || !l.fadePlugin.empty());
    });
    it = used ? std::next(it) : transMixers_.erase(it);
  }
  gl::glDisable(GL_BLEND);
  gl::glDisable(GL_SCISSOR_TEST);
  clearTarget(compA_);
  RenderTarget* src = &compA_;
  RenderTarget* dst = &compB_;
  routed_.assign(comp.layers.size(), false);
  for (auto& sc : comp.output.screens)
    for (auto& sl : sc.slices)
      if (sc.enabled && sl.enabled && sl.sourceLayer >= 0 && sl.sourceLayer < static_cast<int>(routed_.size()))
        routed_[static_cast<size_t>(sl.sourceLayer)] = true;
  for (size_t i = 0; i < routed_.size(); ++i) {
    if (!routed_[i]) continue;
    RenderTarget& t = layerOut_[static_cast<int>(i)];
    if (t.w != comp.width || t.h != comp.height) { t.destroy(); t.create(comp.width, comp.height); }
    clearTarget(t);
  }

  // Sound: every playing movie clip at its layer's volume. Opacity is the picture only, so a
  // faded-out layer still plays; a bypassed layer is off, and solo keeps only the solo layers.
  const bool anySolo = std::any_of(comp.layers.begin(), comp.layers.end(), [](const core::Layer& l) { return l.solo; });
  for (const auto& layer : comp.layers) {
    const core::Clip* slot = comp.playingClip(layer);
    if (!slot || layer.bypassed || (anySolo && !layer.solo)) continue;
    const float vol = layer.volume.id ? core::evaluate1(layer.volume, mod_) : 1.f;
    if (vol <= 0.f) continue;
    const double pos = advance(*slot, layer.triggeredAt, layer.startOffset, now);  // the same playhead the picture uses
    const core::Clip* prev = nullptr;
    float t = 1.f;
    if (layer.prevColumn >= 0 && layer.transitionStart >= 0 && layer.fadeSeconds > 0.f) {
      t = std::clamp(static_cast<float>((now - layer.transitionStart) / layer.fadeSeconds), 0.f, 1.f);
      if (t < 1.f && layer.clips[static_cast<size_t>(layer.prevColumn)]) prev = &*layer.clips[static_cast<size_t>(layer.prevColumn)];
    }
    // Across a transition the outgoing clip's sound fades out as the incoming one's fades in.
    addVoice(*slot, layer.triggeredAt, pos, vol * (prev ? t : 1.f));
    if (prev) addVoice(*prev, layer.prevTriggeredAt, advance(*prev, layer.prevTriggeredAt, layer.prevStartOffset, now), vol * (1.f - t));
  }

  for (size_t layerIndex = 0; layerIndex < comp.layers.size(); ++layerIndex) {
    const auto& layer = comp.layers[layerIndex];
    const float opacity = core::evaluate1(layer.opacity, mod_) * core::layerVisibility(comp, layer, mod_);
    const core::Clip* slot = comp.playingClip(layer);
    if (!slot || opacity <= 0.f) continue;
    const double pos = advance(*slot, layer.triggeredAt, layer.startOffset, now);
    layerPlayhead_[layer.id] = pos;
    const core::Clip* prev = nullptr;
    float t = 1.f;
    if (layer.prevColumn >= 0 && layer.transitionStart >= 0 && layer.fadeSeconds > 0.f) {
      t = static_cast<float>((now - layer.transitionStart) / layer.fadeSeconds);
      if (t < 1.f) prev = layer.clips[static_cast<size_t>(layer.prevColumn)] ? &*layer.clips[static_cast<size_t>(layer.prevColumn)] : nullptr;
    }
    // "Play once & clear": a movie that reached its end (either direction) clears its layer.
    if (slot->playMode == core::PlayMode::OnceClear && slot->source.kind == core::SourceKind::Movie) {
      const double dur = clipDuration(*slot);
      if (dur > 0 && now - layer.triggeredAt > 0.05 && (slot->reverse ? pos <= 0.0 : pos >= dur)) endedLayers_.push_back(layer.id);
    }
    // A clip's params and effects can count time from when it was fired ("restart with clip").
    auto clipClock = [&](double triggeredAt) {
      mod_.clipTime = std::max(0.0, now - triggeredAt);
      mod_.clipBeats = mod_.clipTime * mod_.bpm / 60.0;
    };
    clipClock(layer.triggeredAt);
    clearTarget(scratch_);
    timer_.begin(FrameTimer::Clips);
    const bool drew = renderClip(*slot, resFor(*slot), pos, scratch_);
    timer_.end(FrameTimer::Clips);
    if (!drew && !prev) { mod_.clipTime = mod_.clipBeats = -1; continue; }

    RenderTarget* pool[3] = {&scratch_, &fxA_, &fxB_};
    timer_.begin(FrameTimer::LayerEffects);
    int cur = applyChain(slot->effects, pool, 0, now);
    if (prev) {
      // Transition: keep the incoming clip in trans_, render the outgoing clip, then combine.
      mixInto(pool[cur]->tex, pool[cur]->tex, 0.f, trans_);
      clipClock(layer.prevTriggeredAt);
      const double prevPos = advance(*prev, layer.prevTriggeredAt, layer.prevStartOffset, now);
      clearTarget(scratch_);
      renderClip(*prev, resFor(*prev), prevPos, scratch_);
      const int pc = applyChain(prev->effects, pool, 0, now);
      const int out = (pc + 1) % 3;
      const float tt = std::clamp(t, 0.f, 1.f);
      if (layer.fadePlugin.empty() || !mixerTransition(layer, pool[pc]->tex, trans_.tex, tt, *pool[out]))
        transitionInto(pool[pc]->tex, trans_.tex, tt, layer.fadeStyle, *pool[out]);
      cur = out;
    }
    mod_.clipTime = mod_.clipBeats = -1;  // layer effects run on global time
    cur = applyChain(layer.effects, pool, cur, now);
    if (routed_[layerIndex]) mixInto(pool[cur]->tex, pool[cur]->tex, 0.f, layerOut_[static_cast<int>(layerIndex)]);
    timer_.end(FrameTimer::LayerEffects);

    timer_.begin(FrameTimer::Blend);
    blendLayer(layer, src->tex, pool[cur]->tex, opacity, *dst);
    std::swap(src, dst);
    if (layer.group)  // also into its group's own composite, if a slice shows that group
      if (auto g = groupOut_.find(layer.group); g != groupOut_.end()) {
        GroupOut& go = g->second;
        blendLayer(layer, go.t[go.front].tex, pool[cur]->tex, opacity, go.t[1 - go.front]);
        go.front = 1 - go.front;
      }
    timer_.end(FrameTimer::Blend);
  }

  // Composition effects run on the flattened layer stack.
  timer_.begin(FrameTimer::CompEffects);
  RenderTarget* pool[3] = {src, dst, &fxA_};
  RenderTarget* result = pool[applyChain(comp.effects, pool, 0, now)];

  bindTarget(final_);
  gl::glUseProgram(masterProg_);
  gl::glActiveTexture(GL_TEXTURE0);
  gl::glBindTexture(GL_TEXTURE_2D, result->tex);
  gl::glUniform1i(gl::glGetUniformLocation(masterProg_, "tex"), 0);
  gl::glUniform1f(gl::glGetUniformLocation(masterProg_, "master"), core::evaluate1(comp.master, mod_));
  drawFullscreen();
  gl::glBindFramebuffer(GL_FRAMEBUFFER, 0);
  timer_.end(FrameTimer::CompEffects);
  // Preload: every idle movie clip in the grid keeps its start frame decoded, so firing a
  // column shows the right frame at once (about 2 MB per clip at 1080p).
  for (const auto& layer : comp.layers) {
    const core::Clip* playing = comp.playingClip(layer);
    for (size_t col = 0; col < layer.clips.size(); ++col) {
      const auto& slot = layer.clips[col];
      if (!slot || slot->source.kind != core::SourceKind::Movie || &*slot == playing) continue;
      if (static_cast<int>(col) == layer.prevColumn && layer.transitionStart >= 0) continue;  // fading out
      if (slot->chaseTimecode || slot->playMode == core::PlayMode::RandomBeat) continue;  // start frame unknown
      ClipRes& r = resFor(*slot);
      if (!r.hap) continue;
      const auto& info = r.hap->info();
      const size_t frames = info.frames;
      // The start frame, then the frames at the clip's cue points (jumps land on them).
      std::vector<size_t> pin{slot->reverse && frames ? frames - 1 : 0};
      for (double cue : slot->cues)
        if (cue >= 0) pin.push_back(core::movieFrame(slot->playMode, cue, frames, info.fps, 0.0));
      r.hap->prime(pin);
    }
  }
  // Movies not drawn for ~2 s give back their read-ahead frames (about 12 MB each at 1080p).
  for (auto& [id, r] : clips_)
    if (r.hap && !r.trimmed && frameIndex_ - r.lastPlayed > 240) { r.hap->trim(); r.trimmed = true; }
  // Video files likewise: an idle one keeps only the frame it shows (its texture has it too).
  for (auto& [id, r] : clips_)
    if (r.video && r.hasFrame && !r.videoIdle && frameIndex_ - r.lastPlayed > 240) {
      // Keep the frame the clip starts on (its last one when it plays in reverse).
      r.video->trim(r.startFrame);
      r.dxt = {};
      r.videoIdle = true;
    }
  ++frameIndex_;
  lastNow_ = now;
  // Forget playheads of play-throughs that did not render this frame.
  for (auto it = play_.begin(); it != play_.end();) {
    if (!it->second.used) it = play_.erase(it);
    else { it->second.used = false; ++it; }
  }
}

GLuint Compositor::renderPreview(const core::Clip& source, double clipTime) {
  const int w = std::max(64, final_.w / 2), h = std::max(36, final_.h / 2);
  for (auto& t : preview_)
    if (t.w != w || t.h != h) { t.destroy(); t.create(w, h); }
  core::Clip clip = source;
  clip.id = kPreviewClipId;  // its own decoder and play state
  previewSource_ = clip.source.path;
  ClipRes& r = resFor(clip);
  // The preview's sound (the app decides whether it is heard).
  previewVoice_ = audio::Voice{};
  if (makeVoice(clip, 0.0, std::max(0.0, clipTime), 1.f, previewVoice_)) previewVoiceFrame_ = frameIndex_;
  clearTarget(preview_[0]);
  if (!renderClip(clip, r, std::max(0.0, clipTime), preview_[0])) {
    gl::glBindFramebuffer(GL_FRAMEBUFFER, 0);
    return 0;
  }
  RenderTarget* pool[3] = {&preview_[0], &preview_[1], &preview_[2]};
  const int at = applyChain(clip.effects, pool, 0, lastNow_);
  gl::glBindFramebuffer(GL_FRAMEBUFFER, 0);
  return pool[at]->tex;
}

GLuint Compositor::thumbnail(const core::Clip& clip) {
  ClipRes& r = resFor(clip);
  if (r.thumbDone) return r.thumb.tex;
  if (r.failed) return 0;
  if (!r.thumb.tex) r.thumb.create(192, 108);
  clearTarget(r.thumb);
  // Generators: snapshot at t = 1 s. Movies: first decoded frame (arrives asynchronously).
  const double thumbPos = r.isf ? 1.0 : 0.0;
  const bool drawn = renderClip(clip, r, thumbPos, r.thumb);
  gl::glBindFramebuffer(GL_FRAMEBUFFER, 0);
  if (drawn) r.thumbDone = true;
  return drawn ? r.thumb.tex : 0;
}

bool Compositor::readThumbnailRGBA(const core::Clip& clip, std::vector<unsigned char>& rgba, int& w, int& h) {
  if (!thumbnail(clip)) return false;
  const ClipRes& r = clips_.at(clip.id);
  w = r.thumb.w;
  h = r.thumb.h;
  rgba.resize(static_cast<size_t>(w) * h * 4);
  gl::glBindFramebuffer(GL_FRAMEBUFFER, r.thumb.fbo);
  gl::glPixelStorei(GL_PACK_ALIGNMENT, 1);
  gl::glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
  gl::glBindFramebuffer(GL_FRAMEBUFFER, 0);
  return true;
}

int Compositor::reloadChangedShaders() {
  int reloaded = 0;
  auto check = [&](std::unique_ptr<isf::Shader>& sh, isf::PassState& pass, std::string& error, bool* thumbDone) {
    if (!sh) return;
    std::error_code ec;
    const auto mt = std::filesystem::last_write_time(sh->path, ec);
    if (ec || mt == sh->mtime) return;
    isf::Shader fresh;
    std::string err;
    if (isf::load(sh->path, fresh, err)) {
      isf::destroy(*sh);
      isf::destroyState(pass);
      *sh = std::move(fresh);
      error.clear();
      if (thumbDone) *thumbDone = false;
      ++reloaded;
      std::printf("[isf] reloaded %s\n", sh->path.filename().string().c_str());
    } else {
      sh->mtime = mt;  // don't retry until the file changes again
      error = err;
      std::fprintf(stderr, "[isf] %s: %s\n", sh->path.filename().string().c_str(), err.c_str());
    }
  };
  for (auto& [id, r] : clips_) check(r.isf, r.pass, r.error, &r.thumbDone);
  for (auto& [id, e] : effects_) check(e.isf, e.pass, e.error, nullptr);
  // Node graphs: reload in place (a graph that fails keeps rendering its last good version).
  std::vector<std::filesystem::path> graphs;
  auto checkGraph = [&](GraphInstance* g, std::string& error, bool* thumbDone, bool* failed) {
    if (!g || !g->changedOnDisk()) return;
    std::string err;
    const auto path = g->path();
    if (g->load(path, err)) {
      error.clear();
      if (failed) *failed = false;
      if (thumbDone) *thumbDone = false;
      if (std::find(graphs.begin(), graphs.end(), path) == graphs.end()) graphs.push_back(path);
      std::printf("[graph] reloaded %s\n", path.filename().string().c_str());
    } else {
      error = err;
      std::fprintf(stderr, "[graph] %s: %s\n", path.filename().string().c_str(), err.c_str());
    }
  };
  for (auto& [id, r] : clips_) checkGraph(r.graph.get(), r.error, &r.thumbDone, &r.failed);
  for (auto& [id, e] : effects_) checkGraph(e.graph.get(), e.error, nullptr, nullptr);
  reloaded += static_cast<int>(graphs.size());
  for (auto& p : graphs) reloadedGraphs_.push_back(p);
  return reloaded;
}

std::string Compositor::errorFor(uint64_t id) const {
  if (auto it = clips_.find(id); it != clips_.end()) return it->second.error;
  if (auto it = effects_.find(id); it != effects_.end()) return it->second.error;
  return {};
}

void Compositor::collect(const core::Composition& comp) {
  // Decoded sound tracks of files no clip uses any more are released.
  for (auto it = audioLoads_.begin(); it != audioLoads_.end();) {
    bool used = false;
    for (auto& l : comp.layers) {
      for (auto& c : l.clips) used |= c && c->source.path == it->first;
      used |= l.held && l.held->source.path == it->first;
    }
    used |= it->first == previewSource_;
    it = used || !it->second->done ? std::next(it) : audioLoads_.erase(it);
  }
  std::map<uint64_t, bool> liveClips, liveFx;
  auto markFx = [&](const std::vector<core::Effect>& fx) { for (auto& e : fx) liveFx[e.id] = true; };
  markFx(comp.effects);
  for (auto& l : comp.layers) {
    markFx(l.effects);
    for (auto& c : l.clips)
      if (c) { liveClips[c->id] = true; markFx(c->effects); }
    if (l.held) { liveClips[l.held->id] = true; markFx(l.held->effects); }
  }
  for (auto it = clips_.begin(); it != clips_.end();) {
    if (liveClips.count(it->first) || it->first == kPreviewClipId) { ++it; continue; }
    destroyRes(it->second);
    it = clips_.erase(it);
  }
  for (auto it = effects_.begin(); it != effects_.end();) {
    if (liveFx.count(it->first)) { ++it; continue; }
    destroyRes(it->second);
    it = effects_.erase(it);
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

void Compositor::drawSlice(const core::Slice& sl, GLuint source, bool straightAlpha, float gain) {
  // Tessellate the warp grid: 8 sub-quads per cell edge keeps bilinear/smooth warps curved.
  const int sub = 8;
  const int nu = sl.gridCols * sub, nv = sl.gridRows * sub;
  sliceVerts_.clear();
  sliceVerts_.reserve(static_cast<size_t>(nu) * nv * 6 * 4);
  auto vert = [&](int i, int j) {
    const float u = static_cast<float>(i) / nu, v = static_cast<float>(j) / nv;
    const core::Vec2 p = core::warpPoint(sl, u, v);
    sliceVerts_.insert(sliceVerts_.end(), {p.x * 2.f - 1.f, 1.f - p.y * 2.f, u, v});
  };
  for (int j = 0; j < nv; ++j)
    for (int i = 0; i < nu; ++i) {
      vert(i, j); vert(i + 1, j); vert(i + 1, j + 1);
      vert(i, j); vert(i + 1, j + 1); vert(i, j + 1);
    }
  gl::glUseProgram(sliceProg_);
  gl::glActiveTexture(GL_TEXTURE0);
  gl::glBindTexture(GL_TEXTURE_2D, source);
  gl::glUniform1i(gl::glGetUniformLocation(sliceProg_, "src"), 0);
  gl::glUniform4f(gl::glGetUniformLocation(sliceProg_, "inRect"), sl.inX, sl.inY, sl.inW, sl.inH);
  gl::glUniform4f(gl::glGetUniformLocation(sliceProg_, "edge"), sl.edge.left, sl.edge.right, sl.edge.top, sl.edge.bottom);
  gl::glUniform2f(gl::glGetUniformLocation(sliceProg_, "curve"), sl.edge.power, sl.edge.gamma);
  gl::glUniform1f(gl::glGetUniformLocation(sliceProg_, "gain"), gain);
  gl::glUniform1i(gl::glGetUniformLocation(sliceProg_, "straight"), straightAlpha ? 1 : 0);
  const int maskCount = static_cast<int>(std::min(sl.mask.size(), core::kMaxMaskPoints));
  std::vector<float> mask;
  for (int i = 0; i < maskCount; ++i) { mask.push_back(sl.mask[static_cast<size_t>(i)].x); mask.push_back(sl.mask[static_cast<size_t>(i)].y); }
  if (maskCount > 0) gl::glUniform2fv(gl::glGetUniformLocation(sliceProg_, "maskPts"), maskCount, mask.data());
  gl::glUniform1i(gl::glGetUniformLocation(sliceProg_, "maskCount"), maskCount >= 3 ? maskCount : 0);
  gl::glUniform1i(gl::glGetUniformLocation(sliceProg_, "maskInvert"), sl.maskInvert ? 1 : 0);
  gl::glUniform1f(gl::glGetUniformLocation(sliceProg_, "maskFeather"), sl.maskFeather);
  gl::glUniform1f(gl::glGetUniformLocation(sliceProg_, "blackLevel"), sl.blackLevel);
  GLint vp[4] = {0, 0, 1, 1};
  gl::glGetIntegerv(0x0BA2 /* GL_VIEWPORT */, vp);
  gl::glUniform2f(gl::glGetUniformLocation(sliceProg_, "screenSize"), static_cast<float>(vp[2]), static_cast<float>(vp[3]));
  gl::glBindVertexArray(sliceVao_);
  gl::glBindBuffer(GL_ARRAY_BUFFER, sliceVbo_);
  gl::glBufferData(GL_ARRAY_BUFFER, static_cast<std::ptrdiff_t>(sliceVerts_.size() * sizeof(float)), sliceVerts_.data(), GL_DYNAMIC_DRAW);
  gl::glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(sliceVerts_.size() / 4));
  gl::glBindVertexArray(0);
}

void Compositor::renderOutputs(const core::Composition& comp) {
  timer_.begin(FrameTimer::Outputs);
  struct EndOutputs { FrameTimer& t; ~EndOutputs() { t.end(FrameTimer::Outputs); } } endOutputs{timer_};
  const auto& screens = comp.output.screens;
  while (screens_.size() > screens.size()) { screens_.back().destroy(); screens_.pop_back(); }
  screens_.resize(screens.size());
  for (size_t i = 0; i < screens.size(); ++i) {
    const core::Screen& sc = screens[i];
    RenderTarget& t = screens_[i];
    if (t.w != sc.width || t.h != sc.height) { t.destroy(); t.create(sc.width, sc.height); }
    clearTarget(t);  // transparent black; output windows show it on black
    if (!sc.enabled) continue;
    gl::glEnable(GL_BLEND);
    gl::glBlendFunc(GL_ONE, GL_ONE);  // overlapping slices in one screen add up (soft edges sum to 1)
    for (const auto& sl : sc.slices) {
      if (!sl.enabled) continue;
      if (sl.sourceGroup) {  // one layer group, blended on its own (opacities already applied)
        auto it = groupOut_.find(sl.sourceGroup);
        if (it != groupOut_.end()) drawSlice(sl, it->second.t[it->second.front].tex, false, sl.brightness);
        continue;
      }
      if (sl.sourceLayer >= 0) {
        auto it = layerOut_.find(sl.sourceLayer);
        if (sl.sourceLayer >= static_cast<int>(comp.layers.size()) || it == layerOut_.end()) continue;
        const float opacity = core::evaluate1(comp.layers[static_cast<size_t>(sl.sourceLayer)].opacity, mod_);
        drawSlice(sl, it->second.tex, true, sl.brightness * opacity);
      } else {
        drawSlice(sl, final_.tex, false, sl.brightness);
      }
    }
    gl::glDisable(GL_BLEND);
  }
  gl::glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

bool Compositor::readScreenRGBA(size_t i, std::vector<unsigned char>& rgba) {
  if (i >= screens_.size() || !screens_[i].fbo) return false;
  const RenderTarget& t = screens_[i];
  rgba.resize(static_cast<size_t>(t.w) * t.h * 4);
  gl::glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);
  gl::glPixelStorei(GL_PACK_ALIGNMENT, 1);
  gl::glReadPixels(0, 0, t.w, t.h, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
  gl::glBindFramebuffer(GL_FRAMEBUFFER, 0);
  return true;
}

void Compositor::sampleFinal(const std::vector<core::Vec2>& points, std::vector<uint8_t>& rgb) {
  rgb.assign(points.size() * 3, 0);
  if (!final_.tex) return;
  // Read a small downscaled copy once per frame, then sample on the CPU.
  constexpr int kW = 384, kH = 216;
  if (ledReadAt_ != lastNow_) {
    if (!ledRT_.tex) ledRT_.create(kW, kH);
    bindTarget(ledRT_);
    gl::glUseProgram(blitProg_);
    gl::glActiveTexture(GL_TEXTURE0);
    gl::glBindTexture(GL_TEXTURE_2D, final_.tex);
    gl::glUniform1i(gl::glGetUniformLocation(blitProg_, "tex"), 0);
    gl::glUniform2f(gl::glGetUniformLocation(blitProg_, "fitScale"), 1.f, 1.f);
    drawFullscreen();
    ledPixels_.resize(static_cast<size_t>(kW) * kH * 4);
    gl::glPixelStorei(GL_PACK_ALIGNMENT, 1);
    gl::glReadPixels(0, 0, kW, kH, GL_RGBA, GL_UNSIGNED_BYTE, ledPixels_.data());
    gl::glBindFramebuffer(GL_FRAMEBUFFER, 0);
    ledReadAt_ = lastNow_;
  }
  for (size_t i = 0; i < points.size(); ++i) {
    const int x = std::clamp(static_cast<int>(points[i].x * kW), 0, kW - 1);
    const int y = std::clamp(static_cast<int>((1.f - points[i].y) * kH), 0, kH - 1);  // GL rows are bottom-up
    const unsigned char* p = &ledPixels_[(static_cast<size_t>(y) * kW + x) * 4];
    rgb[i * 3] = p[0];
    rgb[i * 3 + 1] = p[1];
    rgb[i * 3 + 2] = p[2];
  }
}

bool Compositor::readFinalRGBA(std::vector<unsigned char>& rgba) {
  if (!final_.fbo) return false;
  rgba.resize(size_t(final_.w) * final_.h * 4);
  gl::glBindFramebuffer(GL_FRAMEBUFFER, final_.fbo);
  gl::glPixelStorei(GL_PACK_ALIGNMENT, 1);
  gl::glReadPixels(0, 0, final_.w, final_.h, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
  gl::glBindFramebuffer(GL_FRAMEBUFFER, 0);
  return true;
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
