#include "render/graph_renderer.h"

#include <algorithm>
#include <cstdio>
#include <vector>

#include "media/image.h"
#include "ml/model_runner.h"

namespace palantir::render {
namespace {

using core::graph::NodeDef;
using core::graph::PortType;

constexpr const char* kVS = R"(#version 410 core
out vec2 uv;
void main() {
  vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
  uv = p;
  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
})";

constexpr const char* kHeader = R"(#version 410 core
in vec2 uv;
out vec4 color;
uniform vec2 renderSize;
const float TAU = 6.28318530718;
float aspect() { return renderSize.x / max(renderSize.y, 1.0); }
mat2 rot(float a) { float c = cos(a), s = sin(a); return mat2(c, s, -s, c); }
float luma(vec3 c) { return dot(c, vec3(0.2126, 0.7152, 0.0722)); }
vec3 hsv2rgb(vec3 c) {
  vec3 p = abs(fract(c.xxx + vec3(1.0, 2.0 / 3.0, 1.0 / 3.0)) * 6.0 - 3.0);
  return c.z * mix(vec3(1.0), clamp(p - 1.0, 0.0, 1.0), c.y);
}
)";

struct ShaderSrc { const char* type; const char* body; };

// Uniform names match port names. Options arrive as floats (index).
const ShaderSrc kShaders[] = {
    {"output", R"(uniform sampler2D image;
void main() { color = texture(image, uv); })"},
    {"solid", R"(uniform float r, g, b, a;
void main() { color = vec4(r, g, b, a); })"},
    {"gradient", R"(uniform float hue, spread, angle, offset;
void main() {
  vec2 d = vec2(cos(angle * TAU), sin(angle * TAU));
  float t = dot((uv - 0.5) * vec2(aspect(), 1.0), d) + 0.5 + offset;
  color = vec4(hsv2rgb(vec3(fract(hue + t * spread), 0.85, 1.0)), 1.0);
})"},
    {"noise", R"(uniform float scale, time, detail, contrast;
float hash(vec3 p) { p = fract(p * 0.3183099 + 0.1); p *= 17.0; return fract(p.x * p.y * p.z * (p.x + p.y + p.z)); }
float vnoise(vec3 x) {
  vec3 i = floor(x), f = fract(x);
  f = f * f * (3.0 - 2.0 * f);
  return mix(mix(mix(hash(i), hash(i + vec3(1, 0, 0)), f.x), mix(hash(i + vec3(0, 1, 0)), hash(i + vec3(1, 1, 0)), f.x), f.y),
             mix(mix(hash(i + vec3(0, 0, 1)), hash(i + vec3(1, 0, 1)), f.x), mix(hash(i + vec3(0, 1, 1)), hash(i + vec3(1, 1, 1)), f.x), f.y), f.z);
}
void main() {
  vec3 p = vec3((uv - 0.5) * vec2(aspect(), 1.0) * scale, time * 0.25);
  float v = 0.0, amp = 0.5, norm = 0.0;
  int oct = int(clamp(detail, 1.0, 8.0));
  for (int i = 0; i < 8; ++i) {
    if (i >= oct) break;
    v += amp * vnoise(p); norm += amp;
    p = p * 2.03 + vec3(17.1, 3.7, 0.0); amp *= 0.5;
  }
  v = clamp((v / norm - 0.5) * contrast + 0.5, 0.0, 1.0);
  color = vec4(vec3(v), 1.0);
})"},
    {"shape", R"(uniform float kind, size, thickness, softness, x, y;
float sdTriangle(vec2 p, float r) {
  const float k = sqrt(3.0);
  p.x = abs(p.x) - r; p.y = p.y + r / k;
  if (p.x + k * p.y > 0.0) p = vec2(p.x - k * p.y, -k * p.x - p.y) / 2.0;
  p.x -= clamp(p.x, -2.0 * r, 0.0);
  return -length(p) * sign(p.y);
}
void main() {
  vec2 p = (uv - vec2(x, y)) * vec2(aspect(), 1.0);
  int k = int(kind + 0.5);
  float d;
  if (k == 0) d = length(p) - size;
  else if (k == 1) d = abs(length(p) - size) - thickness;
  else if (k == 2) { vec2 q = abs(p) - vec2(size); d = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0); }
  else d = sdTriangle(p, size);
  float a = 1.0 - smoothstep(-softness, softness + 1e-4, d);
  color = vec4(vec3(1.0), a);
})"},
    {"transform", R"(uniform sampler2D image;
uniform float x, y, rotate, scale, edges;
void main() {
  vec2 asp = vec2(aspect(), 1.0);
  vec2 p = (uv - 0.5 - vec2(x, y)) * asp;
  p = rot(-rotate * TAU) * p / max(scale, 1e-3);
  vec2 s = p / asp + 0.5;
  int e = int(edges + 0.5);
  if (e == 1) s = fract(s);
  else if (e == 2) s = 1.0 - abs(1.0 - mod(s, 2.0));
  else if (any(lessThan(s, vec2(0.0))) || any(greaterThan(s, vec2(1.0)))) { color = vec4(0.0); return; }
  color = texture(image, s);
})"},
    {"blur", R"(uniform sampler2D image;
uniform float radius;
void main() {
  if (radius < 0.5) { color = texture(image, uv); return; }
  vec4 sum = vec4(0.0);
  float wsum = 0.0;
  const int N = 32;
  for (int i = 0; i < N; ++i) {
    float t = (float(i) + 0.5) / float(N);
    float ang = float(i) * 2.39996323;  // golden angle spiral
    vec2 o = vec2(cos(ang), sin(ang)) * sqrt(t) * radius / renderSize;
    float w = 1.0 - t * 0.5;
    sum += texture(image, uv + o) * w; wsum += w;
  }
  color = sum / wsum;
})"},
    {"blend", R"(uniform sampler2D a, b;
uniform float mode, amount;
void main() {
  vec4 A = texture(a, uv), B = texture(b, uv);
  int m = int(mode + 0.5);
  float k = amount * B.a;
  vec3 rgb;
  float alpha = max(A.a, B.a * amount);
  if (m == 0) rgb = mix(A.rgb, B.rgb, k);
  else if (m == 1) rgb = A.rgb + B.rgb * k;
  else if (m == 2) rgb = mix(A.rgb, A.rgb * B.rgb, k);
  else if (m == 3) rgb = mix(A.rgb, 1.0 - (1.0 - A.rgb) * (1.0 - B.rgb), k);
  else if (m == 4) rgb = mix(A.rgb, abs(A.rgb - B.rgb), k);
  else { rgb = A.rgb; alpha = A.a * mix(1.0, B.a * max(B.r, max(B.g, B.b)), amount); }
  if (m != 5 && A.a <= 0.0) rgb = B.rgb;  // nothing underneath: just B
  color = vec4(clamp(rgb, 0.0, 1.0), alpha);
})"},
    {"color", R"(uniform sampler2D image;
uniform float brightness, contrast, saturation, hue;
void main() {
  vec4 c = texture(image, uv);
  vec3 rgb = c.rgb + brightness;
  rgb = (rgb - 0.5) * contrast + 0.5;
  rgb = mix(vec3(luma(rgb)), rgb, saturation);
  if (hue != 0.0) {  // rotate in YIQ
    const mat3 toYIQ = mat3(0.299, 0.596, 0.211, 0.587, -0.274, -0.523, 0.114, -0.322, 0.312);
    const mat3 toRGB = mat3(1.0, 1.0, 1.0, 0.956, -0.272, -1.106, 0.621, -0.647, 1.703);
    vec3 yiq = toYIQ * rgb;
    yiq.yz = rot(hue * TAU) * yiq.yz;
    rgb = toRGB * yiq;
  }
  color = vec4(clamp(rgb, 0.0, 1.0), c.a);
})"},
    {"kaleido", R"(uniform sampler2D image;
uniform float segments, rotate;
void main() {
  vec2 asp = vec2(aspect(), 1.0);
  vec2 p = (uv - 0.5) * asp;
  float n = max(2.0, floor(segments + 0.5));
  float seg = TAU / n;
  float a = atan(p.y, p.x) + rotate * TAU;
  a = mod(a, seg);
  a = abs(a - seg * 0.5);
  vec2 q = vec2(cos(a), sin(a)) * length(p);
  color = texture(image, clamp(q / asp + 0.5, 0.0, 1.0));
})"},
    {"displace", R"(uniform sampler2D image, map;
uniform float amount;
void main() {
  vec4 m = texture(map, uv);
  vec2 o = (m.rg - 0.5) * 2.0 * amount * m.a;
  color = texture(image, uv + o);
})"},
    {"threshold", R"(uniform sampler2D image;
uniform float level, softness;
void main() {
  vec4 c = texture(image, uv);
  float v = smoothstep(level - softness, level + softness + 1e-4, luma(c.rgb));
  color = vec4(vec3(v), c.a);
})"},
    {"image", R"(uniform sampler2D picture;
uniform vec2 pictureSize;
uniform float fit;
void main() {
  float ra = aspect(), ia = pictureSize.x / max(pictureSize.y, 1.0);
  vec2 s = vec2(1.0);  // share of the frame the picture covers
  int f = int(fit + 0.5);
  if (f == 0) { if (ia > ra) s.y = ra / ia; else s.x = ia / ra; }        // fit: letterbox
  else if (f == 1) { if (ia > ra) s.x = ia / ra; else s.y = ra / ia; }   // fill: crop
  vec2 q = (uv - 0.5) / s + 0.5;
  if (any(lessThan(q, vec2(0.0))) || any(greaterThan(q, vec2(1.0)))) color = vec4(0.0);
  else color = texture(picture, vec2(q.x, 1.0 - q.y));  // images are stored top row first
})"},
    {"depth", R"(uniform sampler2D image, map;
uniform float gamma;
void main() {
  float d = texture(map, vec2(uv.x, 1.0 - uv.y)).r;  // near = bright
  color = vec4(vec3(pow(clamp(d, 0.0, 1.0), gamma)), 1.0);
})"},
    {"segment", R"(uniform sampler2D image, map;
uniform float output, threshold, softness;
void main() {
  float m = texture(map, vec2(uv.x, 1.0 - uv.y)).r;
  float a = smoothstep(threshold - softness * 0.5, threshold + softness * 0.5 + 1e-4, m);
  if (output < 0.5) color = vec4(vec3(a), a);   // mask: white where the subject is, alpha too
  else { vec4 c = texture(image, uv); color = vec4(c.rgb, c.a * a); }  // cut out
})"},
    {"feedback", R"(uniform sampler2D image, previous;
uniform float decay, zoom, rotate;
void main() {
  vec2 asp = vec2(aspect(), 1.0);
  vec2 q = rot(-rotate * TAU) * ((uv - 0.5) * asp) / max(zoom, 1e-3) / asp + 0.5;
  vec4 p = vec4(0.0);
  if (all(greaterThanEqual(q, vec2(0.0))) && all(lessThanEqual(q, vec2(1.0)))) p = texture(previous, q) * decay;
  vec4 i = texture(image, uv);
  vec3 rgb = max(i.rgb * i.a, p.rgb);  // trails: the brighter of now and the fading past
  color = vec4(rgb, max(i.a, p.a));
})"},
};

