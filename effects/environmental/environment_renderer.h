#pragma once
#include "ambience_stream.h"
#include "mixer.h"
#include <cstddef>
#include <string>

namespace voracle::audio {
// Single-consumer, control-thread-created renderer at 24 kHz mono.
// Calls into the Opus decoder only via its background-thread SPSC ring.
// Changing configuration requires creating another instance off the audio path.
class EnvironmentRenderer {
 public:
  EnvironmentRenderer(float voice_gain_db,float ambience_gain_db,float lowpass_hz,int sample_rate_hz);
  ~EnvironmentRenderer() = default;
  EnvironmentRenderer(const EnvironmentRenderer&)=delete;
  EnvironmentRenderer& operator=(const EnvironmentRenderer&)=delete;
  void adjust(float ambience, float voice_db, float intensity, float hp, float lp) noexcept;
  bool start(const std::string& opus_file);
  void render(float* voice_inout,std::size_t frames) noexcept;
  std::size_t buffered_frames() const noexcept {return stream_.buffered_frames();}
  std::uint64_t underflows() const noexcept {return stream_.underflow_frames();}
 private:
  AmbienceStream stream_;
  float base_voice_{1}, base_ambient_{1}, base_lp_{0};
  float vg_{1}, ag_{1}, wet_{1}, target_vg_{1}, target_ag_{1}, target_wet_{1};
  float hp_memory_{0}, hp_pole_{0}, hp_wet_{0}, target_hp_wet_{0}, lp_wet_{0}, target_lp_wet_{0}, target_pole_{0}, target_hp_pole_{0};
  float filter_memory_voice_{0.f};
  float filter_memory_ambience_{0.f};
  float pole_{0.f};
  bool filtering_{false};
  int sample_rate_{24000};
  double read_step_{1.};
  double read_phase_{0.};
  float previous_{0.f};
  float following_{0.f};
  bool primed_{false};
  float smooth_{0.f};  // 25 ms smoothing coefficient for this sample rate
  // Persistent 48->24 interpolation source buffer: pulls are destructive
  // ring reads, so unconsumed samples carry over between chunks.
  static constexpr std::size_t kSourceBuf=258;
  float source_[kSourceBuf]{};
  std::size_t source_len_{0}, source_pos_{0};
};
}
