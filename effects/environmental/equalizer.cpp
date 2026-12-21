#include "equalizer.h"
#include <algorithm>
#include <cmath>
namespace voracle::audio {
bool Equalizer::configure_band(std::size_t i,double sr,const FilterSettings& s) noexcept {
  if(i>=kMaxBands) return false;
  if(!bands_[i].configure(sr,s)) return false;
  enabled_[i]=true;
  return true;
}
void Equalizer::enable_band(std::size_t i,bool enabled) noexcept {if(i<kMaxBands)enabled_[i]=enabled;}
void Equalizer::set_gain_db(double db) noexcept {
  if(std::isfinite(db))gain_=static_cast<float>(std::pow(10.0,std::clamp(db,-36.0,36.0)/20.0));
}
void Equalizer::reset() noexcept {for(auto& b:bands_)b.reset();}
void Equalizer::process_in_place(float* samples,std::size_t n) noexcept {
  if(!samples||bypass_)return;
  for(std::size_t i=0;i<n;++i){
    float x=samples[i];
    for(std::size_t b=0;b<kMaxBands;++b)if(enabled_[b])x=bands_[b].process(x);
    samples[i]=x*gain_;
  }
}
}
