#include "environment_renderer.h"
#include <algorithm>
#include <cmath>
namespace voracle::audio {
EnvironmentRenderer::EnvironmentRenderer(float voice_gain_db,float ambience_gain_db,float lowpass_hz,int sample_rate_hz)
 :stream_(AmbienceStream::kDefaultCapacity){
  sample_rate_=(sample_rate_hz==48000)?48000:24000;
  read_step_=24000.0/static_cast<double>(sample_rate_);
  smooth_=1.f-std::exp(-1.f/(0.025f*sample_rate_));
  base_voice_=std::pow(10.f,voice_gain_db/20.f);
  base_ambient_=std::pow(10.f,ambience_gain_db/20.f);
  base_lp_=lowpass_hz;
  adjust(100,0,100,20,12000);
  vg_=target_vg_; ag_=target_ag_; wet_=target_wet_;
  pole_=target_pole_; hp_pole_=target_hp_pole_; lp_wet_=target_lp_wet_; hp_wet_=target_hp_wet_;

}
void EnvironmentRenderer::adjust(float ambience,float voice_db,float intensity,float hp,float lp) noexcept {
  target_ag_=base_ambient_*std::clamp(ambience,0.f,200.f)/100.f;
  target_vg_=base_voice_*std::pow(10.f,std::clamp(voice_db,-12.f,6.f)/20.f);
  target_wet_=std::clamp(intensity,0.f,100.f)/100.f;
  float cutoff=base_lp_>0?std::min(base_lp_,lp):lp;
  target_lp_wet_=(base_lp_>0||lp<12000)?1.f:0.f;
  target_pole_=std::exp(-6.2831853f*std::clamp(cutoff,100.f,11950.f)/sample_rate_);
  target_hp_wet_=hp>20?1.f:0.f;
  target_hp_pole_=std::exp(-6.2831853f*std::clamp(hp,20.f,1000.f)/sample_rate_);
}
bool EnvironmentRenderer::start(const std::string& opus_file){return stream_.start(opus_file,true);}
void EnvironmentRenderer::render(float* voice,std::size_t frames) noexcept {
  if(!voice)return;
  constexpr std::size_t kChunk=256;
  float ambient[kChunk];
  for(std::size_t offset=0;offset<frames;){
    const std::size_t n=std::min(frames-offset,kChunk);
    if(sample_rate_==24000)stream_.pull(ambient,n);
    else {
      // Single pass over the phase math: refill the source buffer only
      // when exhausted; leftovers carry over (pull() is destructive).
      // Identical sample sequence and phase arithmetic to the old
      // count-then-pull version.
      auto next_source=[this]() -> float {
        if(source_pos_>=source_len_){
          stream_.pull(source_,kSourceBuf);
          source_len_=kSourceBuf;
          source_pos_=0;
        }
        return source_[source_pos_++];
      };
      if(!primed_){
        previous_=next_source();
        following_=next_source();
        primed_=true;
      }
      for(std::size_t i=0;i<n;++i){
        while(read_phase_>=1.0){
          previous_=following_;
          following_=next_source();
          read_phase_-=1.0;
        }
        ambient[i]=previous_+static_cast<float>(read_phase_)*(following_-previous_);
        read_phase_+=read_step_;
      }
    }
    const float smooth=smooth_;
    for(std::size_t i=0;i<n;++i){
      vg_+=smooth*(target_vg_-vg_); ag_+=smooth*(target_ag_-ag_);
      wet_+=smooth*(target_wet_-wet_); pole_+=smooth*(target_pole_-pole_);
      hp_pole_+=smooth*(target_hp_pole_-hp_pole_);
      hp_wet_+=smooth*(target_hp_wet_-hp_wet_); lp_wet_+=smooth*(target_lp_wet_-lp_wet_);
      float v=voice[offset+i], a=ambient[i];
      hp_memory_=(1-hp_pole_)*v+hp_pole_*hp_memory_;
      v-=wet_*hp_wet_*hp_memory_;
      filter_memory_voice_=(1-pole_)*v+pole_*filter_memory_voice_;
      filter_memory_ambience_=(1-pole_)*a+pole_*filter_memory_ambience_;
      v+=wet_*lp_wet_*(filter_memory_voice_-v);
      a+=wet_*lp_wet_*(filter_memory_ambience_-a);
      voice[offset+i]=std::clamp(v*vg_+a*ag_,-1.f,1.f);
    }
    offset+=n;
  }
}
}
