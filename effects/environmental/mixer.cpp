#include "mixer.h"
#include <algorithm>
#include <cmath>

namespace voracle::audio {
static float from_db(float db) noexcept {
  return std::pow(10.f,std::clamp(db,-96.f,24.f)/20.f);
}
void Mixer::set_voice_gain_db(float db) noexcept {
  if(std::isfinite(db))voice_gain_=from_db(db);
}
void Mixer::set_ambience_gain_db(float db) noexcept {
  if(std::isfinite(db))ambience_gain_=from_db(db);
}
void Mixer::mix(const float* voice,const float* ambience,float* out,std::size_t n) const noexcept {
  if(!voice||!out)return;
  if(bypass_){
    if(out!=voice)std::copy_n(voice,n,out);
    return;
  }
  const bool add_ambience=ambience_enabled_&&ambience;
  for(std::size_t i=0;i<n;++i){
    const float x=voice[i]*voice_gain_+(add_ambience?ambience[i]*ambience_gain_:0.f);
    out[i]=std::clamp(x,-1.f,1.f);
  }
}
}
