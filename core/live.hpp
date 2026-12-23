#pragma once
// Desktop live conversion path: capture -> gain/enhance -> downsample ->
// Beatrice -> upsample -> post-noise/AGC -> optional environment renderer
// -> playback. Runs on the AudioWorker thread (see main.cpp); the UI only
// ferries settings through EnvironmentControls atomics and status reports.
//
// Background (window occluded) latency: the loop is paced by device reads
// and playback writes, so it must never block long or accumulate stale
// capture. Windows: ScopedAudioThreadPriority (win32-thread-priority.hpp)
// opts this thread out of MMCSS/power throttling for the session, and
// capture/render are native WASAPI shared-mode streams (windows-wasapi.hpp:
// endpoint mix format, packet release, silent/discontinuity handling).
// The capture backlog is sampled every frame (queued WASAPI packets plus
// the 48 kHz queue) and the output occupancy + loop wall time are
// instrumented separately from compute RTF (see audio-backlog.hpp); an
// excessive backlog resyncs (drain + reset) instead of chasing stale
// audio. The `stage` callback reports opening-audio (0) vs loading-models
// (1) so the UI status can tell a slow device open from slow model loads.
#include "audio-queue.hpp"
#include "audio-backlog.hpp"
#include "breath_gate.hpp"
#include "live-settings.hpp"
#include "audio-pipeline.hpp"
#include "stream.hpp"
#include "startup-timing.hpp"
#include "latency-trace.hpp"
#include "win32-thread-priority.hpp"
#include "environment_renderer.h"
// A capture/playback device or stream failure (disconnect, busy device,
// backend error): retryable by the AudioWorker recovery loop. Anything
// else (model loading, environment rendering) stays a plain
// std::runtime_error and ends the session without retries. Defined before
// the backend headers because live-pipewire.hpp throws it.
struct AudioDeviceError : std::runtime_error { using std::runtime_error::runtime_error; };
// The endpoint vanished/reset mid-session (WASAPI
// AUDCLNT_E_DEVICE_INVALIDATED): the recovery loop parks on the device
// instead of spending retry budget (see captureLoop in main.cpp).
struct AudioDeviceGone : AudioDeviceError { using AudioDeviceError::AudioDeviceError; };

