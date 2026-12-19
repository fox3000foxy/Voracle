#include <jni.h>

#include "breath_gate.hpp"

extern "C" JNIEXPORT jlong JNICALL Java_com_fox3000foxy_voracle_audio_BreathGateNative_nativeCreate(
    JNIEnv*, jobject, jint rate) {
    return reinterpret_cast<jlong>(new BreathGate(rate));
}

extern "C" JNIEXPORT void JNICALL Java_com_fox3000foxy_voracle_audio_BreathGateNative_nativeDestroy(
    JNIEnv*, jobject, jlong handle) {
    delete reinterpret_cast<BreathGate*>(handle);
}

extern "C" JNIEXPORT void JNICALL Java_com_fox3000foxy_voracle_audio_BreathGateNative_nativeReset(
    JNIEnv*, jobject, jlong handle) {
    if (handle) reinterpret_cast<BreathGate*>(handle)->reset();
}

extern "C" JNIEXPORT jboolean JNICALL Java_com_fox3000foxy_voracle_audio_BreathGateNative_nativeProcess(
    JNIEnv* env, jobject, jlong handle, jfloatArray audio, jfloatArray vad16,
    jboolean enabled, jfloat attenuationDb) {
    if (!handle) return JNI_FALSE;
    auto* gate = reinterpret_cast<BreathGate*>(handle);
    const size_t audioLen = static_cast<size_t>(env->GetArrayLength(audio));
    const size_t vadLen = static_cast<size_t>(env->GetArrayLength(vad16));
    // Critical sections: no JNI calls inside, no allocation by the gate.
    float* audioData = static_cast<float*>(env->GetPrimitiveArrayCritical(audio, nullptr));
    const float* vadData = static_cast<const float*>(env->GetPrimitiveArrayCritical(vad16, nullptr));
    if (audioData && vadData) {
        gate->process(audioData, audioLen, vadData, vadLen,
                      enabled == JNI_TRUE, attenuationDb);
    }
    if (vadData) env->ReleasePrimitiveArrayCritical(vad16, const_cast<float*>(vadData), JNI_ABORT);
    if (audioData) env->ReleasePrimitiveArrayCritical(audio, audioData, 0);
    return gate->active() ? JNI_TRUE : JNI_FALSE;
}
