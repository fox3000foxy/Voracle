#pragma once
// Desktop live conversion path: capture -> gain/enhance -> downsample ->
// Beatrice -> upsample -> post-noise/AGC -> optional environment renderer
// -> playback. Runs on the AudioWorker thread (see main.cpp); the UI only
// ferries settings through EnvironmentControls atomics and status reports.
//
// Background (window occluded) latency: the loop is paced by device reads
// and playback writes, so it must never block long or accumulate stale
// capture. Windows: ScopedAudioThreadPriority (win32-thread-priority.hpp)
// opts this thread out of MMCSS/power throttling for the session. The
// capture backlog is sampled every frame (Qt bytesAvailable plus the 48 kHz
// queue) and the output occupancy + loop wall time are instrumented
// separately from compute RTF (see audio-backlog.hpp); an excessive
// backlog resyncs (drain + reset) instead of chasing stale audio.
#include "audio-queue.hpp"
#include "audio-backlog.hpp"
#include "breath_gate.hpp"
#include "live-settings.hpp"
#include "stream.hpp"
#include "win32-thread-priority.hpp"
#include "environment_renderer.h"
#ifdef _WIN32
#include <QtMultimedia>
#include <QThread>
#else
#include <pulse/simple.h>
#include <pulse/error.h>
#endif
#include <rnnoise.h>
#include <QCoreApplication>
#include <array>
#include <atomic>
#include <memory>
#include <cmath>
#include <functional>
#include <chrono>
#include <algorithm>
#include <stdexcept>

// A capture/playback device or stream failure (disconnect, busy device,
// backend error): retryable by the AudioWorker recovery loop. Anything
// else (model loading, environment rendering) stays a plain
// std::runtime_error and ends the session without retries.
struct AudioDeviceError : std::runtime_error { using std::runtime_error::runtime_error; };

