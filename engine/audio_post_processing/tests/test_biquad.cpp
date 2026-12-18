#include "../equalizer.h"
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
static double amplitude(FilterType type,double sr,double fc,double freq,double gain=0){
  Biquad b; assert(b.configure(sr,{type,fc,.7071067811865476,gain}));
  const int count=static_cast<int>(sr);
  double sum=0;
  for(int i=0;i<count;++i){
    const float y=b.process(static_cast<float>(std::sin(2*pi*freq*i/sr)));
    if(i>count/2)sum+=y*y;
  }
  return std::sqrt(2*sum/(count-count/2-1));
}
static bool near(double a,double b,double tol){return std::abs(a-b)<tol;}
int main(){
  for (const double sr:{24000.,48000.}) {
    assert(amplitude(FilterType::LowPass,sr,1000,100)<.0+1.01);
    assert(amplitude(FilterType::LowPass,sr,1000,100)>0.97);
    assert(amplitude(FilterType::LowPass,sr,1000,7000)<.025);
    assert(amplitude(FilterType::HighPass,sr,1000,100)<.012);
    assert(amplitude(FilterType::HighPass,sr,1000,7000)>.97);
    assert(amplitude(FilterType::BandPass,sr,1000,1000)>.96);
    assert(amplitude(FilterType::Notch,sr,1000,1000)<.01);
    assert(near(amplitude(FilterType::Peak,sr,1000,1000,6),std::pow(10,6./20),.04));
    assert(near(amplitude(FilterType::LowShelf,sr,1000,100,6),std::pow(10,6./20),.04));
    assert(near(amplitude(FilterType::HighShelf,sr,1000,7000,6),std::pow(10,6./20),.06));
    Biquad invalid;assert(!invalid.configure(sr,{FilterType::LowPass,sr/2,.7,0}));
    assert(!invalid.configure(sr,{FilterType::LowPass,-1,.7,0}));
    assert(!invalid.configure(sr,{FilterType::LowPass,1000,0,0}));
    std::vector<float> whole(4096),split(4096);
    for(size_t i=0;i<whole.size();++i)whole[i]=split[i]=0.5f*std::sin(2*pi*137*i/sr);
    Biquad a,b;assert(a.configure(sr,{FilterType::HighPass,180,.7,0}));assert(b.configure(sr,{FilterType::HighPass,180,.7,0}));
    a.process_in_place(whole.data(),whole.size());
    b.process_in_place(split.data(),117);b.process_in_place(split.data()+117,2000);b.process_in_place(split.data()+2117,split.size()-2117);
    for(size_t i=0;i<whole.size();++i)assert(whole[i]==split[i]);
    Equalizer eq;eq.set_bypass(true);eq.configure_band(0,sr,{FilterType::HighPass,180,.7,0});
    auto untouched=whole;eq.process_in_place(whole.data(),whole.size());assert(whole==untouched);
    eq.set_bypass(false);eq.set_gain_db(-3);eq.reset();eq.process_in_place(whole.data(),whole.size());
    for(float x:whole)assert(std::isfinite(x));
    printf("PASS: all seven filters, gain, bypass, sample rate %.0f Hz, block continuity\n",sr);
  }
}
