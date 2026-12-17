#include "../resampler.h"
#include "../mixer.h"
#include <algorithm>
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cmath>
#include <cstdio>
#include <vector>
using namespace voracle::audio;
static constexpr double pi=3.14159265358979323846;
static double rms(const std::vector<float>& s,std::size_t start){double sum=0;for(size_t i=start;i<s.size();++i)sum+=double(s[i])*s[i];return std::sqrt(sum/(s.size()-start));}
static std::vector<float> tone(int freq){std::vector<float> x(48000);for(int i=0;i<48000;++i)x[i]=std::sin(2*pi*freq*i/48000.);return x;}
static std::vector<float> down(const std::vector<float>& source){Downsampler48To24 r;std::vector<float> out(source.size()/2);assert(r.process(source.data(),source.size(),out.data(),out.size())==out.size());return out;}
int main(){
 auto pass=down(tone(1000));auto stop=down(tone(16000));
 const double pass_rms=rms(pass,100),stop_rms=rms(stop,100);
 assert(pass_rms>.69&&pass_rms<.72);
 assert(stop_rms<pass_rms*0.005);
 // Streaming continuity at intentionally odd block sizes.
 auto input=tone(1357);auto reference=down(input);
 Downsampler48To24 split;std::vector<float> actual(reference.size());
 size_t pos=0,produced=0;
 while(pos<input.size()){
   const size_t n=std::min<std::size_t>(137,input.size()-pos);
   const size_t out=split.process(input.data()+pos,n,actual.data()+produced,actual.size()-produced);
   produced+=out;pos+=n;
 }
 assert(produced==reference.size());
 for(size_t i=0;i<reference.size();++i)assert(actual[i]==reference[i]);
 // Mixer independent gains, bypass, ambience toggling, in-place operation.
 Mixer m;float v[4]={.5f,-.5f,.5f,-.5f},a[4]={.25f,.25f,-.25f,-.25f},o[4]{};
 m.mix(v,a,o,4);for(int i=0;i<4;++i)assert(o[i]==v[i]);
 m.set_bypass(false);m.set_ambience_enabled(true);
 m.set_voice_gain_db(-6.0206f);m.set_ambience_gain_db(0);
 m.mix(v,a,o,4);assert(std::abs(o[0]-.5)<.0001);
 m.set_ambience_enabled(false);m.mix(v,a,o,4);assert(std::abs(o[0]-.25)<.0001);
 m.set_ambience_enabled(true);m.mix(v,a,v,4);assert(std::abs(v[0]-.5)<.0001);
 m.set_voice_gain_db(24);m.mix(v,a,o,4);assert(o[0]==1.f);
 std::printf("PASS: 48->24 kHz FIR, 16kHz suppression %.1f dB, sample-exact block continuity, mixer gain/bypass/clip\n",20*std::log10(stop_rms/pass_rms));
}
