// Image models (ONNX Runtime) on a worker thread: depth estimation and
// foreground segmentation for the graph's Depth and Segment nodes.
//
// submit() hands over the newest frame (RGBA8, model-sized) and never waits;
// a frame not yet started is replaced by a newer one. poll() returns the most
// recent result (a single-channel 0..1 map) once per new result. Rendering
// therefore never stalls: the map lags the image by the inference time.
#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace palantir::ml {

enum class ModelKind { Depth, Segment };

// False when the app was built without ONNX Runtime (see tools/fetch-ml.ps1).
bool available();
// Where model files are looked for (set at startup: <exe>/models).
void setModelDir(const std::filesystem::path& dir);
std::filesystem::path modelFile(ModelKind kind);  // midas-small.onnx / u2netp.onnx

struct MapResult {
  int width = 0, height = 0;
  std::vector<float> values;  // row-major, top row first, 0..1
  uint64_t frame = 0;         // submit() counter of the frame it came from
  double seconds = 0;         // inference time
};

class ModelRunner {
 public:
  explicit ModelRunner(ModelKind kind);
  ~ModelRunner();
  ModelRunner(const ModelRunner&) = delete;
  ModelRunner& operator=(const ModelRunner&) = delete;

  ModelKind kind() const { return kind_; }
  // Input size the model wants (valid once ready()).
  int inputWidth() const;
  int inputHeight() const;
  // Loading happens on the worker thread; these report how it went.
  bool ready() const;
  std::string error() const;
  std::string device() const;  // "DirectML" or "CPU"

  // `rgba` is inputWidth()×inputHeight(), top row first.
  void submit(const unsigned char* rgba, int width, int height);
  bool poll(MapResult& out);
  bool busy() const;  // a frame is queued or running
  // Blocks until the current queue is processed (tests).
  bool waitIdle(double timeoutSeconds);

 private:
  struct Impl;
  ModelKind kind_;
  std::unique_ptr<Impl> impl_;
};

}  // namespace palantir::ml
