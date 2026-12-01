#include "render/frame_timer.h"

#include <algorithm>

namespace palantir::render {

const char* FrameTimer::stageName(Stage s) {
  switch (s) {
    case Clips: return "clips";
    case LayerEffects: return "layer effects";
    case Blend: return "blend";
    case CompEffects: return "comp effects";
    case Outputs: return "outputs";
    case Ui: return "ui";
    case Present: return "present";
    default: return "?";
  }
}

FrameTimer::~FrameTimer() = default;  // queries are freed by destroy() while GL is alive

void FrameTimer::destroy() {
  for (auto& s : slots_) {
    if (!s.pool.empty()) gl::glDeleteQueries(static_cast<GLsizei>(s.pool.size()), s.pool.data());
    s = Slot{};
  }
}

void FrameTimer::beginFrame() {
  const auto now = Clock::now();
  if (lastFrame_ != Clock::time_point{}) frameSum_ += std::chrono::duration<double, std::milli>(now - lastFrame_).count();
  lastFrame_ = now;
  cur_ = (cur_ + 1) % kRing;
  Slot& s = slots_[cur_];
  if (s.pending) collect(s);  // four frames old: almost always ready
  s.marks.clear();
  s.used = 0;
  s.pending = true;
  ++framesCpu_;
  if (now - windowStart_ >= std::chrono::seconds(1)) publish();
}

void FrameTimer::begin(Stage st, bool gpu) {
  cpuOpen_[st] = Clock::now();
  if (cur_ < 0 || !gpu) return;
  Slot& s = slots_[cur_];
  if (s.used == s.pool.size()) {
    const size_t grow = std::max<size_t>(16, s.pool.size());
    s.pool.resize(s.pool.size() + grow);
    gl::glGenQueries(static_cast<GLsizei>(grow), s.pool.data() + s.pool.size() - grow);
  }
  const GLuint q = s.pool[s.used++];
  gl::glQueryCounter(q, GL_TIMESTAMP);
  s.marks.push_back({st, true, q});
}

void FrameTimer::end(Stage st, bool gpu) {
  cpuSum_[st] += std::chrono::duration<double, std::milli>(Clock::now() - cpuOpen_[st]).count();
  if (cur_ < 0 || !gpu) return;
  Slot& s = slots_[cur_];
  if (s.used == s.pool.size()) {
    const size_t grow = std::max<size_t>(16, s.pool.size());
    s.pool.resize(s.pool.size() + grow);
    gl::glGenQueries(static_cast<GLsizei>(grow), s.pool.data() + s.pool.size() - grow);
  }
  const GLuint q = s.pool[s.used++];
  gl::glQueryCounter(q, GL_TIMESTAMP);
  s.marks.push_back({st, false, q});
}

void FrameTimer::collect(Slot& s) {
  s.pending = false;
  if (s.marks.empty()) return;
  GLint ready = 0;
  gl::glGetQueryObjectiv(s.marks.back().query, GL_QUERY_RESULT_AVAILABLE, &ready);
  if (!ready) return;  // never wait: drop this frame's GPU numbers instead
  GLuint64 open[kStages] = {};
  for (const auto& m : s.marks) {
    GLuint64 t = 0;
    gl::glGetQueryObjectui64v(m.query, GL_QUERY_RESULT, &t);
    if (m.begin) open[m.stage] = t;
    else if (open[m.stage] && t >= open[m.stage]) gpuSum_[m.stage] += static_cast<double>(t - open[m.stage]) / 1e6;
  }
  ++framesGpu_;
  gpuSeen_ = true;
}

void FrameTimer::publish() {
  for (int i = 0; i < kStages; ++i) {
    report_[i].name = stageName(static_cast<Stage>(i));
    report_[i].cpuMs = framesCpu_ ? cpuSum_[i] / framesCpu_ : 0;
    report_[i].gpuMs = framesGpu_ ? gpuSum_[i] / framesGpu_ : 0;
    cpuSum_[i] = gpuSum_[i] = 0;
  }
  frameMs_ = framesCpu_ > 1 ? frameSum_ / (framesCpu_ - 1) : 0;
  frameSum_ = 0;
  framesCpu_ = framesGpu_ = 0;
  windowStart_ = Clock::now();
}

}  // namespace palantir::render
