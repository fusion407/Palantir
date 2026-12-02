// Audio analysis: windowed FFT → per-band levels (0..1) with fast attack and
// smooth release, plus a coarse spectrum for display. GL-free and testable.
#pragma once

#include <array>
#include <complex>
#include <cstddef>
#include <vector>

#include "core/param.h"

namespace palantir::audio {

class BandAnalyzer {
 public:
  static constexpr size_t kFftSize = 2048;
  static constexpr size_t kSpectrumBars = 48;

  BandAnalyzer();
  // `samples` = most recent mono samples (any count; the last kFftSize are used).
  // `dt` = seconds since the previous call (drives release smoothing).
  void process(const float* samples, size_t count, float sampleRate, double dt);

  const std::array<float, core::kAudioBands>& bands() const { return bands_; }
  const std::array<float, kSpectrumBars>& spectrum() const { return spectrum_; }
  // The full spectrum of the last process(): kFftSize / 2 linear bins (0 Hz .. Nyquist),
  // each a 0..1 level on the same dB scale as the bands. Unsmoothed.
  const std::vector<float>& bins() const { return bins_; }

  float releaseSeconds = 0.18f;  // time constant of the fall-off
  float floorDb = -60.f;         // level that maps to 0

 private:
  float toLevel(float amplitude) const;

  std::vector<float> window_;
  std::vector<std::complex<float>> buf_;
  std::array<float, core::kAudioBands> bands_{};
  std::array<float, kSpectrumBars> spectrum_{};
  std::vector<float> bins_ = std::vector<float>(kFftSize / 2, 0.f);
};

// In-place iterative radix-2 FFT; size must be a power of two.
void fft(std::vector<std::complex<float>>& a);

}  // namespace palantir::audio
