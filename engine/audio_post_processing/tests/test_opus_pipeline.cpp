#include "../opus_decoder.h"
#include "../resampler.h"
#include "../mixer.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <cmath>
#include <cstdio>
#include <vector>
using namespace voracle::audio;
int main(int argc,char** argv){
 if(argc!=2)return 2;
 OpusDecoder decoder;
 assert(decoder.open(argv[1]));
 assert(decoder.length()>=48000);
 Downsampler48To24 resampler;
 Mixer mixer;
 mixer.set_bypass(false);
 mixer.set_ambience_enabled(true);
 mixer.set_voice_gain_db(-3.f);
 mixer.set_ambience_gain_db(-40.f);
 float input[961];float ambient[481];float voice[481];float output[481];
 long long in_total=0,out_total=0;
 double energy=0,peak=0;
 while(in_total<48000){
   const int requested=static_cast<int>(std::min<long long>(961,48000-in_total));
   const int n=decoder.read(input,requested);
   assert(n>0);
   const size_t count=resampler.process(input,n,ambient,481);
   for(size_t i=0;i<count;++i)voice[i]=static_cast<float>(0.12*std::sin(2*3.14159265358979323846*440*(out_total+i)/24000.));
   mixer.mix(voice,ambient,output,count);
   for(size_t i=0;i<count;++i){assert(std::isfinite(output[i]));energy+=output[i]*output[i];peak=std::max(peak,std::abs(static_cast<double>(output[i])));}
   in_total+=n;out_total+=count;
 }
 assert(in_total==48000&&out_total==24000);
 assert(peak<1.0&&energy>1.0);
 assert(decoder.seek(0));
 resampler.reset();
 printf("PASS: Opus 48k -> FIR 24k -> voice/ambient mix, %lld input frames, %lld output frames, peak %.6f\n",in_total,out_total,peak);
}
