#include <jni.h>
#include <array>
#include <memory>
#include <string>
#include "audio_dsp.hpp"
#include "voracle.h"
#include "pitch_shift.hpp"
#include "output_resampler.hpp"

namespace {
void fail(JNIEnv* env, const char* message) {
    env->ThrowNew(env->FindClass("java/lang/IllegalStateException"), message);
}

struct Stream {
    std::unique_ptr<voracle_handle, decltype(&voracle_destroy)> core;
    voracle::InputFilter inputFilter;
    voracle::NoiseFilter pre;
    voracle::NoiseFilter post;
    voracle::Gate gate;
    voracle::PitchShift pitch;
    OutputResampler resampler;
    float semitones = 0;
    int steps = 2;
    bool convert = true;
    bool preEnabled = true;
    bool postEnabled = false;

    Stream(const char* directory, const float* speaker, int rate)
        : core(voracle_create(directory, speaker, 1, stepsAtCreation), voracle_destroy), resampler(rate) {
        if (!core) throw std::runtime_error(voracle_last_error());
    }

    void set_output_rate(int rate) {
        OutputResampler replacement(rate); // Validate and build before touching the active state.
        resampler = std::move(replacement);
    }

    static constexpr int stepsAtCreation = 2;

    std::vector<float> process(std::vector<float> audio, int odeSteps, bool vc,
                               bool usePre, bool usePost, float preStrength, float postStrength, float newPitch) {
        if (steps != odeSteps || convert != vc) {
            if (voracle_configure(core.get(), odeSteps, 8, 4))
                throw std::runtime_error(voracle_last_error());
            steps = odeSteps;
            convert = vc;
            inputFilter.reset();
            gate.reset();
            post.reset();
            resampler.reset();
            pitch.reset(newPitch);
            semitones = newPitch;
        }
        if (semitones != newPitch) {
            if (semitones == 0) pitch.reset(newPitch);
            else if (newPitch != 0) pitch.set_pitch(newPitch);
            semitones = newPitch;
        }
        if (preEnabled != usePre) pre.reset();
        if (postEnabled != usePost) post.reset();
        preEnabled = usePre;
        postEnabled = usePost;
        gate.observe(audio);

        if (preEnabled) {
            pre.strength(preStrength);
            audio = pre.process(audio);
        }
        if (convert) {
            const auto low = inputFilter.process(audio);
            const float* output = nullptr;
            size_t count = 0;
            if (voracle_process(core.get(), low.data(), low.size(), &output, &count))
                throw std::runtime_error(voracle_last_error());
            std::vector<float> converted;
            if (count) converted.assign(output, output + count);
            if (semitones != 0) converted = pitch.process(converted);
            audio = voracle::upsample48(converted);
        }
        if (postEnabled) {
            post.strength(postStrength);
            audio = post.process(audio);
        }
        if (convert) gate.process(audio);
        audio = resampler.process(std::move(audio));
        for (auto& sample : audio) sample = std::clamp(sample, -1.0f, 1.0f);
        return audio;
    }
};
}

extern "C" JNIEXPORT jlong JNICALL
Java_com_fox3000foxy_voracle_ConversionService_open(
    JNIEnv* env, jclass, jstring path, jfloatArray target, jint rate
) {
    if (env->GetArrayLength(target) != 256) {
        fail(env, "Expected 256 target values");
        return 0;
    }
    std::array<float, 256> speaker;
    env->GetFloatArrayRegion(target, 0, speaker.size(), speaker.data());
    if (env->ExceptionCheck()) return 0;
    const char* directory = env->GetStringUTFChars(path, nullptr);
    if (!directory) return 0;
    try {
        auto stream = std::make_unique<Stream>(directory, speaker.data(), rate);
        env->ReleaseStringUTFChars(path, directory);
        return reinterpret_cast<jlong>(stream.release());
    } catch (const std::exception& error) {
        env->ReleaseStringUTFChars(path, directory);
        fail(env, error.what());
        return 0;
    }
}

extern "C" JNIEXPORT jfloatArray JNICALL
Java_com_fox3000foxy_voracle_ConversionService_convert(
    JNIEnv* env, jclass, jlong address, jfloatArray input, jint steps, jboolean voice,
    jboolean pre, jboolean post, jfloat preStrength, jfloat postStrength, jfloat pitch
) {
    constexpr jsize block = 960;
    if (env->GetArrayLength(input) != block) {
        fail(env, "Expected a block of 960 microphone samples");
        return nullptr;
    }
    std::vector<float> samples(block);
    env->GetFloatArrayRegion(input, 0, block, samples.data());
    if (env->ExceptionCheck()) return nullptr;
    try {
        auto output = reinterpret_cast<Stream*>(address)->process(
            std::move(samples), steps, voice, pre, post, preStrength, postStrength, pitch);
        auto result = env->NewFloatArray(static_cast<jsize>(output.size()));
        if (result && !output.empty()) env->SetFloatArrayRegion(result, 0,
            static_cast<jsize>(output.size()), output.data());
        return result;
    } catch (const std::exception& error) {
        fail(env, error.what());
        return nullptr;
    }
}

extern "C" JNIEXPORT void JNICALL
Java_com_fox3000foxy_voracle_ConversionService_close(JNIEnv*, jclass, jlong address) {
    delete reinterpret_cast<Stream*>(address);
}

extern "C" JNIEXPORT void JNICALL
Java_com_fox3000foxy_voracle_ConversionService_setOutputRate(
    JNIEnv* env, jclass, jlong address, jint rate) {
    try {
        reinterpret_cast<Stream*>(address)->set_output_rate(rate);
    } catch (const std::exception& error) {
        fail(env, error.what());
    }
}
