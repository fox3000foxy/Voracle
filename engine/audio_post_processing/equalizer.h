#pragma once
#include "biquad.h"
#include <array>
#include <cstddef>

namespace voracle::audio {
class Equalizer {
 public:
  static constexpr std::size_t kMaxBands = 8;
  bool configure_band(std::size_t band, double sr, const FilterSettings& settings) noexcept;
  void enable_band(std::size_t band, bool enabled) noexcept;
  void set_gain_db(double db) noexcept;
  void set_bypass(bool bypass) noexcept { bypass_=bypass; }
  void reset() noexcept;
  void process_in_place(float* samples, std::size_t frames) noexcept;
 private:
  std::array<Biquad,kMaxBands> bands_{};
  std::array<bool,kMaxBands> enabled_{};
  float gain_{1.0f};
  bool bypass_{true};
};
}
