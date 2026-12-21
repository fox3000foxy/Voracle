#pragma once
// Small audio buffering helpers for the desktop live path.
//
// AudioQueue: contiguous append/pop buffer with amortized compaction.
// AudioResampler: libsamplerate wrapper. Single-threaded (audio worker
// only); desktop-local — libsamplerate is a desktop-only dependency.
#include <samplerate.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <memory>
#include <stdexcept>
#include <vector>

class AudioResampler {
 using Ptr=std::unique_ptr<SRC_STATE,decltype(&src_delete)>;
 Ptr state{nullptr,src_delete};
 double ratio;
public:
 explicit AudioResampler(double r):ratio(r){int e=0;state.reset(src_new(SRC_SINC_FASTEST,1,&e));if(!state)throw std::runtime_error(src_strerror(e));}
 void reset(){src_reset(state.get());}
 void push(const float* x,size_t n,std::vector<float>& out){
  std::array<float,4096> buf;SRC_DATA d{};d.data_in=const_cast<float*>(x);d.input_frames=n;d.data_out=buf.data();d.output_frames=buf.size();d.src_ratio=ratio;
  int e=src_process(state.get(),&d);if(e||d.input_frames_used!=long(n))throw std::runtime_error("Resampler failure");
  out.insert(out.end(),buf.begin(),buf.begin()+d.output_frames_gen);
 }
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
