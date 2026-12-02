#include "audio/analyzer.h"

#include <algorithm>
#include <cmath>

namespace palantir::audio {
namespace {
constexpr double kPi = 3.14159265358979323846;
// Band edges in Hz for Bass, Low-mid, Mid, High.
constexpr float kEdges[5] = {20.f, 150.f, 500.f, 2000.f, 8000.f};
}  // namespace

void fft(std::vector<std::complex<float>>& a) {
  const size_t n = a.size();
  for (size_t i = 1, j = 0; i < n; ++i) {
    size_t bit = n >> 1;
    for (; j & bit; bit >>= 1) j ^= bit;
    j ^= bit;
    if (i < j) std::swap(a[i], a[j]);
  }
  for (size_t len = 2; len <= n; len <<= 1) {
    const double ang = -2 * kPi / static_cast<double>(len);
    const std::complex<float> wl(static_cast<float>(std::cos(ang)), static_cast<float>(std::sin(ang)));
    for (size_t i = 0; i < n; i += len) {
      std::complex<float> w(1.f, 0.f);
      for (size_t k = 0; k < len / 2; ++k) {
        const auto u = a[i + k], v = a[i + k + len / 2] * w;
        a[i + k] = u + v;
        a[i + k + len / 2] = u - v;
        w *= wl;
      }
    }
  }
}

BandAnalyzer::BandAnalyzer() : window_(kFftSize), buf_(kFftSize) {
  for (size_t i = 0; i < kFftSize; ++i)
    window_[i] = static_cast<float>(0.5 - 0.5 * std::cos(2 * kPi * static_cast<double>(i) / (kFftSize - 1)));
}

float BandAnalyzer::toLevel(float amplitude) const {
  const float db = 20.f * std::log10(std::max(amplitude, 1e-9f));
  return std::clamp((db - floorDb) / -floorDb, 0.f, 1.f);
}

void BandAnalyzer::process(const float* samples, size_t count, float sampleRate, double dt) {
  std::array<float, core::kAudioBands> target{};
  std::array<float, kSpectrumBars> spec{};
  if (samples && count > 0 && sampleRate > 0) {
    const size_t n = std::min(count, kFftSize);
    const float* src = samples + (count - n);
    double sumSq = 0;
    for (size_t i = 0; i < kFftSize; ++i) {
      const float s = i < kFftSize - n ? 0.f : src[i - (kFftSize - n)];
      sumSq += double(s) * s;
      buf_[i] = {s * window_[i], 0.f};
    }
    fft(buf_);
    // A full-scale sine peaks at N/4 with a Hann window, so this maps it to amplitude 1.
    const float norm = 4.f / static_cast<float>(kFftSize);
    const float binHz = sampleRate / static_cast<float>(kFftSize);
    for (int b = 0; b < 4; ++b) {
      const size_t lo = std::max<size_t>(1, static_cast<size_t>(kEdges[b] / binHz));
      const size_t hi = std::min<size_t>(kFftSize / 2, static_cast<size_t>(kEdges[b + 1] / binHz) + 1);
      float peak = 0;
      for (size_t k = lo; k < hi; ++k) peak = std::max(peak, std::abs(buf_[k]) * norm);
      target[static_cast<size_t>(b)] = toLevel(peak);
    }
    const float rms = static_cast<float>(std::sqrt(sumSq / kFftSize));
    target[static_cast<size_t>(core::AudioBand::Level)] = toLevel(rms * 1.41421356f);  // sine RMS → peak

    for (size_t k = 0; k < bins_.size(); ++k) bins_[k] = toLevel(std::abs(buf_[k]) * norm);
    // Log-spaced display bars from 30 Hz to Nyquist.
    const float fMin = 30.f, fMax = sampleRate * 0.5f;
    for (size_t i = 0; i < kSpectrumBars; ++i) {
      const float f0 = fMin * std::pow(fMax / fMin, float(i) / kSpectrumBars);
      const float f1 = fMin * std::pow(fMax / fMin, float(i + 1) / kSpectrumBars);
      const size_t lo = std::max<size_t>(1, static_cast<size_t>(f0 / binHz));
      const size_t hi = std::max(lo + 1, std::min<size_t>(kFftSize / 2, static_cast<size_t>(f1 / binHz)));
      float peak = 0;
      for (size_t k = lo; k < hi; ++k) peak = std::max(peak, std::abs(buf_[k]) * norm);
      spec[i] = toLevel(peak);
    }
  } else {
    std::fill(bins_.begin(), bins_.end(), 0.f);  // no input: silence
  }
  // Fast attack, exponential release.
  const float fall = releaseSeconds > 0 ? static_cast<float>(std::exp(-dt / releaseSeconds)) : 0.f;
  for (size_t i = 0; i < bands_.size(); ++i) bands_[i] = std::max(target[i], bands_[i] * fall);
  for (size_t i = 0; i < spectrum_.size(); ++i) spectrum_[i] = std::max(spec[i], spectrum_[i] * fall);
}

}  // namespace palantir::audio
