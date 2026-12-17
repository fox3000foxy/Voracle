#pragma once
#include <cstddef>
#include <array>

namespace voracle::audio {
// Stateful 48 -> 24 kHz mono downsampler, low-pass windowed sinc FIR.
// configure() and reset() run outside the callback. process() is allocation-free.
// Every two input samples yield exactly one output sample; caller provides
// capacity >= (input_frames + 1)/2. A fixed filter delay is introduced.
class Downsampler48To24 {
 public:
  static constexpr std::size_t kTaps = 63;
  static constexpr int input_rate = 48000;
  static constexpr int output_rate = 24000;
  Downsampler48To24() noexcept;
  void reset() noexcept;
  std::size_t process(const float* input, std::size_t input_frames,
                      float* output, std::size_t output_capacity) noexcept;
  // 31 input samples = 0.646 ms group delay, before decimation.
  static constexpr std::size_t delay_input_samples() noexcept { return (kTaps-1)/2; }
 private:
  std::array<double,kTaps> taps_{};
  std::array<float,kTaps> history_{};
  std::size_t position_{0};
  std::size_t phase_{0};
};
}