struct Program {
  GLuint id = 0;
  std::vector<GLint> inputLoc;  // aligned with NodeDef::inputs
  GLint renderSize = -1, previous = -1, picture = -1, pictureSize = -1, map = -1;
  bool failed = false;
};
std::map<std::string, Program>& programs() {
  static std::map<std::string, Program> p;
  return p;
}

GLuint compile(GLenum stage, const std::string& src, std::string& err) {
  GLuint s = gl::glCreateShader(stage);
  const char* c = src.c_str();
  gl::glShaderSource(s, 1, &c, nullptr);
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

const Program* programFor(const NodeDef& def) {
  auto [it, fresh] = programs().try_emplace(def.type);
  Program& p = it->second;
  if (!fresh) return p.failed ? nullptr : &p;
  const char* body = nullptr;
  for (auto& s : kShaders) if (def.type == s.type) body = s.body;
  std::string err;
  if (body) {
    GLuint v = compile(GL_VERTEX_SHADER, kVS, err);
    GLuint f = v ? compile(GL_FRAGMENT_SHADER, std::string(kHeader) + body, err) : 0;
    if (v && f) {
      p.id = gl::glCreateProgram();
      gl::glAttachShader(p.id, v);
      gl::glAttachShader(p.id, f);
      gl::glLinkProgram(p.id);
      GLint ok = 0;
      gl::glGetProgramiv(p.id, GL_LINK_STATUS, &ok);
      if (!ok) {
        char log[2048] = {};
        gl::glGetProgramInfoLog(p.id, sizeof log, nullptr, log);
        err = log;
        gl::glDeleteProgram(p.id);
        p.id = 0;
      }
    }
    if (v) gl::glDeleteShader(v);
    if (f) gl::glDeleteShader(f);
  } else {
    err = "no shader";
  }
  if (!p.id) {
    p.failed = true;
    std::fprintf(stderr, "[graph] node '%s': %s\n", def.type.c_str(), err.c_str());
    return nullptr;
  }
  for (auto& in : def.inputs) p.inputLoc.push_back(gl::glGetUniformLocation(p.id, in.name.c_str()));
  p.renderSize = gl::glGetUniformLocation(p.id, "renderSize");
  p.previous = gl::glGetUniformLocation(p.id, "previous");
  p.picture = gl::glGetUniformLocation(p.id, "picture");
  p.pictureSize = gl::glGetUniformLocation(p.id, "pictureSize");
  p.map = gl::glGetUniformLocation(p.id, "map");
  return &p;
}

// 1×1 transparent texture for unconnected texture inputs.
GLuint gBlank = 0;
GLuint blankTexture() {
  GLuint& tex = gBlank;
  if (!tex) {
    const unsigned char px[4] = {0, 0, 0, 0};
    gl::glGenTextures(1, &tex);
    gl::glBindTexture(GL_TEXTURE_2D, tex);
    gl::glTexImage2D(GL_TEXTURE_2D, 0, static_cast<GLint>(GL_RGBA8), 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
    gl::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    gl::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  }
  return tex;
}

void makeTarget(GLuint& fbo, GLuint& tex, int w, int h) {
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
  gl::glClearColor(0, 0, 0, 0);
  gl::glViewport(0, 0, w, h);
  gl::glClear(GL_COLOR_BUFFER_BIT);
}

}  // namespace

struct GraphInstance::MlState {
  std::unique_ptr<ml::ModelRunner> runner;
  GLuint fbo = 0, tex = 0;  // input shrunk to the model's size
  int w = 0, h = 0;
  GLuint map = 0;           // latest result (R32F)
  int mapW = 0, mapH = 0;
  std::vector<unsigned char> pixels;
};

void destroyGraphPrograms() {
  for (auto& [t, p] : programs()) if (p.id) gl::glDeleteProgram(p.id);
  programs().clear();
  if (gBlank) gl::glDeleteTextures(1, &gBlank);
  gBlank = 0;
}

GraphInstance::GraphInstance() = default;

GraphInstance::~GraphInstance() {
  releaseTargets();
  releasePictures();
  releaseMl();
}

void GraphInstance::releaseMl() {
  for (auto& [id, s] : ml_) {
    if (s->fbo) gl::glDeleteFramebuffers(1, &s->fbo);
    if (s->tex) gl::glDeleteTextures(1, &s->tex);
    if (s->map) gl::glDeleteTextures(1, &s->map);
  }
  ml_.clear();
}

GLuint GraphInstance::mlMap(const core::graph::Node& n, GLuint input, GLuint vao) {
  auto& slot = ml_[n.id];
  if (!slot) slot = std::make_unique<MlState>();
  MlState& s = *slot;
  const auto kind = n.type == "depth" ? ml::ModelKind::Depth : ml::ModelKind::Segment;
  if (!s.runner) s.runner = std::make_unique<ml::ModelRunner>(kind);
  if (const std::string err = s.runner->error(); !err.empty()) nodeErrors_[n.id] = err;
  else nodeErrors_.erase(n.id);
  if (s.runner->ready() && input && !s.runner->busy()) {
    // Shrink the input to the model's size, read it back and queue it (only when the model is free).
    const int w = s.runner->inputWidth(), h = s.runner->inputHeight();
    if (s.w != w || s.h != h) {
      if (s.fbo) gl::glDeleteFramebuffers(1, &s.fbo);
      if (s.tex) gl::glDeleteTextures(1, &s.tex);
      makeTarget(s.fbo, s.tex, w, h);
      s.w = w;
      s.h = h;
    }
    const core::graph::NodeDef* copyDef = core::graph::findDef("output");
    if (const Program* copy = copyDef ? programFor(*copyDef) : nullptr) {
      gl::glBindFramebuffer(GL_FRAMEBUFFER, s.fbo);
      gl::glViewport(0, 0, w, h);
      gl::glUseProgram(copy->id);
      gl::glActiveTexture(GL_TEXTURE0);
      gl::glBindTexture(GL_TEXTURE_2D, input);
      gl::glUniform1i(copy->inputLoc[0], 0);
      gl::glBindVertexArray(vao);
      gl::glDrawArrays(GL_TRIANGLES, 0, 3);
      s.pixels.resize(static_cast<size_t>(w) * h * 4);
      gl::glPixelStorei(GL_PACK_ALIGNMENT, 1);
      gl::glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, s.pixels.data());
      // GL rows are bottom-up; the model wants the top row first.
      const size_t row = static_cast<size_t>(w) * 4;
      for (int y = 0; y < h / 2; ++y)
        std::swap_ranges(s.pixels.begin() + static_cast<std::ptrdiff_t>(y * row),
                         s.pixels.begin() + static_cast<std::ptrdiff_t>((y + 1) * row),
                         s.pixels.begin() + static_cast<std::ptrdiff_t>((h - 1 - y) * row));
      s.runner->submit(s.pixels.data(), w, h);
    }
  }
  ml::MapResult r;
  if (s.runner->poll(r)) {
    if (!s.map || s.mapW != r.width || s.mapH != r.height) {
      if (s.map) gl::glDeleteTextures(1, &s.map);
      gl::glGenTextures(1, &s.map);
      gl::glBindTexture(GL_TEXTURE_2D, s.map);
      gl::glTexImage2D(GL_TEXTURE_2D, 0, static_cast<GLint>(GL_R32F), r.width, r.height, 0, GL_RED, GL_FLOAT, nullptr);
      gl::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
      gl::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
      gl::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
      gl::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
      s.mapW = r.width;
      s.mapH = r.height;
    }
    gl::glBindTexture(GL_TEXTURE_2D, s.map);
    gl::glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    gl::glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, r.width, r.height, GL_RED, GL_FLOAT, r.values.data());
  }
  return s.map;
}

