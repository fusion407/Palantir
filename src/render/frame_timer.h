// Per-stage frame timing: CPU time (steady clock) and GPU time (GL timestamp
// queries, read back a few frames later so measuring never stalls the GPU).
// Stages may be entered several times a frame (e.g. once per layer); times add up.
#pragma once

#include <array>
#include <chrono>
#include <vector>

#include "render/gl.h"

namespace palantir::render {

class FrameTimer {
 public:
  enum Stage : int { Clips, LayerEffects, Blend, CompEffects, Outputs, Ui, Present, kStages };
  static const char* stageName(Stage s);

  ~FrameTimer();
  void destroy();  // GL queries; call with the context current

  void beginFrame();
  // gpu = false: CPU time only (e.g. work in another GL context, whose queries are separate).
  void begin(Stage s, bool gpu = true);
  void end(Stage s, bool gpu = true);

  struct Row {
    const char* name;
    double cpuMs = 0, gpuMs = 0;  // average per frame over the last report window
  };
  // Averages over roughly the last second (refreshed once a second).
  const std::array<Row, kStages>& report() const { return report_; }
  double frameMs() const { return frameMs_; }  // average wall time between frames
  bool gpuTimingAvailable() const { return gpuSeen_; }

 private:
  using Clock = std::chrono::steady_clock;
  struct Mark {
    Stage stage;
    bool begin;
    GLuint query;
  };
  struct Slot {
    std::vector<GLuint> pool;  // queries owned by this frame slot
    std::vector<Mark> marks;
    size_t used = 0;
    bool pending = false;
  };
  static constexpr int kRing = 4;
  void collect(Slot& s);  // GPU results of a past frame, if ready
  void publish();

  Slot slots_[kRing];
  int cur_ = -1;
  Clock::time_point cpuOpen_[kStages];
  double cpuSum_[kStages] = {}, gpuSum_[kStages] = {};
  int framesCpu_ = 0, framesGpu_ = 0;
  Clock::time_point windowStart_ = Clock::now(), lastFrame_{};
  double frameSum_ = 0;
  std::array<Row, kStages> report_{};
  double frameMs_ = 0;
  bool gpuSeen_ = false;
};

}  // namespace palantir::render
