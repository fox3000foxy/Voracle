#pragma once
// Small audio buffering helpers for the desktop live path.
//
// AudioQueue: contiguous append/pop buffer with amortized compaction.
// AudioResampler: streaming resampler. Two implementations behind one
// API (push/reset/ratio), selected at compile time:
//   * libsamplerate SRC_SINC_FASTEST (default, unchanged behavior);
//   * r8brain CDSPResampler (VORACLE_R8BRAIN): measured 4-12x less CPU
//     and deeper stopband than libsamplerate at +3ms/stage latency
//     (min-phase, transition 20%, attenuation 100 dB; see
//     phase2-report.md Addendum 6). Only the fixed internal stages
//     (48k->16k down, 24k->48k up, breath 48k->16k) use it by default;
//     device-rate conversions keep libsamplerate (arbitrary ratios
//     are where r8brain's filter design is least characterized).
// Single-threaded (audio worker only) in both cases.
#include <algorithm>
#include <array>
#include <cstddef>
#include <memory>
#include <stdexcept>
#include <vector>

#if defined(VORACLE_R8BRAIN)
#include "CDSPResampler.h"
#endif
#include <samplerate.h>

class AudioResampler {
#if defined(VORACLE_R8BRAIN_FIXED)
 // Fixed-ratio internal stages use r8brain (measured configurations);
 // arbitrary device-rate conversions use libsamplerate, exactly as
 // before. Both engines live behind the same push/reset API.
 std::unique_ptr<r8b::CDSPResampler> resampler_;
 using SrcPtr=std::unique_ptr<SRC_STATE,decltype(&src_delete)>;
 SrcPtr src_{nullptr,src_delete};
 double ratio_=1.0;
 std::vector<double> chunk_;
public:
 AudioResampler():chunk_(4096){}
 AudioResampler(int rateIn,int rateOut):chunk_(4096){
  resampler_=std::make_unique<r8b::CDSPResampler>(rateIn,rateOut,4096,20.0,100.0,r8b::fprMinPhase);
 }
 static AudioResampler down48to16(){return AudioResampler(48000,16000);}
 static AudioResampler up24to48(){return AudioResampler(24000,48000);}
 static AudioResampler deviceRate(double ratio){
  AudioResampler r;
  r.ratio_=ratio;
  int e=0;
  r.src_.reset(src_new(SRC_SINC_FASTEST,1,&e));
  if(!r.src_)throw std::runtime_error(src_strerror(e));
  return r;
 }
 void reset(){
  if(resampler_)resampler_->clear();
  if(src_)src_reset(src_.get());
 }
 void push(const float* x,size_t n,std::vector<float>& out){
  if(resampler_){
   std::size_t off=0;
   while(off<n){
    const std::size_t m=std::min<std::size_t>(4096,n-off);
    for(std::size_t i=0;i<m;++i)chunk_[i]=x[off+i];
    double* op=nullptr;
    const int produced=resampler_->process(chunk_.data(),int(m),op);
    for(int i=0;i<produced;++i)out.push_back(float(op[i]));
    off+=m;
   }
   return;
  }
  std::array<float,4096> buf;SRC_DATA d{};d.data_in=const_cast<float*>(x);d.input_frames=n;d.data_out=buf.data();d.output_frames=buf.size();d.src_ratio=ratio_;
  int e=src_process(src_.get(),&d);if(e||d.input_frames_used!=long(n))throw std::runtime_error("Resampler failure");
  out.insert(out.end(),buf.begin(),buf.begin()+d.output_frames_gen);
 }
 int latencySamples() const {return resampler_?resampler_->getInLenBeforeOutStart(0):0;}
#else
 using Ptr=std::unique_ptr<SRC_STATE,decltype(&src_delete)>;
 Ptr state{nullptr,src_delete};
 double ratio;
public:
 explicit AudioResampler(double r):ratio(r){int e=0;state.reset(src_new(SRC_SINC_FASTEST,1,&e));if(!state)throw std::runtime_error(src_strerror(e));}
 // Fixed-stage factories keeping identical ratios when r8brain is off.
 static AudioResampler down48to16(){return AudioResampler(1.0/3);}
 static AudioResampler up24to48(){return AudioResampler(2.0);}
 static AudioResampler deviceRate(double ratio){return AudioResampler(ratio);}
 void reset(){src_reset(state.get());}
 void push(const float* x,size_t n,std::vector<float>& out){
  std::array<float,4096> buf;SRC_DATA d{};d.data_in=const_cast<float*>(x);d.input_frames=n;d.data_out=buf.data();d.output_frames=buf.size();d.src_ratio=ratio;
  int e=src_process(state.get(),&d);if(e||d.input_frames_used!=long(n))throw std::runtime_error("Resampler failure");
  out.insert(out.end(),buf.begin(),buf.begin()+d.output_frames_gen);
 }
#endif
};

// Contiguous append buffer with amortized compaction; no per-frame front erase.
class AudioQueue {
 std::vector<float> data;
 size_t head=0;
public:
 explicit AudioQueue(size_t capacity){data.reserve(capacity);}
 size_t size() const{return data.size()-head;}
 void clear(){data.clear();head=0;}
 std::vector<float>& appendBuffer(){
  if(head && (head>=data.size()/2 || data.size()==data.capacity())){
   data.erase(data.begin(),data.begin()+head);head=0;
  }
  return data;
 }
 void pop(float* out,size_t n){
  if(n>size())throw std::runtime_error("Audio queue underflow");
  std::copy_n(data.data()+head,n,out);head+=n;
  if(head==data.size())clear();
 }
};
