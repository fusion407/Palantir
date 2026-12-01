#include "ml/model_runner.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <mutex>
#include <thread>

#if PALANTIR_HAS_ML
#include <onnxruntime_cxx_api.h>
#ifdef _WIN32
#include <dml_provider_factory.h>
#endif
#endif

namespace palantir::ml {
namespace {
std::filesystem::path gModelDir;
std::mutex gDirMutex;
}  // namespace

bool available() { return PALANTIR_HAS_ML != 0; }

void setModelDir(const std::filesystem::path& dir) {
  std::lock_guard lk(gDirMutex);
  gModelDir = dir;
}

std::filesystem::path modelFile(ModelKind kind) {
  std::lock_guard lk(gDirMutex);
  return gModelDir / (kind == ModelKind::Depth ? "midas-small.onnx" : "u2netp.onnx");
}

struct ModelRunner::Impl {
  mutable std::mutex m;
  std::condition_variable cv;
  std::thread worker;
  bool stop = false, loaded = false, busy = false;
  std::string error, device;
  int inW = 0, inH = 0;
  // Pending input (latest wins) and latest output.
  std::vector<unsigned char> pending;
  int pendingW = 0, pendingH = 0;
  bool hasPending = false;
  uint64_t submitted = 0, pendingFrame = 0;
  MapResult result;
  bool hasResult = false;
};

#if PALANTIR_HAS_ML
namespace {

Ort::Env& env() {
  static Ort::Env e(ORT_LOGGING_LEVEL_WARNING, "palantir");
  return e;
}

// ImageNet mean / std, which both models were trained with.
constexpr float kMean[3] = {0.485f, 0.456f, 0.406f};
constexpr float kStd[3] = {0.229f, 0.224f, 0.225f};

void preprocess(ModelKind kind, const unsigned char* rgba, int w, int h, std::vector<float>& chw) {
  const size_t plane = static_cast<size_t>(w) * h;
  chw.resize(plane * 3);
  float scale = 1.f / 255.f;
  if (kind == ModelKind::Segment) {  // U^2-Net divides by the image maximum first
    unsigned char mx = 1;
    for (size_t i = 0; i < plane; ++i) mx = std::max({mx, rgba[i * 4], rgba[i * 4 + 1], rgba[i * 4 + 2]});
    scale = 1.f / mx;
  }
  for (size_t i = 0; i < plane; ++i)
    for (int c = 0; c < 3; ++c) chw[c * plane + i] = (rgba[i * 4 + c] * scale - kMean[c]) / kStd[c];
}

void normalize(std::vector<float>& v) {
  if (v.empty()) return;
  const auto [lo, hi] = std::minmax_element(v.begin(), v.end());
  const float a = *lo, range = *hi - *lo;
  for (float& x : v) x = range > 1e-12f ? (x - a) / range : 0.f;
}

}  // namespace
#endif

ModelRunner::ModelRunner(ModelKind kind) : kind_(kind), impl_(std::make_unique<Impl>()) {
#if PALANTIR_HAS_ML
  impl_->worker = std::thread([this] {
    Impl& s = *impl_;
    const auto file = modelFile(kind_);
    std::unique_ptr<Ort::Session> session;
    std::string inName, outName;
    auto makeSession = [&](bool gpu) {
      Ort::SessionOptions opts;
      opts.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
      opts.SetIntraOpNumThreads(std::max(1u, std::thread::hardware_concurrency() / 2));
#ifdef _WIN32
      if (gpu) {
        opts.DisableMemPattern();
        opts.SetExecutionMode(ExecutionMode::ORT_SEQUENTIAL);
        Ort::ThrowOnError(OrtSessionOptionsAppendExecutionProvider_DML(opts, 0));
      }
#else
      (void)gpu;
#endif
      return std::make_unique<Ort::Session>(env(), file.c_str(), opts);
    };
    std::string err;
    std::error_code ec;
    if (!std::filesystem::exists(file, ec)) {
      err = "model file missing: " + file.filename().string() + " (run tools/fetch-ml.ps1)";
    } else {
      const char* forceCpu = std::getenv("PALANTIR_ML_CPU");
      std::string device;
      if (!forceCpu || !*forceCpu) {
        try {
          session = makeSession(true);
          device = "DirectML";
        } catch (const std::exception&) {
          session.reset();  // no usable DirectML: fall back to the CPU
        }
      }
      if (!session) {
        try {
          session = makeSession(false);
          device = "CPU";
        } catch (const std::exception& e) {
          err = e.what();
        }
      }
      if (session) {
        Ort::AllocatorWithDefaultOptions alloc;
        inName = session->GetInputNameAllocated(0, alloc).get();
        outName = session->GetOutputNameAllocated(0, alloc).get();
        const auto shape = session->GetInputTypeInfo(0).GetTensorTypeAndShapeInfo().GetShape();
        const int def = kind_ == ModelKind::Depth ? 256 : 320;
        std::lock_guard lk(s.m);
        s.inH = shape.size() == 4 && shape[2] > 0 ? static_cast<int>(shape[2]) : def;
        s.inW = shape.size() == 4 && shape[3] > 0 ? static_cast<int>(shape[3]) : def;
        s.device = device;
      }
    }
    {
      std::lock_guard lk(s.m);
      s.error = err;
      s.loaded = true;
    }
    s.cv.notify_all();

    std::vector<unsigned char> frame;
    std::vector<float> input;
    for (;;) {
      int w = 0, h = 0;
      uint64_t id = 0;
      {
        std::unique_lock lk(s.m);
        s.cv.wait(lk, [&] { return s.stop || s.hasPending; });
        if (s.stop) return;
        frame.swap(s.pending);
        w = s.pendingW;
        h = s.pendingH;
        id = s.pendingFrame;
        s.hasPending = false;
        s.busy = true;
      }
      MapResult r;
      if (session && w == s.inW && h == s.inH) {
        const auto t0 = std::chrono::steady_clock::now();
        preprocess(kind_, frame.data(), w, h, input);
        const int64_t dims[4] = {1, 3, h, w};
        auto mem = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
        Ort::Value in = Ort::Value::CreateTensor<float>(mem, input.data(), input.size(), dims, 4);
        const char* inNames[] = {inName.c_str()};
        const char* outNames[] = {outName.c_str()};
        try {
          auto outs = session->Run(Ort::RunOptions{nullptr}, inNames, &in, 1, outNames, 1);
          const auto info = outs[0].GetTensorTypeAndShapeInfo();
          const auto oshape = info.GetShape();
          const float* data = outs[0].GetTensorData<float>();
          r.height = static_cast<int>(oshape[oshape.size() - 2]);
          r.width = static_cast<int>(oshape[oshape.size() - 1]);
          r.values.assign(data, data + static_cast<size_t>(r.width) * r.height);
          normalize(r.values);
          r.frame = id;
          r.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        } catch (const std::exception& e) {
          std::lock_guard lk(s.m);
          s.error = e.what();
        }
      }
      {
        std::lock_guard lk(s.m);
        if (!r.values.empty()) { s.result = std::move(r); s.hasResult = true; }
        s.busy = false;
      }
      s.cv.notify_all();
    }
  });
#else
  impl_->loaded = true;
  impl_->error = "built without ONNX Runtime (run tools/fetch-ml.ps1, then re-run CMake)";
#endif
}

ModelRunner::~ModelRunner() {
  {
    std::lock_guard lk(impl_->m);
    impl_->stop = true;
  }
  impl_->cv.notify_all();
  if (impl_->worker.joinable()) impl_->worker.join();
}

int ModelRunner::inputWidth() const { std::lock_guard lk(impl_->m); return impl_->inW; }
int ModelRunner::inputHeight() const { std::lock_guard lk(impl_->m); return impl_->inH; }
bool ModelRunner::ready() const { std::lock_guard lk(impl_->m); return impl_->loaded && impl_->inW > 0; }
std::string ModelRunner::error() const { std::lock_guard lk(impl_->m); return impl_->error; }
std::string ModelRunner::device() const { std::lock_guard lk(impl_->m); return impl_->device; }

void ModelRunner::submit(const unsigned char* rgba, int width, int height) {
  {
    std::lock_guard lk(impl_->m);
    impl_->pending.assign(rgba, rgba + static_cast<size_t>(width) * height * 4);
    impl_->pendingW = width;
    impl_->pendingH = height;
    impl_->pendingFrame = ++impl_->submitted;
    impl_->hasPending = true;
  }
  impl_->cv.notify_all();
}

bool ModelRunner::busy() const {
  std::lock_guard lk(impl_->m);
  return impl_->hasPending || impl_->busy;
}

bool ModelRunner::poll(MapResult& out) {
  std::lock_guard lk(impl_->m);
  if (!impl_->hasResult) return false;
  out = std::move(impl_->result);
  impl_->hasResult = false;
  return true;
}

bool ModelRunner::waitIdle(double timeoutSeconds) {
  std::unique_lock lk(impl_->m);
  return impl_->cv.wait_for(lk, std::chrono::duration<double>(timeoutSeconds),
                            [&] { return impl_->loaded && !impl_->hasPending && !impl_->busy; });
}

}  // namespace palantir::ml
