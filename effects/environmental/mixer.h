#pragma once
#include <cstddef>

namespace voracle::audio {
// Real-time summation of mono voice and ambience, independent linear gains.
// Both input streams must already match the output sample rate.
// configure gain before callback; bypass semantics are explicit.
class Mixer {
 public:
  void set_voice_gain_db(float db) noexcept;
  void set_ambience_gain_db(float db) noexcept;
  void set_ambience_enabled(bool enabled) noexcept { ambience_enabled_=enabled; }
  void set_bypass(bool bypass) noexcept { bypass_=bypass; }
  // Output may alias voice, but not ambience.
  // Saturation is hard clamped to [-1, 1]; a limiter can be added later.
  void mix(const float* voice, const float* ambience, float* output,
           std::size_t frames) const noexcept;
 private:
  float voice_gain_{1.f};
  float ambience_gain_{1.f};
  bool ambience_enabled_{false};
  bool bypass_{true};
};
}
