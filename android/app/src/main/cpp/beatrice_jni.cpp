#include <jni.h>
#include <memory>
#include <stdexcept>
#include <vector>
#include "stream.hpp"

namespace {
void fail(JNIEnv* env, const char* message) {
    if (!env->ExceptionCheck())
        env->ThrowNew(env->FindClass("java/lang/IllegalStateException"), message);
}
beatrice::Stream& stream(jlong handle) {
    if (!handle) throw std::invalid_argument("Closed Beatrice stream");
    return *reinterpret_cast<beatrice::Stream*>(handle);
}
}
extern "C" JNIEXPORT jlong JNICALL
Java_com_fox3000foxy_voracle_engine_NativeBeatrice_create(JNIEnv* env, jobject, jstring path, jint speaker) {
    if (!path) { fail(env, "Missing model path"); return 0; }
    const char* chars = env->GetStringUTFChars(path, nullptr);
    if (!chars) return 0;
    try {
        std::filesystem::path dir(chars);
        env->ReleaseStringUTFChars(path, chars);
        chars = nullptr;
        return reinterpret_cast<jlong>(new beatrice::Stream(dir, speaker));
    } catch (const std::exception& e) {
        if (chars) env->ReleaseStringUTFChars(path, chars);
        fail(env, e.what());
        return 0;
    }
}
extern "C" JNIEXPORT jfloatArray JNICALL
Java_com_fox3000foxy_voracle_engine_NativeBeatrice_process(JNIEnv* env, jobject, jlong handle, jfloatArray input, jint pitch) {
    try {
        if (!input) throw std::invalid_argument("Missing audio");
        const auto n = env->GetArrayLength(input);
        if (n <= 0 || n % 160 || n > 5120 || pitch < -12 || pitch > 12)
            throw std::invalid_argument("Invalid audio block or pitch");
        std::vector<float> samples(n);
        env->GetFloatArrayRegion(input, 0, n, samples.data());
        if (env->ExceptionCheck()) return nullptr;
        auto out = stream(handle).push_batch(samples.data(), n / 160, pitch);
        auto result = env->NewFloatArray(static_cast<jsize>(out.size()));
        if (result && !out.empty()) env->SetFloatArrayRegion(result, 0, out.size(), out.data());
        return result;
    } catch (const std::exception& e) { fail(env, e.what()); return nullptr; }
}
extern "C" JNIEXPORT void JNICALL
Java_com_fox3000foxy_voracle_engine_NativeBeatrice_destroy(JNIEnv*, jobject, jlong handle) {
    delete reinterpret_cast<beatrice::Stream*>(handle);
}
