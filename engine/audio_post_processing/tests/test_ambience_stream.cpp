#include "../spsc_audio_ring.h"
#include "../ambience_stream.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <thread>
#include <vector>
using namespace voracle::audio;
int main(int argc,char** argv){
 // Wraparound and SPSC FIFO exactness.
 SpscAudioRing ring(11);
 float input[200],readout[200];for(int i=0;i<200;++i)input[i]=static_cast<float>(i);
 assert(ring.write(input,9)==9);assert(ring.read(readout,6)==6);
 assert(ring.write(input+9,8)==8);
 assert(ring.read(readout,11)==11);
 for(int i=0;i<11;++i)assert(readout[i]==float(i+6));
 assert(ring.available()==0);
 // Concurrent producer and consumer, with unbounded contention but bounded ring.
 SpscAudioRing concurrent(1024);constexpr int N=250000;
 std::atomic<bool> failed{false};
 std::thread producer([&]{for(int i=0;i<N;){float v[97];for(int j=0;j<97;++j)v[j]=float(i+j);const auto n=concurrent.write(v,std::min(97,N-i));i+=static_cast<int>(n);if(!n)std::this_thread::yield();}});
 int consumed=0;while(consumed<N){float v[89];const auto n=concurrent.read(v,std::min(89,N-consumed));for(size_t j=0;j<n;++j)if(v[j]!=float(consumed+int(j)))failed.store(true);consumed+=int(n);if(!n)std::this_thread::yield();}
 producer.join();assert(!failed.load());
 if(argc!=2)return 2;
 AmbienceStream small(1);
 assert(small.start(argv[1],true));
 for(int i=0;i<100&&small.buffered_frames()==0;++i)std::this_thread::sleep_for(std::chrono::milliseconds(10));
 assert(small.buffered_frames()>0);small.stop();
 AmbienceStream stream(6000);
 if(!stream.start(argv[1],true)){std::fprintf(stderr,"stream start failed\n");return 2;}
 // Await initial asynchronous refill outside callback.
 for(int wait=0;wait<100&&stream.buffered_frames()<4000;++wait)
   std::this_thread::sleep_for(std::chrono::milliseconds(10));
 assert(stream.buffered_frames()>=1000);
 float block[240]{};long long frames=0;double sum=0;float max_delta=0,last=0;
 for(int i=0;i<1200;++i){
   stream.pull(block,240);
   for(int j=0;j<240;++j){assert(std::isfinite(block[j]));sum+=block[j]*block[j];max_delta=std::max(max_delta,std::abs(block[j]-last));last=block[j];}
   frames+=240;
   // Simulate 10ms realtime callback cadence without blocking the worker.
   std::this_thread::sleep_for(std::chrono::milliseconds(10));
 }
 assert(sum>1e-4);
 const auto drops=stream.underflow_frames();
 if(!stream.set_source(argv[1],true)){std::fprintf(stderr,"source reload failed\n");return 3;}
 for(int wait=0;wait<100&&stream.buffered_frames()<3000;++wait)
   std::this_thread::sleep_for(std::chrono::milliseconds(10));
 assert(stream.buffered_frames()>=1000);
 stream.pull(block,240);
 stream.stop();
 printf("PASS SPSC wrap/concurrency, Opus background producer, 12s realtime playback, reload, %.0f frames, underrun %llu, rms %.6f, max_step %.6f\n",double(frames),static_cast<unsigned long long>(drops),std::sqrt(sum/frames),max_delta);
}
