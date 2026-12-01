#include "audio/audio_input.h"

#include <algorithm>
#include <mutex>

#include "miniaudio.h"

namespace palantir::audio {

struct AudioInput::Impl {
  ma_device device{};
  bool open = false;
  std::string name;
  float rate = 48000.f;
  mutable std::mutex m;
  std::vector<float> ring = std::vector<float>(16384, 0.f);
  size_t write = 0;  // next write index
  uint64_t total = 0;  // samples written since start

  static void callback(ma_device* dev, void*, const void* input, ma_uint32 frames) {
    auto* self = static_cast<Impl*>(dev->pUserData);
    const auto* in = static_cast<const float*>(input);
    if (!in) return;
    std::lock_guard lk(self->m);
    for (ma_uint32 i = 0; i < frames; ++i) {
      self->ring[self->write] = in[i];
      self->write = (self->write + 1) % self->ring.size();
    }
    self->total += frames;
  }
};

AudioInput::AudioInput() : impl_(std::make_unique<Impl>()) {}
AudioInput::~AudioInput() { stop(); }

bool AudioInput::start(std::string& error) {
  stop();
  ma_device_config cfg = ma_device_config_init(ma_device_type_capture);
  cfg.capture.format = ma_format_f32;
  cfg.capture.channels = 1;
  cfg.sampleRate = 48000;
  cfg.dataCallback = &Impl::callback;
  cfg.pUserData = impl_.get();
  if (ma_device_init(nullptr, &cfg, &impl_->device) != MA_SUCCESS) { error = "no audio input device could be opened"; return false; }
  if (ma_device_start(&impl_->device) != MA_SUCCESS) {
    ma_device_uninit(&impl_->device);
    error = "audio input device failed to start";
    return false;
  }
  impl_->open = true;
  impl_->rate = static_cast<float>(impl_->device.sampleRate);
  char name[256] = {};
  if (ma_device_get_name(&impl_->device, ma_device_type_capture, name, sizeof name, nullptr) == MA_SUCCESS)
    impl_->name = name;
  else
    impl_->name = "Default input";
  return true;
}

void AudioInput::stop() {
  if (!impl_ || !impl_->open) return;
  ma_device_uninit(&impl_->device);
  impl_->open = false;
}

bool AudioInput::running() const { return impl_->open; }
const std::string& AudioInput::deviceName() const { return impl_->name; }
float AudioInput::sampleRate() const { return impl_->rate; }

void AudioInput::latest(size_t count, std::vector<float>& out) const {
  std::lock_guard lk(impl_->m);
  const size_t n = std::min(count, impl_->ring.size());
  out.resize(n);
  size_t start = (impl_->write + impl_->ring.size() - n) % impl_->ring.size();
  for (size_t i = 0; i < n; ++i) out[i] = impl_->ring[(start + i) % impl_->ring.size()];
}

void AudioInput::readNew(std::vector<float>& out) {
  std::lock_guard lk(impl_->m);
  const uint64_t avail = impl_->total - readTotal_;
  const size_t n = static_cast<size_t>(std::min<uint64_t>(avail, impl_->ring.size()));
  const size_t start = (impl_->write + impl_->ring.size() - n) % impl_->ring.size();
  for (size_t i = 0; i < n; ++i) out.push_back(impl_->ring[(start + i) % impl_->ring.size()]);
  readTotal_ = impl_->total;
}

}  // namespace palantir::audio
