#include "../ambience_stream.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <thread>
using namespace voracle::audio;
int main(int argc,char** argv){if(argc!=2)return 2;AmbienceStream a(6000);assert(a.start(argv[1],true));for(int i=0;i<100&&a.buffered_frames()<4000;++i)std::this_thread::sleep_for(std::chrono::milliseconds(10));assert(a.buffered_frames()>1000);float b[240];double energy=0;for(int i=0;i<400;++i){a.pull(b,240);for(auto x:b){assert(std::isfinite(x));energy+=x*x;}std::this_thread::sleep_for(std::chrono::milliseconds(10));}const auto drop=a.underflow_frames();a.stop();assert(energy>1e-5);printf("loop test: 4 seconds, underflows %llu, energy %.4f\n",(unsigned long long)drop,energy);return drop?1:0;}
