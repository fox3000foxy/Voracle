#include "environment_renderer.h"
#include <jni.h>
#include <algorithm>
#include <cstdint>
#include <new>
#include <string>
using voracle::audio::EnvironmentRenderer;

extern "C" JNIEXPORT jlong JNICALL
Java_com_fox3000foxy_voracle_EnvironmentalEffects_nativeCreate(JNIEnv* env,jobject,
    jstring path,jfloat voice_gain_db,jfloat ambience_gain_db,jfloat lowpass_hz,jint sample_rate_hz){
  if(!path)return 0;
  const char* bytes=env->GetStringUTFChars(path,nullptr);
  if(!bytes)return 0;
  const std::string path_copy(bytes);
  env->ReleaseStringUTFChars(path,bytes);
  if(sample_rate_hz!=24000 && sample_rate_hz!=48000)return 0;
  auto* p=new(std::nothrow) EnvironmentRenderer(voice_gain_db,ambience_gain_db,lowpass_hz,sample_rate_hz);
  if(!p)return 0;
  if(!p->start(path_copy)){delete p;return 0;}
  return static_cast<jlong>(reinterpret_cast<std::uintptr_t>(p));
}
extern "C" JNIEXPORT void JNICALL
Java_com_fox3000foxy_voracle_EnvironmentalEffects_nativeProcess(JNIEnv* env,jobject,
    jlong handle,jfloatArray samples){
  if(!handle||!samples)return;
  auto* p=reinterpret_cast<EnvironmentRenderer*>(static_cast<std::uintptr_t>(handle));
  const auto count=static_cast<std::size_t>(env->GetArrayLength(samples));
  jfloat* data=env->GetFloatArrayElements(samples,nullptr);
  if(!data)return;
  p->render(data,count);
  env->ReleaseFloatArrayElements(samples,data,0);
}
extern "C" JNIEXPORT void JNICALL
Java_com_fox3000foxy_voracle_EnvironmentalEffects_nativeDestroy(JNIEnv*,jobject,jlong handle){
  auto* p=reinterpret_cast<EnvironmentRenderer*>(static_cast<std::uintptr_t>(handle));
  delete p;
}
extern "C" JNIEXPORT jlong JNICALL
Java_com_fox3000foxy_voracle_EnvironmentalEffects_nativeUnderflows(JNIEnv*,jobject,jlong handle){
  if(!handle)return 0;
  auto* p=reinterpret_cast<EnvironmentRenderer*>(static_cast<std::uintptr_t>(handle));
  return static_cast<jlong>(p->underflows());
}

extern "C" JNIEXPORT void JNICALL
Java_com_fox3000foxy_voracle_EnvironmentalEffects_nativeAdjust(JNIEnv*,jobject,jlong handle,jfloat a,jfloat v,jfloat w,jfloat hp,jfloat lp){
  if(handle)reinterpret_cast<EnvironmentRenderer*>(static_cast<std::uintptr_t>(handle))->adjust(a,v,w,hp,lp);
}
