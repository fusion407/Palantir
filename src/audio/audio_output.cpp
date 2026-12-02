#include "audio/audio_output.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <map>
#include <mutex>

#include <miniaudio.h>

namespace palantir::audio {

struct AudioOutput::Impl {
  ma_device device{};
  bool open = false;
  std::string name;
  std::mutex m;
  struct State {
    std::shared_ptr<const media::PcmTrack> pcm;
    double pos = 0;          // seconds
    double speed = 1;
    double correction = 0;   // small rate change that pulls us back to the render thread's playhead
    float gain = 0, target = 0;
    bool alive = true;
  };
  std::map<uint64_t, State> voices;
  float master = 1.f;
  float peak = 0.f;

  static void callback(ma_device* d, void* out, const void*, ma_uint32 frames) {
    static_cast<AudioOutput*>(d->pUserData)->mix(static_cast<float*>(out), frames);
  }
};

AudioOutput::AudioOutput() : impl_(std::make_unique<Impl>()) {}
AudioOutput::~AudioOutput() { stop(); }

std::vector<std::string> AudioOutput::devices() {
  std::vector<std::string> names;
  ma_context ctx;
  if (ma_context_init(nullptr, 0, nullptr, &ctx) != MA_SUCCESS) return names;
  ma_device_info* playback = nullptr;
  ma_uint32 count = 0;
  if (ma_context_get_devices(&ctx, &playback, &count, nullptr, nullptr) == MA_SUCCESS)
    for (ma_uint32 i = 0; i < count; ++i) names.emplace_back(playback[i].name);
  ma_context_uninit(&ctx);
  return names;
}

bool AudioOutput::start(std::string& error, int device) {
  stop();
  ma_device_id id{};
  bool haveId = false;
  std::string chosen;
  if (device >= 0) {
    ma_context ctx;
    if (ma_context_init(nullptr, 0, nullptr, &ctx) == MA_SUCCESS) {
      ma_device_info* playback = nullptr;
      ma_uint32 count = 0;
      if (ma_context_get_devices(&ctx, &playback, &count, nullptr, nullptr) == MA_SUCCESS && device < static_cast<int>(count)) {
        id = playback[device].id;
        chosen = playback[device].name;
        haveId = true;
      }
      ma_context_uninit(&ctx);
    }
    if (!haveId) { error = "sound output " + std::to_string(device + 1) + " is not available"; return false; }
  }
  ma_device_config cfg = ma_device_config_init(ma_device_type_playback);
  if (haveId) cfg.playback.pDeviceID = &id;
  cfg.playback.format = ma_format_f32;
  cfg.playback.channels = 2;
  cfg.sampleRate = kRate;
  cfg.dataCallback = &Impl::callback;
  cfg.pUserData = this;
  if (ma_device_init(nullptr, &cfg, &impl_->device) != MA_SUCCESS) { error = "no sound output device could be opened"; return false; }
  if (ma_device_start(&impl_->device) != MA_SUCCESS) {
    ma_device_uninit(&impl_->device);
    error = "the sound output failed to start";
    return false;
  }
  impl_->open = true;
  char name[256] = {};
  if (!chosen.empty()) impl_->name = chosen;
  else if (ma_device_get_name(&impl_->device, ma_device_type_playback, name, sizeof name, nullptr) == MA_SUCCESS)
    impl_->name = std::string(name) + " (default)";
  else
    impl_->name = "Default output";
  return true;
}

void AudioOutput::stop() {
  if (!impl_ || !impl_->open) return;
  ma_device_uninit(&impl_->device);
  impl_->open = false;
}

bool AudioOutput::running() const { return impl_->open; }
const std::string& AudioOutput::deviceName() const { return impl_->name; }

void AudioOutput::setMasterGain(float g) {
  std::lock_guard lk(impl_->m);
  impl_->master = std::clamp(g, 0.f, 1.f);
}

void AudioOutput::setVoices(const std::vector<Voice>& voices) {
  std::lock_guard lk(impl_->m);
  for (auto& [k, s] : impl_->voices) s.alive = false;
  for (const Voice& v : voices) {
    if (!v.pcm || v.pcm->samples.empty()) continue;
    auto [it, inserted] = impl_->voices.try_emplace(v.key);
    Impl::State& s = it->second;
    if (inserted || s.pcm != v.pcm) {
      s.pcm = v.pcm;
      s.pos = v.position;
      s.gain = 0;  // fades in over a few ms: no click
    } else {
      const double diff = v.position - s.pos;
      if (std::abs(diff) > 0.15) {  // a jump (loop, cue): restart from there
        s.pos = v.position;
        s.gain = 0;
        s.correction = 0;
      } else {
        s.correction = std::clamp(diff * 0.5, -0.02, 0.02);  // drift: catch up gently
      }
    }
    s.speed = v.speed;
    s.target = v.speed > 0 ? std::clamp(v.gain, 0.f, 1.f) : 0.f;
    s.alive = true;
  }
  for (auto& [k, s] : impl_->voices)
    if (!s.alive) s.target = 0;
}

float AudioOutput::takePeak() {
  std::lock_guard lk(impl_->m);
  const float p = impl_->peak;
  impl_->peak = 0;
  return p;
}

void AudioOutput::mix(float* out, uint32_t frames) {
  std::memset(out, 0, sizeof(float) * frames * 2);
  std::lock_guard lk(impl_->m);
  constexpr float kRamp = 1.f / 480.f;  // 10 ms from silent to full
  for (auto it = impl_->voices.begin(); it != impl_->voices.end();) {
    Impl::State& s = it->second;
    const media::PcmTrack& p = *s.pcm;
    const size_t total = p.samples.size() / static_cast<size_t>(p.channels);
    const double rate = std::max(0.0, s.speed) * (1.0 + s.correction);
    const double step = rate * p.rate / kRate;  // source frames per output frame
    double src = s.pos * p.rate;
    for (uint32_t f = 0; f < frames; ++f, src += step) {
      s.gain += std::clamp(s.target - s.gain, -kRamp, kRamp);
      if (src < 0 || s.gain <= 0.f) continue;
      const size_t i = static_cast<size_t>(src);
      if (i + 1 >= total) continue;  // past the end: silent
      const float frac = static_cast<float>(src - static_cast<double>(i));
      auto at = [&](size_t frame, int ch) {
        return p.samples[frame * static_cast<size_t>(p.channels) + static_cast<size_t>(std::min(ch, p.channels - 1))] / 32768.f;
      };
      for (int ch = 0; ch < 2; ++ch) {
        const float v = at(i, ch) + (at(i + 1, ch) - at(i, ch)) * frac;
        out[f * 2 + static_cast<uint32_t>(ch)] += v * s.gain;
      }
    }
    s.pos += frames * rate / kRate;
    if (!s.alive && s.gain <= 0.f) it = impl_->voices.erase(it);
    else ++it;
  }
  float peak = impl_->peak;  // before the master volume, so a muted output still shows what plays
  for (uint32_t i = 0; i < frames * 2; ++i) {
    peak = std::max(peak, std::abs(out[i]));
    out[i] = std::clamp(out[i] * impl_->master, -1.f, 1.f);
  }
  impl_->peak = peak;
}

}  // namespace palantir::audio
