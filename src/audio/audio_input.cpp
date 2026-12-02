#include "audio/audio_input.h"

#include <algorithm>
#include <atomic>
#include <mutex>

#include "miniaudio.h"

namespace palantir::audio {

struct AudioInput::Impl {
  ma_device device{};
  bool open = false;
  std::string name;
  float rate = 48000.f;
  mutable std::mutex m;
  std::vector<float> ring = std::vector<float>(16384, 0.f);    // all channels mixed
  std::vector<float> stream = std::vector<float>(16384, 0.f);  // the stream channel (e.g. LTC)
  std::vector<float> stereo = std::vector<float>(2 * 16384, 0.f);  // channels 1 and 2, interleaved
  size_t write = 0;  // next write index (both rings)
  int channels = 0;
  std::atomic<int> streamChannel{-1};
  uint64_t total = 0;  // samples written since start

  static void callback(ma_device* dev, void*, const void* input, ma_uint32 frames) {
    auto* self = static_cast<Impl*>(dev->pUserData);
    const auto* in = static_cast<const float*>(input);
    if (!in) return;
    const int ch = std::max(1, self->channels);
    const int pick = self->streamChannel.load();
    std::lock_guard lk(self->m);
    for (ma_uint32 i = 0; i < frames; ++i) {
      const float* f = in + static_cast<size_t>(i) * ch;
      float mix = 0.f;
      for (int c = 0; c < ch; ++c) mix += f[c];
      mix /= static_cast<float>(ch);
      self->ring[self->write] = mix;
      self->stream[self->write] = pick >= 0 && pick < ch ? f[pick] : mix;
      self->stereo[2 * self->write] = f[0];
      self->stereo[2 * self->write + 1] = ch >= 2 ? f[1] : f[0];
      self->write = (self->write + 1) % self->ring.size();
    }
    self->total += frames;
  }
};

AudioInput::AudioInput() : impl_(std::make_unique<Impl>()) {}
AudioInput::~AudioInput() { stop(); }

std::vector<std::string> AudioInput::devices() {
  std::vector<std::string> names;
  ma_context ctx;
  if (ma_context_init(nullptr, 0, nullptr, &ctx) != MA_SUCCESS) return names;
  ma_device_info *capture = nullptr, *playback = nullptr;
  ma_uint32 count = 0, playCount = 0;
  if (ma_context_get_devices(&ctx, &playback, &playCount, &capture, &count) == MA_SUCCESS) {
    for (ma_uint32 i = 0; i < count; ++i) names.emplace_back(capture[i].name);
    if (ctx.backend == ma_backend_wasapi)  // loopback is a WASAPI feature
      for (ma_uint32 i = 0; i < playCount; ++i) names.emplace_back(std::string(playback[i].name) + kLoopbackSuffix);
  }
  ma_context_uninit(&ctx);
  return names;
}

bool AudioInput::start(std::string& error, int device) {
  stop();
  ma_device_id id{};
  bool haveId = false, loopback = false;
  std::string chosen;
  if (device >= 0) {
    ma_context ctx;
    if (ma_context_init(nullptr, 0, nullptr, &ctx) == MA_SUCCESS) {
      ma_device_info *capture = nullptr, *playback = nullptr;
      ma_uint32 count = 0, playCount = 0;
      if (ma_context_get_devices(&ctx, &playback, &playCount, &capture, &count) == MA_SUCCESS) {
        if (device < static_cast<int>(count)) {
          id = capture[device].id;
          chosen = capture[device].name;
          haveId = true;
        } else if (ctx.backend == ma_backend_wasapi && device < static_cast<int>(count + playCount)) {
          id = playback[device - static_cast<int>(count)].id;
          chosen = std::string(playback[device - static_cast<int>(count)].name) + kLoopbackSuffix;
          haveId = loopback = true;
        }
      }
      ma_context_uninit(&ctx);
    }
    if (!haveId) { error = "audio input " + std::to_string(device + 1) + " is not available"; return false; }
  }
  ma_device_config cfg = ma_device_config_init(loopback ? ma_device_type_loopback : ma_device_type_capture);
  if (haveId) cfg.capture.pDeviceID = &id;
  cfg.capture.format = ma_format_f32;
  cfg.capture.channels = 0;  // the device's own channel count, so one channel can carry LTC
  cfg.sampleRate = 48000;
  cfg.dataCallback = &Impl::callback;
  cfg.pUserData = impl_.get();
  if (ma_device_init(nullptr, &cfg, &impl_->device) != MA_SUCCESS) { error = "no audio input device could be opened"; return false; }
  if (ma_device_start(&impl_->device) != MA_SUCCESS) {
    ma_device_uninit(&impl_->device);
    error = "audio input device failed to start";
    return false;
  }
  impl_->channels = static_cast<int>(impl_->device.capture.channels);
  impl_->open = true;
  impl_->rate = static_cast<float>(impl_->device.sampleRate);
  char name[256] = {};
  if (!chosen.empty())
    impl_->name = chosen;
  else if (ma_device_get_name(&impl_->device, ma_device_type_capture, name, sizeof name, nullptr) == MA_SUCCESS)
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
int AudioInput::channels() const { return impl_->open ? impl_->channels : 0; }
void AudioInput::setStreamChannel(int channel) { impl_->streamChannel.store(channel); }

void AudioInput::latest(size_t count, std::vector<float>& out) const {
  std::lock_guard lk(impl_->m);
  const size_t n = std::min(count, impl_->ring.size());
  out.resize(n);
  size_t start = (impl_->write + impl_->ring.size() - n) % impl_->ring.size();
  for (size_t i = 0; i < n; ++i) out[i] = impl_->ring[(start + i) % impl_->ring.size()];
}

uint64_t AudioInput::totalSamples() const {
  std::lock_guard lk(impl_->m);
  return impl_->total;
}

void AudioInput::readMixSince(uint64_t& cursor, std::vector<float>& out) const {
  std::lock_guard lk(impl_->m);
  const size_t cap = impl_->ring.size();
  uint64_t avail = impl_->total - std::min(cursor, impl_->total);
  if (avail > cap) {  // overrun: keep time continuous with silence
    out.insert(out.end(), static_cast<size_t>(avail - cap), 0.f);
    avail = cap;
  }
  const size_t n = static_cast<size_t>(avail);
  const size_t start = (impl_->write + cap - n) % cap;
  for (size_t i = 0; i < n; ++i) out.push_back(impl_->ring[(start + i) % cap]);
  cursor = impl_->total;
}

void AudioInput::readStereoSince(uint64_t& cursor, std::vector<float>& out) const {
  std::lock_guard lk(impl_->m);
  const size_t cap = impl_->ring.size();
  uint64_t avail = impl_->total - std::min(cursor, impl_->total);
  if (avail > cap) {  // overrun: keep time continuous with silence
    out.insert(out.end(), static_cast<size_t>(avail - cap) * 2, 0.f);
    avail = cap;
  }
  const size_t n = static_cast<size_t>(avail);
  const size_t start = (impl_->write + cap - n) % cap;
  for (size_t i = 0; i < n; ++i) {
    const size_t k = (start + i) % cap;
    out.push_back(impl_->stereo[2 * k]);
    out.push_back(impl_->stereo[2 * k + 1]);
  }
  cursor = impl_->total;
}

void AudioInput::latestStereo(size_t frames, std::vector<float>& out) const {
  std::lock_guard lk(impl_->m);
  const size_t cap = impl_->ring.size();
  const size_t n = std::min(frames, cap);
  out.resize(n * 2);
  const size_t start = (impl_->write + cap - n) % cap;
  for (size_t i = 0; i < n; ++i) {
    const size_t k = (start + i) % cap;
    out[2 * i] = impl_->stereo[2 * k];
    out[2 * i + 1] = impl_->stereo[2 * k + 1];
  }
}

void AudioInput::readNew(std::vector<float>& out) {
  std::lock_guard lk(impl_->m);
  const uint64_t avail = impl_->total - readTotal_;
  const size_t n = static_cast<size_t>(std::min<uint64_t>(avail, impl_->ring.size()));
  const size_t start = (impl_->write + impl_->ring.size() - n) % impl_->ring.size();
  for (size_t i = 0; i < n; ++i) out.push_back(impl_->stream[(start + i) % impl_->stream.size()]);
  readTotal_ = impl_->total;
}

}  // namespace palantir::audio
