#pragma once
#include "spsc_audio_ring.h"
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>

namespace voracle::audio {
// Decode into the ring on one worker thread; callback only reads PCM samples.
// This object is controlled by one non-audio thread. start/stop/set_source
// may block and must not overlap pull(); pull() never blocks. Its destructor must not run in callback.
// Ring capacity in frames at 24 kHz. Defaults to 250ms.
class AmbienceStream {
 public:
  static constexpr std::size_t kDefaultCapacity=6000;
  explicit AmbienceStream(std::size_t capacity_frames=kDefaultCapacity);
  ~AmbienceStream();
  AmbienceStream(const AmbienceStream&)=delete;
  AmbienceStream& operator=(const AmbienceStream&)=delete;
  bool start(const std::string& path, bool loop=true);
  void stop();
  bool set_source(const std::string& path, bool loop=true);
  // Nonblocking. Silences on underflow and smooths transitions across gaps.
  void pull(float* output,std::size_t frames) noexcept;
  std::size_t buffered_frames() const noexcept {return ring_.available();}
  std::uint64_t underflow_frames() const noexcept {return underflows_.load(std::memory_order_relaxed);}
  bool ended() const noexcept {return ended_.load(std::memory_order_acquire);}
 private:
  void worker(std::string path,bool loop) noexcept;
  SpscAudioRing ring_;
  std::thread worker_;
  std::atomic<bool> stop_requested_{false};
  std::atomic<bool> ended_{true};
  std::atomic<std::uint64_t> underflows_{0};
  float last_output_{0};
  float fade_gain_{0};
};
}
