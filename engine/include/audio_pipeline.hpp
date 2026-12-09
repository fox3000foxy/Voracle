#pragma once
#include "audio_dsp.hpp"
#include "engine.hpp"
#include "adaptive_pitch.hpp"
#include <rubberband/rubberband-c.h>
namespace voracle {
class PitchShift {
 RubberBandState state=nullptr; unsigned discard=0;
public:
 PitchShift(){state=rubberband_new(22050,1,0x05000001,1.,1.);if(!state)throw std::runtime_error("Pitch init failed");rubberband_set_max_process_size(state,4096);reset(0);}
 ~PitchShift(){rubberband_delete(state);}
 PitchShift(const PitchShift&)=delete;PitchShift& operator=(const PitchShift&)=delete;
 void reset(double st){rubberband_reset(state);rubberband_set_pitch_scale(state,std::exp2(st/12));discard=rubberband_get_start_delay(state);process(std::vector<float>(rubberband_get_preferred_start_pad(state)));}
 void set_pitch(double st){rubberband_set_pitch_scale(state,std::exp2(st/12));}
 std::vector<float> process(const std::vector<float>& x){std::vector<float> y;for(size_t i=0;i<x.size();i+=4096){const float* p=x.data()+i;rubberband_process(state,&p,std::min<size_t>(4096,x.size()-i),0);int n;while((n=rubberband_available(state))>0){std::vector<float> a(n);float* q=a.data();unsigned got=rubberband_retrieve(state,&q,n);if(!got)break;unsigned skip=std::min(discard,got);discard-=skip;y.insert(y.end(),a.begin()+skip,a.begin()+got);}}return y;}
};
class AudioPipeline {
 Engine vc; InputFilter filter; NoiseFilter pre,post; Gate gate; PitchShift pitch; std::unique_ptr<AdaptivePitch> adaptive;
public:
 bool pre_enabled=true,post_enabled=true,vc_enabled=true;double semitones=0, correction=0;
 AudioPipeline(const std::string& models,const std::vector<float>& target,Decoder::Quality quality=Decoder::Quality::SD):vc(models,target,1,2,quality){}
 void enable_adaptive(const std::string& path){adaptive=std::make_unique<AdaptivePitch>(vc.env,vc.options,path);reset();}
 void disable_adaptive(){adaptive.reset();reset();}
 void set_target(const std::vector<float>& target){vc.set_target(target);reset();}
 void adaptive_strength(double s){if(adaptive)adaptive->strength=s;}
 void reset(){correction=0;if(adaptive)adaptive->reset();vc.reset();filter.reset();pre.reset();post.reset();gate.reset();pitch.reset(semitones);}
 void configure(int steps,int past,int future,double st){semitones=st;vc.configure(steps,past,future);reset();}
 void strengths(float a,float b){pre.strength(a);post.strength(b);}
 void threshold(double db){gate.threshold=db;}
 std::vector<float> process(std::vector<float> x){if(x.size()!=960)throw std::invalid_argument("Expected 960 samples at 48 kHz");gate.observe(x);if(pre_enabled)x=pre.process(x);if(vc_enabled){auto low=filter.process(x);if(adaptive)adaptive->observe(low);x=vc.process(low.data(),low.size());if(adaptive&&!x.empty()){correction=adaptive->get(x,semitones);pitch.set_pitch(correction);x=pitch.process(x);}else if(semitones!=0){correction=semitones;x=pitch.process(x);}x=upsample48(x);}if(post_enabled)x=post.process(x);if(vc_enabled)gate.process(x);for(auto& v:x)v=std::clamp(v,-1.f,1.f);return x;}
};
}