#ifdef _WIN32
#include "windows-wasapi.hpp"
#elif defined(VORACLE_LINUX_PIPEWIRE)
#include "live-pipewire.hpp"
#elif defined(VORACLE_LINUX_ALSA)
#include <alsa/asoundlib.h>
#else
#include <pulse/simple.h>
#include <pulse/error.h>
#endif
#include <rnnoise.h>
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <cmath>
#include <functional>
#include <chrono>
#include <algorithm>
#include <stdexcept>
#include <string>
#include <vector>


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
inline void liveAudio(const std::string& models,int speaker,int voicePitch,LiveSettings& live,int bufferMs,const std::string& source,const std::string& sink,std::atomic<bool>& stop,EnvironmentControls& env,const std::function<void(double,double,double,double,long,long,long)>& report,const std::function<void(int)>& stage=[](int){},std::string inputName="Microphone",std::string outputName="Converted audio"){
 // Windows worker-thread scheduling help (scoped; no-op elsewhere): MMCSS
 // registration on this thread, execution-speed + timer-resolution
 // throttling opt-outs, all reverted/raised when the session ends. Called
 // on the AudioWorker thread that runs this loop, never from the UI thread.
 voracle::win32::ScopedAudioThreadPriority threadPriority;
 voracle::latency::Snapshot latSnap; latSnap.bufferMsRequested=bufferMs;
 // Benchmark-only pipeline modes (VORACLE_BENCH_MODE, off by default;
 // production behavior is unchanged when unset): "passthrough" copies
 // capture to render (transport only), "resample" additionally runs the
 // fixed-rate resamplers without Beatrice, "breath" runs the full chain
 // with the breath gate forced on. Used by tools/cable-latency-bench.py
 // causal measurements; never set in production.
 enum class BenchMode { Normal, Passthrough, ResampleOnly, BreathForced };
 BenchMode benchMode = BenchMode::Normal;
 if(const char *bm = std::getenv("VORACLE_BENCH_MODE")){
  if(std::string(bm)=="passthrough")benchMode=BenchMode::Passthrough;
  else if(std::string(bm)=="resample")benchMode=BenchMode::ResampleOnly;
  else if(std::string(bm)=="breath")benchMode=BenchMode::BreathForced;
 }
 const bool benchActive = benchMode!=BenchMode::Normal;
 const bool traceDyn = voracle::latency::enabled() || benchActive;
#ifdef _WIN32
 // Native WASAPI shared-mode streams (windows-wasapi.hpp) -- no Qt
 // Multimedia anywhere on this path. Endpoint activation takes the
 // *selected* endpoint id (UTF-8 MMDevice id from native enumeration;
 // friendly names still accepted for selections stored by older builds);
 // an empty selection is the system default (eMultimedia). A named device
 // that is no longer present throws WasapiError below and is surfaced as
 // AudioDeviceError -- never a silent fallback to a different device.
 // Opt-in stage timing (VORACLE_STARTUP_TIMING) marks each open stage so a
 // stall after resolution (model construction, first frames) is visible.
 stage(0);  // opening audio devices (UI status, before models load)
 voracle::startup::timer().mark("wasapi-open-begin");
 voracle::wasapi::CaptureStream capture;
 voracle::wasapi::RenderStream render;
 // `stage(0)` (opening audio) precedes the opens; both opens throw
 // WasapiError on failure, converted at the bottom of this block.
 try {
  capture.open(source,&stop);
  voracle::startup::timer().mark("wasapi-capture-opened");
  const std::uint32_t requestedFrames = std::uint32_t(std::max(bufferMs,10)) * capture.format().sampleRate / 1000;
  render.open(sink,&stop,requestedFrames);
 } catch(const voracle::wasapi::WasapiError& e) {
  if(e.kind==voracle::wasapi::WasapiErrorKind::Invalidated)throw AudioDeviceGone(e.what());
  // An undecodable mix format cannot be fixed by reopening: surface
  // it as a plain (fatal) runtime error instead of burning retries.
  if(e.kind==voracle::wasapi::WasapiErrorKind::UnsupportedFormat)throw std::runtime_error(e.what());
  throw AudioDeviceError(e.what());
 }
 voracle::startup::timer().mark("wasapi-render-opened");
 const auto& inf=capture.format();
 const auto& outf=render.format();
 latSnap.backend="wasapi";
 latSnap.capturePeriodMs=capture.defaultPeriodMs();
 latSnap.renderPeriodMs=render.defaultPeriodMs();
 latSnap.enginePeriodMs=capture.enginePeriodMs();
 latSnap.engineFundamentalMs=capture.periods().fundamentalMs;
 latSnap.engineMinMs=capture.periods().minMs;
 latSnap.engineCurrentMs=capture.periods().currentMs;
 latSnap.renderEngineCurrentMs=render.periods().currentMs;
 latSnap.engineMaxMs=capture.periods().maxMs;
 latSnap.engineDefaultFrames=capture.periods().defaultFrames;
 latSnap.engineFundamentalFrames=capture.periods().fundamentalFrames;
 latSnap.engineMinFrames=capture.periods().minFrames;
 latSnap.engineMaxFrames=capture.periods().maxFrames;
 latSnap.captureStreamLatencyMs=capture.periods().streamLatencyMs;
 latSnap.renderStreamLatencyMs=render.periods().streamLatencyMs;
 latSnap.captureGrantedFrames=capture.periods().grantedBufferFrames;
 latSnap.renderGrantedFrames=render.periods().grantedBufferFrames;
 latSnap.client3=capture.client3Used();
 latSnap.captureEventDriven=capture.eventDriven();
 latSnap.renderEventDriven=render.eventDriven();
 if(outf.sampleRate>0)latSnap.renderBufferMs=double(render.bufferFrameCount())*1000.0/double(outf.sampleRate);
 // A render edge case WASAPI permits but the loop cannot pace: zero rates
 // are already rejected by the format decoder; guard the divisions anyway.
 if(inf.sampleRate==0||outf.sampleRate==0)throw AudioDeviceError("Audio device unavailable");
 AudioResampler captureRate=AudioResampler::deviceRate(48000./double(inf.sampleRate)),playRate=AudioResampler::deviceRate(double(outf.sampleRate)/48000.);
 AudioQueue captureQueue(2048);std::vector<float> playQueue;
 playQueue.reserve(2048);
 // Backlog instrumentation (see audio-backlog.hpp): device bytes are the
 // queued WASAPI frames at each endpoint's mix rate; the 48 kHz userspace
 // queue is sampled per frame.
 const std::int64_t captureBytesPerSecond=inf.bytesPerSecond(),outputBytesPerSecond=outf.bytesPerSecond();
 std::int64_t captureReadyBytes=0;  // unread device bytes as of last sample (0 until first read)
 std::vector<float> packetMono;
 voracle::wasapi::CaptureStream::Packet packet;
#elif defined(VORACLE_LINUX_PIPEWIRE)
 // Native PipeWire backend (opt-in, VORACLE_LINUX_PIPEWIRE=ON): push
 // model with SPSC rings; no PulseAudio compatibility layer involved.
 voracle::pipewire_backend::PipeWireStreams pwStreams;
 pwStreams.open(source,sink,inputName,outputName,stop);
 latSnap.backend="pipewire";
#elif defined(VORACLE_LINUX_ALSA)
 // ALSA backend (opt-in, VORACLE_LINUX_ALSA=ON): direct device access
 // without PulseAudio/PipeWire-pulse. Buffers mirror the Pulse attr
 // (period = one 10 ms frame, buffer = bufferMs).
 int err=0;
 struct AlsaPcm {
  snd_pcm_t* pcm=nullptr;
  ~AlsaPcm(){if(pcm)snd_pcm_close(pcm);}
 };
 auto alsaOpen=[&](const std::string& dev,bool capture){
  std::string name=dev.empty()?"default":dev;
  AlsaPcm holder;
  int rc=snd_pcm_open(&holder.pcm,name.c_str(),capture?SND_PCM_STREAM_CAPTURE:SND_PCM_STREAM_PLAYBACK,0);
  if(rc<0)throw AudioDeviceError(std::string("ALSA open failed: ")+snd_strerror(rc));
  snd_pcm_hw_params_t* hw=nullptr;
  snd_pcm_hw_params_alloca(&hw);
  snd_pcm_hw_params_any(holder.pcm,hw);
  snd_pcm_hw_params_set_access(holder.pcm,hw,SND_PCM_ACCESS_RW_INTERLEAVED);
  snd_pcm_hw_params_set_format(holder.pcm,hw,SND_PCM_FORMAT_FLOAT_LE);
  unsigned rate=48000;
  snd_pcm_hw_params_set_rate_near(holder.pcm,hw,&rate,nullptr);
  if(rate!=48000)throw AudioDeviceError("ALSA device does not support 48 kHz");
  snd_pcm_hw_params_set_channels(holder.pcm,hw,1);
  snd_pcm_uframes_t period=480,buffer=std::max<snd_pcm_uframes_t>(480,std::uint32_t(bufferMs)*48/10);
  snd_pcm_hw_params_set_period_size_near(holder.pcm,hw,&period,nullptr);
  snd_pcm_hw_params_set_buffer_size_near(holder.pcm,hw,&buffer);
  rc=snd_pcm_hw_params(holder.pcm,hw);
  if(rc<0)throw AudioDeviceError(std::string("ALSA hw_params failed: ")+snd_strerror(rc));
  rc=snd_pcm_prepare(holder.pcm);
  if(rc<0)throw AudioDeviceError(std::string("ALSA prepare failed: ")+snd_strerror(rc));
  if(!capture){rc=snd_pcm_start(holder.pcm);if(rc<0)throw AudioDeviceError(std::string("ALSA start failed: ")+snd_strerror(rc));}
  return holder;
 };
 AlsaPcm alsaInput=alsaOpen(source,true),alsaOutput=alsaOpen(sink,false);
 latSnap.backend="alsa";
 latSnap.capturePeriodMs=latSnap.renderPeriodMs=latSnap.captureBufferMs=latSnap.renderBufferMs=double(bufferMs);
#else
 pa_sample_spec spec{PA_SAMPLE_FLOAT32NE,48000,1};
 int err=0;
 pa_buffer_attr attr{(uint32_t)-1,static_cast<uint32_t>(480*4*bufferMs/10),(uint32_t)-1,480*4,480*4};
 using Pulse=std::unique_ptr<pa_simple,decltype(&pa_simple_free)>;
 Pulse input(pa_simple_new(nullptr,"Voracle",PA_STREAM_RECORD,source.empty()?nullptr:source.c_str(),inputName.c_str(),&spec,nullptr,&attr,&err),pa_simple_free);
 if(!input)throw AudioDeviceError(pa_strerror(err));
 Pulse output(pa_simple_new(nullptr,"Voracle",PA_STREAM_PLAYBACK,sink.empty()?nullptr:sink.c_str(),outputName.c_str(),&spec,nullptr,&attr,&err),pa_simple_free);
 if(!output)throw AudioDeviceError(pa_strerror(err));
 latSnap.backend="pulseaudio";
 latSnap.capturePeriodMs=latSnap.renderPeriodMs=latSnap.captureBufferMs=latSnap.renderBufferMs=double(bufferMs);
#endif
 using Noise=std::unique_ptr<DenoiseState,decltype(&rnnoise_destroy)>;
 // Both RNNoise states always exist so toggling never allocates from the
 // audio callback path beyond the rare enable-edge recreate below (fresh
 // state instead of resurrecting a stale one).
 Noise preNoise(rnnoise_create(nullptr),rnnoise_destroy),postNoise(rnnoise_create(nullptr),rnnoise_destroy);
 // Models load after the audio endpoints are open (see stage(1) below):
 // the UI can now distinguish "Opening audio devices..." from the actual
 // model construction, which is the remaining potentially slow step.
 stage(1);  // loading models
 voracle::startup::timer().mark("models-load-begin");
 beatrice::Stream engine(models,speaker);
 voracle::startup::timer().mark("models-loaded");
 std::unique_ptr<voracle::audio::EnvironmentRenderer> effect;
 if(!env.path.empty()){
  effect=std::make_unique<voracle::audio::EnvironmentRenderer>(env.voice,env.ambience,env.lowpass,48000);
  if(!effect->start(env.path))throw std::runtime_error("Cannot start environmental audio");
 }
 std::array<float,480> x{},z{};std::array<float,160> frame{};
 AudioQueue pending(960),captured(640);AudioResampler down=AudioResampler::down48to16(),up=AudioResampler::up24to48();
 voracle::pipeline::NoiseStage preStage,postStage;
 auto noise=[&](voracle::pipeline::NoiseStage& stage,DenoiseState* state,std::array<float,480>& v,float strength){stage.apply(state,v.data(),v.size(),strength);};
 voracle::pipeline::EnhanceState enhanceState;
 Agc outputAgc(.10f);
 // Hot-setting smoothing state (audio thread only). Frame coefficients are
 // for the 10 ms frame rate of this loop: gains settle in ~40 ms, mixes in
 // ~20 ms, RNNoise strengths in ~50 ms.
 FrameRamp inputGainRamp,outputGainRamp,preStrengthRamp,postStrengthRamp,enhanceMix,outputAgcMix;
 bool prevPre=false,prevPost=false,prevBreath=false;
 BreathGate breathGate(48000);
 AudioResampler breathDown=AudioResampler::down48to16();
 latSnap.breathDelaySamples=breathGate.delaySamples();
#if defined(VORACLE_R8BRAIN_FIXED)
 latSnap.down48to16Latency=down.latencySamples();
 latSnap.up24to48Latency=up.latencySamples();
 latSnap.breathDownLatency=breathDown.latencySamples();
#endif
 voracle::latency::reportSnapshot(latSnap);
 std::vector<float> breathVad;breathVad.reserve(512);
 std::array<float,5> previousEnvironment{};bool environmentConfigured=false;
 double compute=0,loopWall=0,inEnergy=0,outEnergy=0;size_t frames=0;int quiet=0;bool asleep=false;
 int capturePeakMs=0,outputPeakMs=0;long captureResyncs=0;voracle::backlog::BacklogPolicy backlogPolicy;
 // Dynamic latency trace accumulators (audio thread only; emitted at
 // most once per 500 frames to stderr, stack-buffer formatted, no
 // allocation). Queue occupancy is the userspace remainder at frame
 // pop; device occupancy comes from the per-frame backlog samples.
 double dynCapQSumMs=0,dynCapDevSumMs=0,dynRenderSumMs=0,dynComputeSumMs=0,dynLoopSumMs=0;
 long dynFrames=0,dynUnderruns=0;
 // Resync attribution + sample provenance (trace only).
 long dynResyncDisc=0,dynResyncBacklog=0,dynDiscPackets=0;
 long long dynDroppedDevFrames=0,dynDroppedQueueSamples=0;
 long long dynCapDevFrames=0,dynCap48Samples=0,dynDownIn=0,dynDownOut=0;
 long long dynEngineIn=0,dynEngineOut=0,dynUpOut=0,dynRendered48=0;
 double dynMaxTotalMs=0;
 while(!stop.load()){
  const auto loopStart=std::chrono::steady_clock::now();
#ifdef _WIN32
  // Top up the userspace queue; the device backlog is sampled once
  // after the reads below, before the frame-end policy reads it.
  while(captureQueue.size()<480&&!stop){
   // Consume whole WASAPI packets (released on every path inside
   // readPacket), downmixed to mono and resampled to 48 kHz. Silent
   // packets arrive as zeros; a discontinuity folds into the resync
   // policy below (drain + reset once, like an excessive backlog).
   std::string packetError;
   if(!capture.readPacket(packetMono,packet,packetError)){
    if(stop)break;
    if(capture.deviceInvalidated())throw AudioDeviceGone(packetError.empty()?"Audio capture device gone":packetError);
    throw AudioDeviceError(packetError.empty()?"Audio capture failed":packetError);
   }
   if(traceDyn)dynCapDevFrames+=packet.frames;
   if(!packetMono.empty()){
    const std::size_t before48=captureQueue.size();
    captureRate.push(packetMono.data(),packetMono.size(),captureQueue.appendBuffer());
    if(traceDyn)dynCap48Samples+=static_cast<long long>(captureQueue.size()-before48);
   }
   if(packet.discontinuity){
    if(traceDyn){
     ++dynDiscPackets;
     dynDroppedDevFrames+=capture.drain();
     dynDroppedQueueSamples+=static_cast<long long>(captureQueue.size()+captured.size()+pending.size());
    } else capture.drain();
    captureQueue.clear();captured.clear();pending.clear();
    captureRate.reset();down.reset();up.reset();engine.reset();
    breathGate.reset();breathDown.reset();breathVad.clear();
    quiet=0;asleep=false;
    ++captureResyncs;
    if(traceDyn)++dynResyncDisc;
    captureReadyBytes=std::int64_t(capture.queuedFrames())*inf.blockAlign;
    break;
   }
   // A packet that yields no 48 kHz samples (tiny/silent) still counts as
   // progress; the loop re-checks the queue size and stop flag.
  }
  // Instrument the actual unread backlog left after top-up reads plus what
  // accumulated during processing: queued device frames are the truth,
  // captureQueue is the 48 kHz userspace remainder.
  captureReadyBytes=std::int64_t(capture.queuedFrames())*inf.blockAlign;
  if(stop)break;
  if(captureQueue.size()<480)continue;
  captureQueue.pop(x.data(),480);

#elif defined(VORACLE_LINUX_PIPEWIRE)
  if(!pwStreams.readFrame(x.data(),stop))break;
#elif defined(VORACLE_LINUX_ALSA)
  {
   snd_pcm_sframes_t got=snd_pcm_readi(alsaInput.pcm,x.data(),480);
   if(got<0){got=snd_pcm_recover(alsaInput.pcm,int(got),0);if(got>=0)got=snd_pcm_readi(alsaInput.pcm,x.data(),480);}
   if(got!=480)throw AudioDeviceError(std::string("ALSA capture failed: ")+snd_strerror(int(got)));
  }
#else
  if(pa_simple_read(input.get(),x.data(),sizeof(x),&err)<0)throw AudioDeviceError(pa_strerror(err));
#endif
  auto t=std::chrono::steady_clock::now();
  const bool preOn=live.preEnabled.load(),postOn=live.postEnabled.load();
  if(benchMode==BenchMode::Passthrough||benchMode==BenchMode::ResampleOnly){
   // Benchmark transport: identity copy (plus the fixed resamplers in
   // ResampleOnly mode, whose output is discarded after pacing counts
   // are updated so queueing matches the converted path's first stage).
   if(benchMode==BenchMode::ResampleOnly){
    if(traceDyn)dynDownIn+=static_cast<long long>(x.size());
    {
     const std::size_t beforeDown=captured.size();
     down.push(x.data(),x.size(),captured.appendBuffer());
     if(traceDyn)dynDownOut+=static_cast<long long>(captured.size()-beforeDown);
    }
    while(captured.size()>=160)captured.pop(frame.data(),160);
   }
   z=x;
   compute+=std::chrono::duration<double>(std::chrono::steady_clock::now()-t).count();++frames;
  } else {
  if(preOn&&!prevPre){preNoise.reset(rnnoise_create(nullptr));preStage.reset();}
  if(postOn&&!prevPost){postNoise.reset(rnnoise_create(nullptr));postStage.reset();}
  prevPre=preOn;prevPost=postOn;
  const int shiftNow=std::clamp(voicePitch+live.addedPitch.load(),-12,12);
  {
   const auto [g0,g1]=inputGainRamp.frame(clampLive(live.inputGain.load(),0,2),.25f);
   voracle::pipeline::applyGainRamp(x.data(),x.size(),g0,g1,-1.f,1.f);
  }
  if(preOn)noise(preStage,preNoise.get(),x,preStrengthRamp.frame(clampLive(live.preStrength.load(),0,1),.18f).second);
  {
   const auto [m0,m1]=enhanceMix.frame(live.enhance.load()?1.f:0.f,.65f);
   {const float beforeEnergy=enhanceState.inEnergy;voracle::pipeline::applyEnhance(x.data(),x.size(),m0,m1,enhanceState);inEnergy+=enhanceState.inEnergy-beforeEnergy;}
  }
  if(traceDyn)dynDownIn+=static_cast<long long>(x.size());
  {
   const std::size_t beforeDown=captured.size();
   down.push(x.data(),x.size(),captured.appendBuffer());
   if(traceDyn)dynDownOut+=static_cast<long long>(captured.size()-beforeDown);
  }
  while(captured.size()>=160){
   captured.pop(frame.data(),160);
   double energy=0;for(float v:frame)energy+=v*v;
   quiet=energy/160<1e-7?std::min(quiet+1,31):0;
   if(quiet>30){if(!asleep){engine.reset();up.reset();pending.clear();asleep=true;}}
   else{
    asleep=false;
    if(traceDyn)dynEngineIn+=160;
    auto y=engine.push(frame.data(),shiftNow);
    if(!y.empty()){
     if(traceDyn)dynEngineOut+=static_cast<long long>(y.size());
     const std::size_t beforeUp=pending.size();
     up.push(y.data(),y.size(),pending.appendBuffer());
     if(traceDyn)dynUpOut+=static_cast<long long>(pending.size()-beforeUp);
    }
   }
  }
  if((long)pending.size()<480)++dynUnderruns;
  z.fill(0);if(pending.size()>=480){pending.pop(z.data(),480);}
  if(postOn)noise(postStage,postNoise.get(),z,postStrengthRamp.frame(clampLive(live.postStrength.load(),0,1),.18f).second);
  {
   const auto [m0,m1]=outputAgcMix.frame(live.outputAgc.load()?1.f:0.f,.65f);
   voracle::pipeline::applyOutputAgc(z.data(),z.size(),m0,m1,outputAgc);
  }
  {
   const bool breathOn=benchMode==BenchMode::BreathForced?true:live.breathEnabled.load();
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
   voracle::pipeline::applyGainRamp(z.data(),z.size(),g0,g1,-.98f,.98f);
   for(float v:z)outEnergy+=v*v;
  }
  compute+=std::chrono::duration<double>(std::chrono::steady_clock::now()-t).count();++frames;
  }  // bench passthrough/resample branch
#ifdef _WIN32
  if(traceDyn)dynRendered48+=static_cast<long long>(z.size());
  playQueue.clear();playRate.push(z.data(),z.size(),playQueue);
  // Write the whole resampled frame across WASAPI render buffers: each
  // call is bounded by (buffer - padding) inside writeFrames, and the
  // remainder waits in interruptible 1 ms slices (no busy loop). The
  // mono->mix-format encoding happens inside writeFrames (see
  // windows-wasapi-format.hpp).
  {
   std::size_t sent=0;
   while(sent<playQueue.size()&&!stop){
    std::string writeError;
    const long written=render.writeFrames(playQueue.data()+sent,playQueue.size()-sent,writeError);
    if(written<0){
     if(render.deviceInvalidated())throw AudioDeviceGone(writeError.empty()?"Audio playback device gone":writeError);
     throw AudioDeviceError(writeError.empty()?"Audio playback failed":writeError);
    }
    sent+=std::size_t(written);
    if(written==0){
     if(!voracle::wasapi::sleepInterruptible(&stop,1))break;
    }
   }
  }
  // Output occupancy at this sample (device padding vs buffer size).
  {
   const std::int64_t freeBytes=(render.bufferBytes()-std::int64_t(render.queuedFrames())*outf.blockAlign);
   outputPeakMs=std::max(outputPeakMs,int(voracle::backlog::outputBacklogMs(freeBytes,render.bufferBytes(),outputBytesPerSecond)));
  }
  // Peak this frame before any drain below can hide it.
  capturePeakMs=std::max(capturePeakMs,int(voracle::backlog::captureBacklogMs(captureReadyBytes,captureBytesPerSecond)+std::int64_t(captureQueue.size())*1000/48000));
  // Conservative capture resync (see audio-backlog.hpp): only on excessive
  // backlog. Drain the device, drop queued audio, reset engine/resamplers
  // so the next frame starts live instead of replaying stale speech.
  if(backlogPolicy.excessive(captureReadyBytes,captureBytesPerSecond,std::int64_t(captureQueue.size()))){
   ++captureResyncs;
   if(traceDyn)++dynResyncBacklog;
   captureReadyBytes=std::int64_t(capture.queuedFrames())*inf.blockAlign;  // re-sample before draining
   if(traceDyn){
    dynDroppedDevFrames+=capture.drain();  // release every queued packet (backlog resync)
    dynDroppedQueueSamples+=static_cast<long long>(captureQueue.size()+captured.size()+pending.size());
   } else capture.drain();  // release every queued packet (backlog resync)
   captureQueue.clear();captured.clear();pending.clear();
   captureRate.reset();down.reset();up.reset();engine.reset();
   breathGate.reset();breathDown.reset();breathVad.clear();
   quiet=0;asleep=false;
   captureReadyBytes=std::int64_t(capture.queuedFrames())*inf.blockAlign;
  }
  // The shared report line below emits compute/loopWall/backlog peaks.

#elif defined(VORACLE_LINUX_PIPEWIRE)
  if(!pwStreams.writeFrame(z.data(),stop))break;
#elif defined(VORACLE_LINUX_ALSA)
  {
   snd_pcm_sframes_t put=snd_pcm_writei(alsaOutput.pcm,z.data(),480);
   if(put<0){put=snd_pcm_recover(alsaOutput.pcm,int(put),0);if(put>=0)put=snd_pcm_writei(alsaOutput.pcm,z.data(),480);}
   if(put!=480)throw AudioDeviceError(std::string("ALSA playback failed: ")+snd_strerror(int(put)));
  }
#else
  if(pa_simple_write(output.get(),z.data(),sizeof(z),&err)<0)throw AudioDeviceError(pa_strerror(err));
#endif
  {
   const double frameWall=std::chrono::duration<double>(std::chrono::steady_clock::now()-loopStart).count();
   if(traceDyn){
#ifdef _WIN32
    dynCapQSumMs+=double(captureQueue.size())*1000.0/48000.0;
    dynCapDevSumMs+=double(captureReadyBytes)*1000.0/double(std::max<std::int64_t>(captureBytesPerSecond,1));
    dynRenderSumMs+=double(render.queuedFrames())*1000.0/48000.0;
    {
     const double totMs=double(captureReadyBytes)*1000.0/double(std::max<std::int64_t>(captureBytesPerSecond,1))
                        + double(captureQueue.size())*1000.0/48000.0;
     if(totMs>dynMaxTotalMs)dynMaxTotalMs=totMs;
    }
#endif
    dynComputeSumMs+=std::chrono::duration<double>(std::chrono::steady_clock::now()-t).count();
    dynLoopSumMs+=frameWall;
    ++dynFrames;
    if(frames%500==0&&dynFrames>0){
     std::uint64_t clockPos=0,clockQpc=0;bool haveClock=false;
#ifdef _WIN32
     haveClock=capture.clockSample(clockPos,clockQpc);
#endif
     char linebuf[1024];
     std::snprintf(linebuf,sizeof(linebuf),
       "[voracle-latency-dyn] mode=%s frames=%ld underruns=%ld resyncs=%ld "
       "capQ=%.2fms capDev=%.2fms render=%.2fms computeMs=%.3f wallMs=%.3f clockPos=%llu clockQpc=%llu "
       "resyncDisc=%ld resyncBacklog=%ld discPkts=%ld droppedDev=%lld droppedQ=%lld maxTotalMs=%.1f "
       "capDevFr=%lld cap48=%lld downIn=%lld downOut=%lld engIn=%lld engOut=%lld upOut=%lld rendered48=%lld\n",
       benchMode==BenchMode::Passthrough?"passthrough":benchMode==BenchMode::ResampleOnly?"resample":benchMode==BenchMode::BreathForced?"breath":"full",
       (long)frames,dynUnderruns,captureResyncs,
       dynCapQSumMs/dynFrames,dynCapDevSumMs/dynFrames,dynRenderSumMs/dynFrames,
       dynComputeSumMs*1000.0/dynFrames,dynLoopSumMs*1000.0/dynFrames,
       (unsigned long long)(haveClock?clockPos:0),(unsigned long long)(haveClock?clockQpc:0),
       dynResyncDisc,dynResyncBacklog,dynDiscPackets,
       dynDroppedDevFrames,dynDroppedQueueSamples,dynMaxTotalMs,
       dynCapDevFrames,dynCap48Samples,dynDownIn,dynDownOut,
       dynEngineIn,dynEngineOut,dynUpOut,dynRendered48);
     std::fputs(linebuf,stderr);
     std::fflush(stderr);
     dynCapQSumMs=dynCapDevSumMs=dynRenderSumMs=0;dynComputeSumMs=0;dynLoopSumMs=0;dynFrames=0;dynUnderruns=0;
     dynResyncDisc=dynResyncBacklog=dynDiscPackets=0;
     dynDroppedDevFrames=dynDroppedQueueSamples=0;dynMaxTotalMs=0;
     dynCapDevFrames=dynCap48Samples=dynDownIn=dynDownOut=0;
     dynEngineIn=dynEngineOut=dynUpOut=dynRendered48=0;
    }
   }
  }
  loopWall+=std::chrono::duration<double>(std::chrono::steady_clock::now()-loopStart).count();
  // Report line (see main.cpp message): RTF stays compute-only (compute/
  // 1 s over 100 frames). Loop wall time is always reported; the Windows
  // WASAPI path additionally passes capture/output backlog peaks and the
  // resync count (see the Windows block above; zero on Linux, where
  // pa_simple reads block and queued frames do not exist).
  if(frames%100==0){report(compute,10*std::log10(std::max(inEnergy/48000,1e-12)),10*std::log10(std::max(outEnergy/48000,1e-12)),loopWall,capturePeakMs,outputPeakMs,captureResyncs);compute=loopWall=0;capturePeakMs=outputPeakMs=0;inEnergy=outEnergy=0;enhanceState.inEnergy=0;}
 }
}
