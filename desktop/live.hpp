#pragma once
#include "stream.hpp"
#include "environment_renderer.h"
#ifdef _WIN32
#include <QtMultimedia>
#include <QThread>
#else
#include <pulse/simple.h>
#include <pulse/error.h>
#endif
#include <rnnoise.h>
#include <samplerate.h>
#include <QCoreApplication>
#include <array>
#include <atomic>
#include <memory>
#include <cmath>
#include <functional>
#include <chrono>
#include <algorithm>
#include <stdexcept>
class AudioResampler {
 using Ptr=std::unique_ptr<SRC_STATE,decltype(&src_delete)>;
 Ptr state{nullptr,src_delete};
 double ratio;
public:
 explicit AudioResampler(double r):ratio(r){int e=0;state.reset(src_new(SRC_SINC_FASTEST,1,&e));if(!state)throw std::runtime_error(src_strerror(e));}
 void reset(){src_reset(state.get());}
 void push(const float* x,size_t n,std::vector<float>& out){
  std::array<float,4096> buf;SRC_DATA d{};d.data_in=x;d.input_frames=n;d.data_out=buf.data();d.output_frames=buf.size();d.src_ratio=ratio;
  int e=src_process(state.get(),&d);if(e||d.input_frames_used!=long(n))throw std::runtime_error("Resampler failure");
  out.insert(out.end(),buf.begin(),buf.begin()+d.output_frames_gen);
 }
};
// Contiguous append buffer with amortized compaction; no per-frame front erase.
class AudioQueue {
 std::vector<float> data;
 size_t head=0;
public:
 explicit AudioQueue(size_t capacity){data.reserve(capacity);}
 size_t size() const{return data.size()-head;}
 void clear(){data.clear();head=0;}
 std::vector<float>& appendBuffer(){
  if(head && (head>=data.size()/2 || data.size()==data.capacity())){
   data.erase(data.begin(),data.begin()+head);head=0;
  }
  return data;
 }
 void pop(float* out,size_t n){
  if(n>size())throw std::runtime_error("Audio queue underflow");
  std::copy_n(data.data()+head,n,out);head+=n;
  if(head==data.size())clear();
 }
};
struct EnvironmentControls {
 std::string path;
 float voice=0, ambience=-45, lowpass=0;
 std::atomic<int> volume{100}, gain{0}, intensity{100}, hp{20}, lp{12000};
};
inline void liveAudio(const std::string& models,int speaker,int shift,bool pre,bool post,bool enhance,float preStrength,float postStrength,float inputGain,float outputGain,int bufferMs,const std::string& source,const std::string& sink,std::atomic<bool>& stop,EnvironmentControls& env,const std::function<void(double,double,double)>& report){
#ifdef _WIN32
 QAudioFormat fmt;fmt.setSampleRate(48000);fmt.setChannelCount(1);fmt.setSampleFormat(QAudioFormat::Float);
 auto inDevice=QMediaDevices::defaultAudioInput(),outDevice=QMediaDevices::defaultAudioOutput();
 for(const auto& d:QMediaDevices::audioInputs())if(d.description().toStdString()==source)inDevice=d;
 for(const auto& d:QMediaDevices::audioOutputs())if(d.description().toStdString()==sink)outDevice=d;
 auto inf=inDevice.isFormatSupported(fmt)?fmt:inDevice.preferredFormat();
 auto outf=outDevice.isFormatSupported(fmt)?fmt:outDevice.preferredFormat();
 QAudioSource input(inDevice,inf);QAudioSink output(outDevice,outf);
 input.setBufferSize(inf.bytesForDuration(bufferMs*1000));output.setBufferSize(outf.bytesForDuration(bufferMs*1000));
 AudioResampler captureRate(48000./inf.sampleRate()),playRate(outf.sampleRate()/48000.);
 AudioQueue captureQueue(2048);std::vector<float> playQueue;
 QByteArray raw(inf.bytesForFrames(inf.sampleRate()/100),0);
 std::vector<float> mono(raw.size()/inf.bytesPerFrame());
 QByteArray encoded;
 playQueue.reserve(2048);

 auto* reader=input.start();auto* writer=output.start();
 if(!reader||!writer)throw std::runtime_error("Cannot start audio devices");
#else
 pa_sample_spec spec{PA_SAMPLE_FLOAT32NE,48000,1};
 int err=0;
 pa_buffer_attr attr{(uint32_t)-1,static_cast<uint32_t>(480*4*bufferMs/10),(uint32_t)-1,480*4,480*4};
 using Pulse=std::unique_ptr<pa_simple,decltype(&pa_simple_free)>;
 Pulse input(pa_simple_new(nullptr,"Voracle",PA_STREAM_RECORD,source.empty()?nullptr:source.c_str(),QCoreApplication::translate("Window","Microphone").toUtf8().constData(),&spec,nullptr,&attr,&err),pa_simple_free);
 if(!input)throw std::runtime_error(pa_strerror(err));
 Pulse output(pa_simple_new(nullptr,"Voracle",PA_STREAM_PLAYBACK,sink.empty()?nullptr:sink.c_str(),QCoreApplication::translate("Window","Converted audio").toUtf8().constData(),&spec,nullptr,&attr,&err),pa_simple_free);
 if(!output)throw std::runtime_error(pa_strerror(err));
#endif
 using Noise=std::unique_ptr<DenoiseState,decltype(&rnnoise_destroy)>;
 Noise a(pre?rnnoise_create(nullptr):nullptr,rnnoise_destroy),b(post?rnnoise_create(nullptr):nullptr,rnnoise_destroy);
 beatrice::Stream engine(models,speaker);
 std::unique_ptr<voracle::audio::EnvironmentRenderer> effect;
 if(!env.path.empty()){
  effect=std::make_unique<voracle::audio::EnvironmentRenderer>(env.voice,env.ambience,env.lowpass,48000);
  if(!effect->start(env.path))throw std::runtime_error("Cannot start environmental audio");
 }
 std::array<float,480> x{},z{};std::array<float,160> frame{};
 AudioQueue pending(960),captured(640);AudioResampler down(1./3),up(2);
 auto noise=[](DenoiseState* state,std::array<float,480>& v,float strength){if(!state)return;auto original=v;for(auto& x:v)x*=32768.f;rnnoise_process_frame(state,v.data(),v.data());for(size_t i=0;i<v.size();i++)v[i]=original[i]*(1-strength)+v[i]/32768.f*strength;};
 float prev=0,hp=0,lp=0,power=0,gain=1,outPower=0,outGain=1;
 std::array<float,5> previousEnvironment{};bool environmentConfigured=false;
 double compute=0,inEnergy=0,outEnergy=0;size_t frames=0;int quiet=0;bool asleep=false;
 while(!stop.load()){
#ifdef _WIN32
 QCoreApplication::processEvents(QEventLoop::AllEvents,2);
#endif
#ifdef _WIN32
  while(captureQueue.size()<480&&!stop){
   qint64 got=0;while(got<raw.size()&&!stop){auto n=reader->read(raw.data()+got,raw.size()-got);if(n<0||input.error()!=QAudio::NoError)throw std::runtime_error("Audio capture failed");got+=n;if(!n){QCoreApplication::processEvents(QEventLoop::AllEvents,2);QThread::msleep(1);}}if(stop)break;
   for(size_t i=0;i<mono.size();i++){mono[i]=0;for(int c=0;c<inf.channelCount();c++)mono[i]+=inf.normalizedSampleValue(raw.constData()+i*inf.bytesPerFrame()+c*inf.bytesPerSample());mono[i]/=inf.channelCount();}captureRate.push(mono.data(),mono.size(),captureQueue.appendBuffer());
  }if(stop)break;captureQueue.pop(x.data(),480);

#else
  if(pa_simple_read(input.get(),x.data(),sizeof(x),&err)<0)throw std::runtime_error(pa_strerror(err));
#endif
  auto t=std::chrono::steady_clock::now();
  for(auto& v:x)v=std::clamp(v*inputGain,-1.f,1.f);noise(a.get(),x,preStrength);
  for(auto& v:x){if(enhance){hp=.98958f*(hp+v-prev);prev=v;lp+=.23033f*(hp-lp);float a=hp+.35f*(hp-lp);power+=(a*a-power)*(a*a>power?.00104f:.000104f);float rms=std::sqrt(std::max(power,1e-12f));float target=rms>.003f?std::clamp(.08f/rms,1.f,4.f):1.f;gain+=(target-gain)*(target<gain?.00208f:.000208f);v=std::clamp(a*gain,-.98f,.98f);}inEnergy+=v*v;}
  down.push(x.data(),x.size(),captured.appendBuffer());
  while(captured.size()>=160){
   captured.pop(frame.data(),160);
   double energy=0;for(float v:frame)energy+=v*v;
   quiet=energy/160<1e-7?std::min(quiet+1,31):0;
   if(quiet>30){if(!asleep){engine.reset();up.reset();pending.clear();asleep=true;}}
   else{asleep=false;auto y=engine.push(frame.data(),shift);if(!y.empty())up.push(y.data(),y.size(),pending.appendBuffer());}
  }
  z.fill(0);if(pending.size()>=480){pending.pop(z.data(),480);}
  noise(b.get(),z,postStrength);for(auto& v:z){outPower+=(v*v-outPower)*(v*v>outPower?.00104f:.000104f);float rms=std::sqrt(std::max(outPower,1e-12f));float target=rms>.003f?std::clamp(.10f/rms,1.f,4.f):1.f;outGain+=(target-outGain)*(target<outGain?.00208f:.000208f);v=std::clamp(v*outGain,-.98f,.98f);}
  if(effect){
   const std::array<float,5> settings{float(env.volume.load()),float(env.gain.load()),float(env.intensity.load()),float(env.hp.load()),float(env.lp.load())};
   if(!environmentConfigured||settings!=previousEnvironment){effect->adjust(settings[0],settings[1],settings[2],settings[3],settings[4]);previousEnvironment=settings;environmentConfigured=true;}
   effect->render(z.data(),z.size());
  }
  for(auto& v:z){v=std::clamp(v*outputGain,-.98f,.98f);outEnergy+=v*v;}
  compute+=std::chrono::duration<double>(std::chrono::steady_clock::now()-t).count();++frames;
#ifdef _WIN32
  playQueue.clear();playRate.push(z.data(),z.size(),playQueue);
  encoded.resize(outf.bytesForFrames(int(playQueue.size())));
  for(size_t i=0;i<playQueue.size();i++)for(int c=0;c<outf.channelCount();c++){
   char* p=encoded.data()+i*outf.bytesPerFrame()+c*outf.bytesPerSample();float v=std::clamp(playQueue[i],-1.f,1.f);
   switch(outf.sampleFormat()){case QAudioFormat::Float: {float t=v;memcpy(p,&t,4);break;}case QAudioFormat::Int16:{int16_t t=int16_t(v*32767);memcpy(p,&t,2);break;}case QAudioFormat::Int32:{int32_t t=int32_t(double(v)*2147483647);memcpy(p,&t,4);break;}case QAudioFormat::UInt8:*p=char((v+1)*127.5f);break;default:throw std::runtime_error("Unsupported output format");}
  }
  qint64 sent=0;while(sent<encoded.size()&&!stop){auto n=writer->write(encoded.constData()+sent,encoded.size()-sent);if(n<0||(output.error()!=QAudio::NoError&&output.error()!=QAudio::UnderrunError))throw std::runtime_error("Audio playback failed");sent+=n;if(!n){QCoreApplication::processEvents(QEventLoop::AllEvents,2);QThread::msleep(1);}}

#else
  if(pa_simple_write(output.get(),z.data(),sizeof(z),&err)<0)throw std::runtime_error(pa_strerror(err));
#endif
  if(frames%100==0){report(compute,10*std::log10(std::max(inEnergy/48000,1e-12)),10*std::log10(std::max(outEnergy/48000,1e-12)));compute=0;inEnergy=outEnergy=0;}
 }
}
