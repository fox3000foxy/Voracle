#include "../environment_renderer.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <thread>
using namespace voracle::audio;
int main(int argc,char** argv){
 if(argc!=2)return 2;
 EnvironmentRenderer e(-3.0f,-25.0f,7500.0f,48000);
 if(!e.start(argv[1])){std::fprintf(stderr,"renderer start failed\n");return 2;}
 for(int i=0;i<100&&e.buffered_frames()<4000;++i)
   std::this_thread::sleep_for(std::chrono::milliseconds(10));
 assert(e.buffered_frames()>1000);
 double sum=0;float peak=0;
 for(int i=0;i<400;++i){
   float voice[480];
   for(int n=0;n<480;++n)voice[n]=0.1f*std::sin(2*3.14159265358979323846*220*(480*i+n)/48000.);
   e.render(voice,480);
   for(float sample:voice){assert(std::isfinite(sample));sum+=sample*sample;peak=std::max(peak,std::abs(sample));}
   std::this_thread::sleep_for(std::chrono::milliseconds(10));
 }
 assert(sum>100 && peak<1.f);
 printf("Renderer: 4 seconds: %llu underflow frames, RMS %.6f, peak %.6f\n",(unsigned long long)e.underflows(),std::sqrt(sum/(400*480)),peak);
 assert(e.underflows()==0);
}
