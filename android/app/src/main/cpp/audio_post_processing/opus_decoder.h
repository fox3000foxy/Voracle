#pragma once
#include <cstddef>
#include <cstdint>
struct OggOpusFile;
namespace voracle::audio {
class OpusDecoder {
 public:
  OpusDecoder() = default;
  ~OpusDecoder();
  OpusDecoder(const OpusDecoder&) = delete;
  OpusDecoder& operator=(const OpusDecoder&) = delete;
  bool open(const char* path) noexcept;
  void close() noexcept;
  int read(float* mono, int frames) noexcept;
  bool seek(std::int64_t frame) noexcept;
  std::int64_t length() const noexcept;
  static constexpr int sample_rate = 48000;
 private:
  OggOpusFile* file_ = nullptr;
};
}
