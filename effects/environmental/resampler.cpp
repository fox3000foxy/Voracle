#include "resampler.h"
#include <cmath>

namespace voracle::audio {
namespace { constexpr double kPi=3.1415926535897932384626433832795; }
Downsampler48To24::Downsampler48To24() noexcept {
  // Cutoff 10.2 kHz at 48 kHz. Transition band to the 12 kHz Nyquist.
  // Blackman window for good attenuation above 12 kHz.
  const double fc=10200.0/input_rate;
  constexpr double mid=(kTaps-1)/2.0;
  double sum=0.0;
  for(std::size_t i=0;i<kTaps;++i){
    const double n=static_cast<double>(i)-mid;
    const double sinc=std::abs(n)<1e-12?2*fc:std::sin(2*kPi*fc*n)/(kPi*n);
    const double w=0.42-0.5*std::cos(2*kPi*i/(kTaps-1))
                    +0.08*std::cos(4*kPi*i/(kTaps-1));
    taps_[i]=sinc*w;
    sum+=taps_[i];
  }
  for(auto& coefficient:taps_)coefficient/=sum;
  reset();
}
void Downsampler48To24::reset() noexcept {
  history_.fill(0.0f);position_=0;phase_=0;
}
std::size_t Downsampler48To24::process(const float* input,std::size_t frames,
                                    float* output,std::size_t capacity) noexcept {
  if(!input||!output)return 0;
  const std::size_t required=(frames+1-phase_)/2;
  if(capacity<required)return 0; // No input consumed on failure.
  std::size_t written=0;
  for(std::size_t i=0;i<frames;++i){
    history_[position_]=input[i];
    position_=(position_+1)%kTaps;
    if(phase_==0){
      double sample=0.0;
      for(std::size_t j=0;j<kTaps;++j)
        sample+=taps_[j]*history_[(position_+kTaps-1-j)%kTaps];
      output[written++]=static_cast<float>(sample);
    }
    phase_^=1;
  }
  return written;
}
}
