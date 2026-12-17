#pragma once
#include <cstddef>

namespace voracle::audio {
enum class FilterType { LowPass, HighPass, LowShelf, HighShelf, BandPass, Peak, Notch };
struct FilterSettings {
  FilterType type{FilterType::LowPass};
  double frequency_hz{1000.0};
  double q{0.7071067811865476};
  double gain_db{0.0};
};

// State is kept across calls; configure off the audio callback thread.
class Biquad {
 public:
  bool configure(double sample_rate, const FilterSettings& settings) noexcept;
  void reset() noexcept { z1_ = z2_ = 0.0; }
  float process(float sample) noexcept;
  void process_in_place(float* data, std::size_t frames) noexcept;
 private:
  double b0_{1.0}, b1_{0.0}, b2_{0.0}, a1_{0.0}, a2_{0.0};
  double z1_{0.0}, z2_{0.0};
};
}