void GraphInstance::releasePictures() {
  for (auto& [id, p] : pictures_) if (p.tex) gl::glDeleteTextures(1, &p.tex);
  pictures_.clear();
}

bool GraphInstance::dependenciesChanged() const {
  std::error_code ec;
  for (auto& [id, p] : pictures_)
    if (!p.file.empty() && std::filesystem::last_write_time(p.file, ec) != p.mtime && !ec) return true;
  for (auto& [id, s] : subs_)
    if (s && s->changedOnDisk()) return true;
  return false;
}

void GraphInstance::reloadDependencies() {
  releasePictures();
  releaseMl();
  subs_.clear();
  nodeErrors_.clear();
}

std::string GraphInstance::nodeError(uint64_t node) const {
  auto it = nodeErrors_.find(node);
  return it == nodeErrors_.end() ? std::string() : it->second;
}

GLuint GraphInstance::picture(const core::graph::Node& n, int& w, int& h) {
  Picture& p = pictures_[n.id];
  const auto file = core::graph::resolveNodeFile(base_, n.file);
  if (file != p.file || (file.empty() && !nodeErrors_.count(n.id))) {
    if (p.tex) gl::glDeleteTextures(1, &p.tex);
    p = Picture{};
    p.file = file;
    nodeErrors_.erase(n.id);
    media::Image img;
    std::string err;
    std::error_code ec;
    if (file.empty()) {
      nodeErrors_[n.id] = "choose an image file";
    } else if (!media::loadImage(file, img, err)) {
      nodeErrors_[n.id] = err;
      p.mtime = std::filesystem::last_write_time(file, ec);
    } else {
      p.mtime = std::filesystem::last_write_time(file, ec);
      p.w = img.width;
      p.h = img.height;
      gl::glGenTextures(1, &p.tex);
      gl::glBindTexture(GL_TEXTURE_2D, p.tex);
      gl::glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
      gl::glTexImage2D(GL_TEXTURE_2D, 0, static_cast<GLint>(GL_RGBA8), p.w, p.h, 0, GL_RGBA, GL_UNSIGNED_BYTE, img.rgba.data());
      gl::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
      gl::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
      gl::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
      gl::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
  }
  w = p.w;
  h = p.h;
  return p.tex;
}

void GraphInstance::renderSubgraph(const core::graph::Node& n, const core::ModContext& mod, GLuint fbo, int w, int h, GLuint vao) {
  auto& sub = subs_[n.id];
  const auto file = core::graph::resolveNodeFile(base_, n.file);
  if (!sub || sub->path() != file) {
    sub.reset();
    nodeErrors_.erase(n.id);
    const bool loop = file == base_.lexically_normal() ||
                      std::find(ancestors_.begin(), ancestors_.end(), file) != ancestors_.end();
    if (file.empty()) nodeErrors_[n.id] = "choose a .pgraph file";
    else if (loop) nodeErrors_[n.id] = "a graph cannot contain itself";
    else if (ancestors_.size() >= 8) nodeErrors_[n.id] = "sub-graphs are nested too deeply";
    else {
      sub = std::make_unique<GraphInstance>();
      sub->ancestors_ = ancestors_;
      sub->ancestors_.push_back(base_.lexically_normal());
      std::string err;
      if (!sub->load(file, err)) nodeErrors_[n.id] = err;
    }
  }
  if (!sub || !sub->ready()) return;
  // Slots p1..p6 carry the inner graph's params in file order; unset ones use the inner default.
  const auto params = core::graph::exposedParams(sub->graph());
  std::map<std::string, float> vals;
  for (size_t k = 0; k < params.size() && k < static_cast<size_t>(core::graph::kSubgraphSlots); ++k) {
    const std::string port = core::graph::subgraphPort(static_cast<int>(k));
    float v = params[k].def;
    if (graph_.linkInto(n.id, port) || n.values.count(port)) v = values_.inputValue(graph_, n, port);
    vals[params[k].name] = v;
  }
  GLuint input = 0;
  if (const auto* l = graph_.linkInto(n.id, "image"))
    if (auto it = produced_.find(l->fromNode); it != produced_.end()) input = it->second;
  sub->render(mod, [&](const std::string& name, float& v) {
    auto it = vals.find(name);
    if (it == vals.end()) return false;
    v = it->second;
    return true;
  }, input, fbo, w, h, vao);
}

void GraphInstance::releaseTargets() {
  for (auto& [id, t] : targets_)
    for (int i = 0; i < 2; ++i) {
      if (t.fbo[i]) gl::glDeleteFramebuffers(1, &t.fbo[i]);
      if (t.tex[i]) gl::glDeleteTextures(1, &t.tex[i]);
    }
  targets_.clear();
  produced_.clear();
}

bool GraphInstance::set(const core::graph::Graph& g, std::string& error) {
  auto order = core::graph::evaluationOrder(g, error);
  if (order.empty()) return false;
  // Keep targets of nodes that still exist (feedback history survives edits).
  for (auto it = targets_.begin(); it != targets_.end();) {
    if (!g.node(it->first)) {
      for (int i = 0; i < 2; ++i) {
        if (it->second.fbo[i]) gl::glDeleteFramebuffers(1, &it->second.fbo[i]);
        if (it->second.tex[i]) gl::glDeleteTextures(1, &it->second.tex[i]);
      }
      it = targets_.erase(it);
    } else {
      ++it;
    }
  }
  for (auto it = subs_.begin(); it != subs_.end();) it = g.node(it->first) ? std::next(it) : subs_.erase(it);
  for (auto it = ml_.begin(); it != ml_.end();) {
    const auto* n = g.node(it->first);
    if (n && (n->type == "depth" || n->type == "segment")) { ++it; continue; }
    if (it->second->fbo) gl::glDeleteFramebuffers(1, &it->second->fbo);
    if (it->second->tex) gl::glDeleteTextures(1, &it->second->tex);
    if (it->second->map) gl::glDeleteTextures(1, &it->second->map);
    it = ml_.erase(it);
  }
  for (auto it = pictures_.begin(); it != pictures_.end();) {
    if (g.node(it->first)) { ++it; continue; }
    if (it->second.tex) gl::glDeleteTextures(1, &it->second.tex);
    it = pictures_.erase(it);
  }
  graph_ = g;
  order_ = std::move(order);
  produced_.clear();
  return true;
}

bool GraphInstance::load(const std::filesystem::path& file, std::string& error) {
  core::graph::Graph g;
  std::error_code ec;
  const auto mt = std::filesystem::last_write_time(file, ec);
  reloadDependencies();
  base_ = file;
  if (!core::graph::loadGraph(file, g, error)) { mtime_ = mt; path_ = file; return false; }
  if (!set(g, error)) { mtime_ = mt; path_ = file; return false; }
  path_ = file;
  mtime_ = mt;
  return true;
}

bool GraphInstance::changedOnDisk() const {
  if (!path_.empty()) {
    std::error_code ec;
    const auto mt = std::filesystem::last_write_time(path_, ec);
    if (!ec && mt != mtime_) return true;
  }
  return dependenciesChanged();
}

GLuint GraphInstance::nodeTexture(uint64_t node) const {
  auto it = produced_.find(node);
  return it == produced_.end() ? 0 : it->second;
}

void GraphInstance::render(const core::ModContext& mod, const core::graph::ValueEvaluator::ParamLookup& params, GLuint input,
                           GLuint outFbo, int w, int h, GLuint vao) {
  if (order_.empty()) return;
  if (w != w_ || h != h_) { releaseTargets(); w_ = w; h_ = h; }
  values_.evaluate(graph_, order_, mod, params);
  const GLuint blank = blankTexture();
  gl::glBindVertexArray(vao);
  for (uint64_t id : order_) {
    const core::graph::Node* n = graph_.node(id);
    const NodeDef* def = n ? core::graph::findDef(n->type) : nullptr;
    if (!def || !def->gpu) continue;
    if (n->type == "input") { produced_[id] = input ? input : blank; continue; }
    if (n->type == "subgraph") {
      Target& st = targets_[id];
      if (!st.fbo[0]) makeTarget(st.fbo[0], st.tex[0], w, h);
      gl::glBindFramebuffer(GL_FRAMEBUFFER, st.fbo[0]);
      gl::glViewport(0, 0, w, h);
      gl::glClearColor(0, 0, 0, 0);
      gl::glClear(GL_COLOR_BUFFER_BIT);
      renderSubgraph(*n, mod, st.fbo[0], w, h, vao);
      gl::glBindVertexArray(vao);
      produced_[id] = st.tex[0];
      continue;
    }
    // ML nodes: update the map first (it renders into its own small target).
    GLuint mlTex = 0;
    if (n->type == "depth" || n->type == "segment") {
      GLuint in = 0;
      if (const auto* l = graph_.linkInto(id, "image"))
        if (auto it = produced_.find(l->fromNode); it != produced_.end()) in = it->second;
      mlTex = mlMap(*n, in, vao);
    }
    const Program* prog = programFor(*def);
    const bool isOut = n->type == "output";
    const bool isFeedback = n->type == "feedback";
    GLuint fbo = outFbo;
    Target* t = nullptr;
    if (!isOut) {
      t = &targets_[id];
      const int slots = isFeedback ? 2 : 1;
      for (int i = 0; i < slots; ++i) if (!t->fbo[i]) makeTarget(t->fbo[i], t->tex[i], w, h);
      if (isFeedback) t->current ^= 1;
      fbo = t->fbo[t->current];
    }
    gl::glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    gl::glViewport(0, 0, w, h);
    if (!prog) {
      gl::glClearColor(0, 0, 0, 0);
      gl::glClear(GL_COLOR_BUFFER_BIT);
      if (t) produced_[id] = t->tex[t->current];
      continue;
    }
    gl::glUseProgram(prog->id);
    gl::glUniform2f(prog->renderSize, static_cast<float>(w), static_cast<float>(h));
    int unit = 0;
    for (size_t i = 0; i < def->inputs.size(); ++i) {
      const auto& port = def->inputs[i];
      const GLint loc = prog->inputLoc[i];
      if (port.type == PortType::Texture) {
        GLuint tex = blank;
        if (const auto* l = graph_.linkInto(id, port.name))
          if (auto it = produced_.find(l->fromNode); it != produced_.end() && it->second) tex = it->second;
        // A node feeding a Feedback node may not have rendered yet this frame: produced_ still holds its last image.
        gl::glActiveTexture(GL_TEXTURE0 + unit);
        gl::glBindTexture(GL_TEXTURE_2D, tex);
        gl::glUniform1i(loc, unit);
        ++unit;
      } else {
        gl::glUniform1f(loc, values_.inputValue(graph_, *n, port.name));
      }
    }
    if (isFeedback) {
      gl::glActiveTexture(GL_TEXTURE0 + unit);
      gl::glBindTexture(GL_TEXTURE_2D, t->tex[t->current ^ 1]);
      gl::glUniform1i(prog->previous, unit);
    }
    if (n->type == "depth" || n->type == "segment") {
      gl::glActiveTexture(GL_TEXTURE0 + unit);
      gl::glBindTexture(GL_TEXTURE_2D, mlTex ? mlTex : blank);
      gl::glUniform1i(prog->map, unit);
      ++unit;
    }
    if (n->type == "image") {
      int pw = 0, ph = 0;
      const GLuint pic = picture(*n, pw, ph);
      gl::glActiveTexture(GL_TEXTURE0 + unit);
      gl::glBindTexture(GL_TEXTURE_2D, pic ? pic : blank);
      gl::glUniform1i(prog->picture, unit);
      gl::glUniform2f(prog->pictureSize, static_cast<float>(std::max(pw, 1)), static_cast<float>(std::max(ph, 1)));
    }
    gl::glDrawArrays(GL_TRIANGLES, 0, 3);
    gl::glActiveTexture(GL_TEXTURE0);
    if (t) produced_[id] = t->tex[t->current];
  }
}

}  // namespace palantir::render
