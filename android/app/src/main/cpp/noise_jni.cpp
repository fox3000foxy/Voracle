#include <jni.h>
#include <cstdint>
#include <algorithm>
#include "rnnoise.h"
extern "C" JNIEXPORT jlong JNICALL Java_com_fox3000foxy_voracle_audio_RnNoise_create(JNIEnv*, jobject) {
    return reinterpret_cast<jlong>(rnnoise_create(nullptr));
}
extern "C" JNIEXPORT void JNICALL Java_com_fox3000foxy_voracle_audio_RnNoise_destroy(JNIEnv*, jobject, jlong p) {
    if (p) rnnoise_destroy(reinterpret_cast<DenoiseState*>(p));
}
extern "C" JNIEXPORT void JNICALL Java_com_fox3000foxy_voracle_audio_RnNoise_frame(JNIEnv* env, jobject, jlong p, jfloatArray a) {
    if (!p || env->GetArrayLength(a) != 480) return;
    float x[480], y[480];
    env->GetFloatArrayRegion(a, 0, 480, x);
    for (auto& v : x) v *= 32768.f;
    rnnoise_process_frame(reinterpret_cast<DenoiseState*>(p), y, x);
    for (auto& v : y) v = std::clamp(v / 32768.f, -1.f, 1.f);
    env->SetFloatArrayRegion(a, 0, 480, y);
}
