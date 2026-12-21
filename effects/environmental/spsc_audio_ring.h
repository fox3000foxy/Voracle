#pragma once
#include <atomic>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace voracle::audio {
// Single producer and single consumer only. Allocate during construction,
// never from the audio thread. No locking and no OS calls in read/write.
class SpscAudioRing {
 public:
  explicit SpscAudioRing(std::size_t capacity_frames)
      : buffer_(std::max<std::size_t>(capacity_frames, 1)) {}
  // Only when producer and consumer are stopped.
  void clear_quiescent() noexcept { read_.store(0,std::memory_order_relaxed); write_.store(0,std::memory_order_relaxed); }
  std::size_t capacity() const noexcept { return buffer_.size(); }
  std::size_t available() const noexcept {
    // Read the consumed cursor first; avoids a stale-write/new-read
    // observation when used for monitoring from another thread on ARM.
    const auto r=read_.load(std::memory_order_acquire);
    const auto w=write_.load(std::memory_order_acquire);
    return w>=r?std::min(capacity(),static_cast<std::size_t>(w-r)):0;
  }
  std::size_t free_space() const noexcept { return capacity()-available(); }
  std::size_t write(const float* src,std::size_t n) noexcept {
    if(!src)return 0;
    const auto w=write_.load(std::memory_order_relaxed);
    const auto r=read_.load(std::memory_order_acquire);
    n=std::min(n,capacity()-static_cast<std::size_t>(w-r));
    const auto start=static_cast<std::size_t>(w%capacity());
    const auto first=std::min(n,capacity()-start);
    std::copy_n(src,first,buffer_.data()+start);
    std::copy_n(src+first,n-first,buffer_.data());
    write_.store(w+n,std::memory_order_release);
    return n;
  }
  std::size_t read(float* dst,std::size_t n) noexcept {
    if(!dst)return 0;
    const auto r=read_.load(std::memory_order_relaxed);
    const auto w=write_.load(std::memory_order_acquire);
    n=std::min(n,static_cast<std::size_t>(w-r));
    const auto start=static_cast<std::size_t>(r%capacity());
    const auto first=std::min(n,capacity()-start);
    std::copy_n(buffer_.data()+start,first,dst);
    std::copy_n(buffer_.data(),n-first,dst+first);
    read_.store(r+n,std::memory_order_release);
    return n;
  }
 private:
  std::vector<float> buffer_;
  alignas(64) std::atomic<std::uint64_t> read_{0};
  alignas(64) std::atomic<std::uint64_t> write_{0};
};
}
