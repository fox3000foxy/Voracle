#include "ambience_stream.h"
#include "opus_decoder.h"
#include "resampler.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <thread>

namespace voracle::audio {
AmbienceStream::AmbienceStream(std::size_t capacity):ring_(std::max<std::size_t>(capacity,512)){}
AmbienceStream::~AmbienceStream(){stop();}
bool AmbienceStream::start(const std::string& path,bool loop){
  if(path.empty())return false;
  stop();
  ring_.clear_quiescent();
  stop_requested_.store(false,std::memory_order_release);
  ended_.store(false,std::memory_order_release);
  underflows_.store(0,std::memory_order_relaxed);
  fade_gain_=0;last_output_=0;
  worker_=std::thread(&AmbienceStream::worker,this,path,loop);
  return true; // Asynchronous open: errors are reported by ended().
}
void AmbienceStream::stop(){
  stop_requested_.store(true,std::memory_order_release);
  if(worker_.joinable())worker_.join();
  ended_.store(true,std::memory_order_release);
}
bool AmbienceStream::set_source(const std::string& path,bool loop){return start(path,loop);}
void AmbienceStream::worker(std::string path,bool loop) noexcept {
  OpusDecoder decoder;
  if(!decoder.open(path.c_str())||decoder.length()<=0){
    ended_.store(true,std::memory_order_release);
    return;
  }
  Downsampler48To24 resampler;
  constexpr std::size_t kSourceBlock=1024;
  float input[kSourceBlock];float output[kSourceBlock/2];
  while(!stop_requested_.load(std::memory_order_acquire)){
    if(ring_.free_space()<kSourceBlock/2){
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
      continue;
    }
    const int n=decoder.read(input,static_cast<int>(kSourceBlock));
    if(n==0){
      if(!loop||!decoder.seek(0))break;
      // Preserve the FIR history and phase across the seamless prepared loop.
      // Resetting here introduces an artificial transient at every restart.
      continue;
    }
    if(n<0)break;
    const std::size_t made=resampler.process(input,static_cast<std::size_t>(n),output,kSourceBlock/2);
    if(ring_.write(output,made)!=made)break; // worker is only writer
  }
  ended_.store(true,std::memory_order_release);
}
void AmbienceStream::pull(float* output,std::size_t frames) noexcept {
  if(!output||!frames)return;
  const std::size_t got=ring_.read(output,frames);
  if(got<frames){
    underflows_.fetch_add(frames-got,std::memory_order_relaxed);
    std::fill(output+got,output+frames,0.0f);
  }
  // 5 ms fades to smooth startup and recovery from underrun; continuously
  // near transparent in steady state. No allocation, no I/O, no mutex.
  constexpr float kStep=1.f/120.f;
  for(std::size_t i=0;i<frames;++i){
    if(i<got)fade_gain_=std::min(1.f,fade_gain_+kStep);
    else fade_gain_=std::max(0.f,fade_gain_-kStep);
    output[i]*=fade_gain_;
  }
  last_output_=output[frames-1];
}
}