// Slow AGC shared by the input enhancer and the output limiter: tracks the
// short-term RMS in `power_` and eases the gain toward the level that would
// make the RMS match the target (gain correction band-limited to [1, 4],
// sample clamped to ±0.98). One instance per stage (different targets);
// single-threaded by design.
class Agc {
 float power_=0,gain_=1;
 const float targetRms_;
public:
 explicit Agc(float targetRms):targetRms_(targetRms){}
 float apply(float sample){
  const float square=sample*sample;
  power_+=(square-power_)*(square>power_?.00104f:.000104f);
  const float rms=std::sqrt(std::max(power_,1e-12f));
  const float target=rms>.003f?std::clamp(targetRms_/rms,1.f,4.f):1.f;
  gain_+=(target-gain_)*(target<gain_?.00208f:.000208f);
  return std::clamp(sample*gain_,-.98f,.98f);
 }
};
struct EnvironmentControls {
 std::string path;
 float voice=0, ambience=-45, lowpass=0;
 std::atomic<int> volume{100}, gain{0}, intensity{100}, hp{20}, lp{12000};
};
// All user-adjustable settings except device, voice/speaker, buffer size and
// the environment profile itself are hot (see LiveSettings): pitch, gains,
// RNNoise enables/strengths, enhancement, output AGC and the breath gate are
// read from `live` every frame and smoothed by the ramps below. The device
// pair, Beatrice session (speaker), bufferMs and the environment renderer
// path are fixed for the lifetime of this call by design.
inline void liveAudio(const std::string& models,int speaker,int voicePitch,LiveSettings& live,int bufferMs,const std::string& source,const std::string& sink,std::atomic<bool>& stop,EnvironmentControls& env,const std::function<void(double,double,double,double,long,long,long)>& report){
 // Windows worker-thread scheduling help (scoped; no-op elsewhere): MMCSS
 // registration on this thread, execution-speed + timer-resolution
 // throttling opt-outs, all reverted/raised when the session ends. Called
 // on the AudioWorker thread that runs this loop, never from the UI thread.
 voracle::win32::ScopedAudioThreadPriority threadPriority;
#ifdef _WIN32
 QAudioFormat fmt;fmt.setSampleRate(48000);fmt.setChannelCount(1);fmt.setSampleFormat(QAudioFormat::Float);
 auto inDevice=QMediaDevices::defaultAudioInput(),outDevice=QMediaDevices::defaultAudioOutput();
 // `source`/`sink` carry the selected device id (description accepted for
 // compatibility). A named device that is no longer present is an error,
 // never a silent fallback to the system default microphone.
 bool inFound=source.empty(),outFound=sink.empty();
 for(const auto& d:QMediaDevices::audioInputs())if(d.id()==QByteArray::fromStdString(source)||d.description().toStdString()==source){inDevice=d;inFound=true;}
 for(const auto& d:QMediaDevices::audioOutputs())if(d.id()==QByteArray::fromStdString(sink)||d.description().toStdString()==sink){outDevice=d;outFound=true;}
 if(!inFound||!outFound)throw AudioDeviceError("Audio device unavailable");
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
 // Backlog instrumentation (see audio-backlog.hpp): device bytes are read
 // at this device's rate; the 48 kHz userspace queue is sampled per frame.
 const qint64 captureBytesPerSecond=inf.bytesForDuration(1000000),outputBytesPerSecond=outf.bytesForDuration(1000000);
 int captureReadyBytes=0;  // unread device bytes as of last sample (0 until first read)

 auto* reader=input.start();auto* writer=output.start();
 if(!reader||!writer||input.error()!=QAudio::NoError||output.error()!=QAudio::NoError)throw AudioDeviceError("Cannot start audio devices");
#else
 pa_sample_spec spec{PA_SAMPLE_FLOAT32NE,48000,1};
 int err=0;
 pa_buffer_attr attr{(uint32_t)-1,static_cast<uint32_t>(480*4*bufferMs/10),(uint32_t)-1,480*4,480*4};
 using Pulse=std::unique_ptr<pa_simple,decltype(&pa_simple_free)>;
 Pulse input(pa_simple_new(nullptr,"Voracle",PA_STREAM_RECORD,source.empty()?nullptr:source.c_str(),QCoreApplication::translate("Window","Microphone").toUtf8().constData(),&spec,nullptr,&attr,&err),pa_simple_free);
 if(!input)throw AudioDeviceError(pa_strerror(err));
 Pulse output(pa_simple_new(nullptr,"Voracle",PA_STREAM_PLAYBACK,sink.empty()?nullptr:sink.c_str(),QCoreApplication::translate("Window","Converted audio").toUtf8().constData(),&spec,nullptr,&attr,&err),pa_simple_free);
 if(!output)throw AudioDeviceError(pa_strerror(err));
#endif
 using Noise=std::unique_ptr<DenoiseState,decltype(&rnnoise_destroy)>;
 // Both RNNoise states always exist so toggling never allocates from the
 // audio callback path beyond the rare enable-edge recreate below (fresh
 // state instead of resurrecting a stale one).
 Noise preNoise(rnnoise_create(nullptr),rnnoise_destroy),postNoise(rnnoise_create(nullptr),rnnoise_destroy);
 beatrice::Stream engine(models,speaker);
 std::unique_ptr<voracle::audio::EnvironmentRenderer> effect;
 if(!env.path.empty()){
  effect=std::make_unique<voracle::audio::EnvironmentRenderer>(env.voice,env.ambience,env.lowpass,48000);
  if(!effect->start(env.path))throw std::runtime_error("Cannot start environmental audio");
 }
 std::array<float,480> x{},z{};std::array<float,160> frame{};
 AudioQueue pending(960),captured(640);AudioResampler down(1./3),up(2);
 auto noise=[](DenoiseState* state,std::array<float,480>& v,float strength){if(!state)return;auto original=v;for(float& s:v)s*=32768.f;rnnoise_process_frame(state,v.data(),v.data());for(size_t i=0;i<v.size();i++)v[i]=original[i]*(1-strength)+v[i]/32768.f*strength;};
 float prev=0,hp=0,lp=0;
 Agc inputAgc(.08f),outputAgc(.10f);
 // Hot-setting smoothing state (audio thread only). Frame coefficients are
 // for the 10 ms frame rate of this loop: gains settle in ~40 ms, mixes in
 // ~20 ms, RNNoise strengths in ~50 ms.
 FrameRamp inputGainRamp,outputGainRamp,preStrengthRamp,postStrengthRamp,enhanceMix,outputAgcMix;
 bool prevPre=false,prevPost=false,prevBreath=false;
 BreathGate breathGate(48000);
 AudioResampler breathDown(1./3);
 std::vector<float> breathVad;breathVad.reserve(512);
 std::array<float,5> previousEnvironment{};bool environmentConfigured=false;
 double compute=0,loopWall=0,inEnergy=0,outEnergy=0;size_t frames=0;int quiet=0;bool asleep=false;
 int capturePeakMs=0,outputPeakMs=0;long captureResyncs=0;voracle::backlog::BacklogPolicy backlogPolicy;
 while(!stop.load()){
  const auto loopStart=std::chrono::steady_clock::now();
#ifdef _WIN32
  // Sample the actual unread device bytes this frame (bytesAvailable); the
  // backlog policy at frame end uses it (see audio-backlog.hpp). Sampling
  // here covers frames where the userspace queue was already topped up.
  captureReadyBytes=int(reader->bytesAvailable());
  while(captureQueue.size()<480&&!stop){
   // Read one 10 ms device chunk, downmix to mono, resample to 48 kHz.
   qint64 got=0;
   while(got<raw.size()&&!stop){
    auto n=reader->read(raw.data()+got,raw.size()-got);
    if(n<0||input.error()!=QAudio::NoError||input.state()==QAudio::StoppedState)throw AudioDeviceError("Audio capture failed");
    got+=n;
    if(!n){  // Nothing readable yet: block on readiness, not 1 ms polling.
     QCoreApplication::processEvents(QEventLoop::AllEvents,2);
     if(!reader->waitForReadyRead(2))QThread::msleep(1);
    }
   }
   if(stop)break;
   for(size_t i=0;i<mono.size();i++){mono[i]=0;for(int c=0;c<inf.channelCount();c++)mono[i]+=inf.normalizedSampleValue(raw.constData()+i*inf.bytesPerFrame()+c*inf.bytesPerSample());mono[i]/=inf.channelCount();}
   captureRate.push(mono.data(),mono.size(),captureQueue.appendBuffer());
  }
  // Instrument the actual unread backlog left after the previous frame's
  // top-up reads plus what accumulated during processing: bytesAvailable is
  // the device truth, captureQueue is the 48 kHz userspace remainder.
  captureReadyBytes=int(reader->bytesAvailable());
  if(stop)break;captureQueue.pop(x.data(),480);

#else
  if(pa_simple_read(input.get(),x.data(),sizeof(x),&err)<0)throw AudioDeviceError(pa_strerror(err));
#endif
  auto t=std::chrono::steady_clock::now();
  const bool preOn=live.preEnabled.load(),postOn=live.postEnabled.load();
  if(preOn&&!prevPre)preNoise.reset(rnnoise_create(nullptr));
  if(postOn&&!prevPost)postNoise.reset(rnnoise_create(nullptr));
  prevPre=preOn;prevPost=postOn;
  const int shiftNow=std::clamp(voicePitch+live.addedPitch.load(),-12,12);
  {
   const auto [g0,g1]=inputGainRamp.frame(clampLive(live.inputGain.load(),0,2),.25f);
   for(size_t i=0;i<x.size();++i){const float g=g0+(g1-g0)*float(i)/float(x.size());x[i]=std::clamp(x[i]*g,-1.f,1.f);}
  }
  if(preOn)noise(preNoise.get(),x,preStrengthRamp.frame(clampLive(live.preStrength.load(),0,1),.18f).second);
  {
   const auto [m0,m1]=enhanceMix.frame(live.enhance.load()?1.f:0.f,.65f);
   for(size_t i=0;i<x.size();++i){
    float v=x[i];hp=.98958f*(hp+v-prev);prev=v;lp+=.23033f*(hp-lp);
    const float enh=inputAgc.apply(hp+.35f*(hp-lp));
    v+=(enh-v)*(m0+(m1-m0)*float(i)/float(x.size()));x[i]=v;inEnergy+=v*v;
   }
  }
  down.push(x.data(),x.size(),captured.appendBuffer());
  while(captured.size()>=160){
   captured.pop(frame.data(),160);
   double energy=0;for(float v:frame)energy+=v*v;
   quiet=energy/160<1e-7?std::min(quiet+1,31):0;
   if(quiet>30){if(!asleep){engine.reset();up.reset();pending.clear();asleep=true;}}
   else{asleep=false;auto y=engine.push(frame.data(),shiftNow);if(!y.empty())up.push(y.data(),y.size(),pending.appendBuffer());}
  }
  z.fill(0);if(pending.size()>=480){pending.pop(z.data(),480);}
  if(postOn)noise(postNoise.get(),z,postStrengthRamp.frame(clampLive(live.postStrength.load(),0,1),.18f).second);
  {
   const auto [m0,m1]=outputAgcMix.frame(live.outputAgc.load()?1.f:0.f,.65f);
   for(size_t i=0;i<z.size();++i){const float raw=z[i];const float agced=outputAgc.apply(raw);z[i]=raw+(agced-raw)*(m0+(m1-m0)*float(i)/float(z.size()));}
  }
  {
   const bool breathOn=live.breathEnabled.load();
   if(breathOn&&!prevBreath){breathGate.reset();breathDown.reset();breathVad.clear();}
   if(breathOn||breathGate.active()){
    breathVad.clear();breathDown.push(z.data(),z.size(),breathVad);
    breathGate.process(z.data(),z.size(),breathVad.data(),breathVad.size(),breathOn,clampLive(live.breathAttenuationDb.load(),0,40));
   }
   prevBreath=breathOn;
  }
  if(effect){
   const std::array<float,5> settings{float(env.volume.load()),float(env.gain.load()),float(env.intensity.load()),float(env.hp.load()),float(env.lp.load())};
   if(!environmentConfigured||settings!=previousEnvironment){effect->adjust(settings[0],settings[1],settings[2],settings[3],settings[4]);previousEnvironment=settings;environmentConfigured=true;}
   effect->render(z.data(),z.size());
  }
  {
   const auto [g0,g1]=outputGainRamp.frame(clampLive(live.outputGain.load(),0,2),.25f);
   for(size_t i=0;i<z.size();++i){const float g=g0+(g1-g0)*float(i)/float(z.size());z[i]=std::clamp(z[i]*g,-.98f,.98f);outEnergy+=z[i]*z[i];}
  }
  compute+=std::chrono::duration<double>(std::chrono::steady_clock::now()-t).count();++frames;
#ifdef _WIN32
  playQueue.clear();playRate.push(z.data(),z.size(),playQueue);
  encoded.resize(outf.bytesForFrames(int(playQueue.size())));
  for(size_t i=0;i<playQueue.size();i++)for(int c=0;c<outf.channelCount();c++){
   char* p=encoded.data()+i*outf.bytesPerFrame()+c*outf.bytesPerSample();float v=std::clamp(playQueue[i],-1.f,1.f);
   switch(outf.sampleFormat()){case QAudioFormat::Float: {float t=v;memcpy(p,&t,4);break;}case QAudioFormat::Int16:{int16_t t=int16_t(v*32767);memcpy(p,&t,2);break;}case QAudioFormat::Int32:{int32_t t=int32_t(double(v)*2147483647);memcpy(p,&t,4);break;}case QAudioFormat::UInt8:*p=char((v+1)*127.5f);break;default:throw std::runtime_error("Unsupported output format");}
  }
  qint64 sent=0;while(sent<encoded.size()&&!stop){auto n=writer->write(encoded.constData()+sent,encoded.size()-sent);if(n<0||(output.error()!=QAudio::NoError&&output.error()!=QAudio::UnderrunError)||output.state()==QAudio::StoppedState)throw AudioDeviceError("Audio playback failed");sent+=n;if(!n){QCoreApplication::processEvents(QEventLoop::AllEvents,2);if(!writer->waitForBytesWritten(2))QThread::msleep(1);}}
  // Output occupancy at this sample (Qt: size minus free bytes).
  outputPeakMs=std::max(outputPeakMs,int(voracle::backlog::outputBacklogMs(qint64(writer->bytesFree()),qint64(output.bufferSize()),outputBytesPerSecond)));
  // Peak this frame before any drain below can hide it.
  capturePeakMs=std::max(capturePeakMs,int(voracle::backlog::captureBacklogMs(captureReadyBytes,captureBytesPerSecond)+qint64(captureQueue.size())*1000/48000));
  // Conservative capture resync (see audio-backlog.hpp): only on excessive
  // backlog. Drain the device, drop queued audio, reset engine/resamplers
  // so the next frame starts live instead of replaying stale speech.
  if(backlogPolicy.excessive(captureReadyBytes,captureBytesPerSecond,qint64(captureQueue.size()))){
   ++captureResyncs;
   captureReadyBytes=int(reader->bytesAvailable());  // re-sample before draining
   if(captureReadyBytes>0)reader->skip(captureReadyBytes);  // documented QIODevice discard
   captureQueue.clear();captured.clear();pending.clear();
   captureRate.reset();down.reset();up.reset();engine.reset();
   breathGate.reset();breathDown.reset();breathVad.clear();
   quiet=0;asleep=false;
   captureReadyBytes=int(reader->bytesAvailable());
  }
  // The shared report line below emits compute/loopWall/backlog peaks.

#else
  if(pa_simple_write(output.get(),z.data(),sizeof(z),&err)<0)throw AudioDeviceError(pa_strerror(err));
#endif
  loopWall+=std::chrono::duration<double>(std::chrono::steady_clock::now()-loopStart).count();
  // Report line (see main.cpp message): RTF stays compute-only (compute/
  // 1 s over 100 frames). Loop wall time is always reported; the Windows
  // Qt path additionally passes capture/output backlog peaks and the
  // resync count (see the Windows block above; zero on Linux, where
  // pa_simple reads block and bytesAvailable does not exist).
  if(frames%100==0){report(compute,10*std::log10(std::max(inEnergy/48000,1e-12)),10*std::log10(std::max(outEnergy/48000,1e-12)),loopWall,capturePeakMs,outputPeakMs,captureResyncs);compute=loopWall=0;capturePeakMs=outputPeakMs=0;inEnergy=outEnergy=0;}
 }
}
