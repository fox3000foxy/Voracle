// Linux audio backend bench: PulseAudio simple API (current, via
// pipewire-pulse null sink) vs ALSA (null PCM + real hw:0).
// Identical workload: 10 s of 48kHz mono float32 in 10 ms frames (480
// samples), measuring wall time, blocking behavior, reported latency
// and client CPU. Deterministic synthetic signal.
#include <alsa/asoundlib.h>
#include <pulse/simple.h>
#include <pulse/error.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

static long long now_us() {
    return std::chrono::duration_cast<std::chrono::microseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

static void fillTone(float *buf, std::size_t n, std::size_t absolute) {
    for (std::size_t i = 0; i < n; ++i)
        buf[i] = float(0.5 * std::sin(2 * M_PI * 440.0 * double(absolute + i) / 48000.0));
}

static int benchPulse(const char *sink) {
    pa_sample_spec spec{PA_SAMPLE_FLOAT32NE, 48000, 1};
    pa_buffer_attr attr{(uint32_t)-1, 480 * 4 * 35, (uint32_t)-1, 480 * 4, 480 * 4};
    int err = 0;
    pa_simple *out = pa_simple_new(nullptr, "VoracleBench", PA_STREAM_PLAYBACK,
                                   sink && *sink ? sink : nullptr, "Bench", &spec, nullptr,
                                   &attr, &err);
    if (!out) {
        std::printf("pulse: open failed: %s\n", pa_strerror(err));
        return 1;
    }
    const long long t0 = now_us();
    long long cpu0 = 0;
    {
        struct timespec ts {};
        clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
        cpu0 = ts.tv_sec * 1000000LL + ts.tv_nsec / 1000;
    }
    float frame[480];
    std::size_t total = 0;
    long long maxBlockUs = 0;
    for (int f = 0; f < 1000; ++f) {
        fillTone(frame, 480, total);
        const long long b0 = now_us();
        if (pa_simple_write(out, frame, sizeof(frame), &err) < 0) {
            std::printf("pulse: write failed: %s\n", pa_strerror(err));
            break;
        }
        const long long blk = now_us() - b0;
        if (blk > maxBlockUs) maxBlockUs = blk;
        total += 480;
    }
    pa_simple_drain(out, &err);
    const long long wallUs = now_us() - t0;
    long long cpu1 = 0;
    {
        struct timespec ts {};
        clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
        cpu1 = ts.tv_sec * 1000000LL + ts.tv_nsec / 1000;
    }
    long long lat = 0;
    int neg = 0;
    const int64_t l = pa_simple_get_latency(out, &neg);
    if (l >= 0) lat = (long long)l;
    std::printf("pulse sink=%s: wall=%.2fs (%.1f%% realtime) cpu=%.1fms maxBlock=%.2fms latency=%lldus frames=%zu\n",
                sink && *sink ? sink : "(default)", wallUs / 1e6,
                100.0 * double(wallUs) / 1e7, (cpu1 - cpu0) / 1000.0, maxBlockUs / 1000.0,
                (long long)lat, total / 480);
    pa_simple_free(out);
    return 0;
}

static int benchAlsa(const char *dev, const char *label) {
    snd_pcm_t *pcm = nullptr;
    int rc = snd_pcm_open(&pcm, dev, SND_PCM_STREAM_PLAYBACK, 0);
    if (rc < 0) {
        std::printf("alsa %s: open failed: %s\n", label, snd_strerror(rc));
        return 1;
    }
    snd_pcm_hw_params_t *hw = nullptr;
    snd_pcm_hw_params_alloca(&hw);
    snd_pcm_hw_params_any(pcm, hw);
    snd_pcm_hw_params_set_access(pcm, hw, SND_PCM_ACCESS_RW_INTERLEAVED);
    snd_pcm_hw_params_set_format(pcm, hw, SND_PCM_FORMAT_FLOAT_LE);
    unsigned rate = 48000;
    snd_pcm_hw_params_set_rate_near(pcm, hw, &rate, nullptr);
    snd_pcm_hw_params_set_channels(pcm, hw, 1);
    snd_pcm_uframes_t period = 480, buffer = 4800;
    snd_pcm_hw_params_set_period_size_near(pcm, hw, &period, nullptr);
    snd_pcm_hw_params_set_buffer_size_near(pcm, hw, &buffer);
    rc = snd_pcm_hw_params(pcm, hw);
    if (rc < 0) {
        std::printf("alsa %s: hw_params failed: %s (rate=%u)\n", label, snd_strerror(rc), rate);
        snd_pcm_close(pcm);
        return 1;
    }
    rc = snd_pcm_prepare(pcm);
    if (rc < 0) {
        std::printf("alsa %s: prepare failed: %s\n", label, snd_strerror(rc));
        snd_pcm_close(pcm);
        return 1;
    }
    const long long t0 = now_us();
    long long cpu0 = 0;
    {
        struct timespec ts {};
        clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
        cpu0 = ts.tv_sec * 1000000LL + ts.tv_nsec / 1000;
    }
    float frame[480];
    std::size_t total = 0;
    long long maxBlockUs = 0;
    snd_pcm_sframes_t delayFrames = 0;
    for (int f = 0; f < 1000; ++f) {
        fillTone(frame, 480, total);
        const long long b0 = now_us();
        snd_pcm_sframes_t w = snd_pcm_writei(pcm, frame, 480);
        if (w < 0) {
            w = snd_pcm_recover(pcm, int(w), 0);
            if (w < 0) {
                std::printf("alsa %s: write failed: %s\n", label, snd_strerror(int(w)));
                break;
            }
            w = snd_pcm_writei(pcm, frame, 480);
        }
        const long long blk = now_us() - b0;
        if (blk > maxBlockUs) maxBlockUs = blk;
        total += 480;
        if (f == 999) {
            snd_pcm_sframes_t d = 0;
            if (snd_pcm_delay(pcm, &d) == 0) delayFrames = d;
        }
    }
    snd_pcm_drain(pcm);
    const long long wallUs = now_us() - t0;
    long long cpu1 = 0;
    {
        struct timespec ts {};
        clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
        cpu1 = ts.tv_sec * 1000000LL + ts.tv_nsec / 1000;
    }
    std::printf("alsa %s dev=%s rate=%u: wall=%.2fs (%.1f%% realtime) cpu=%.1fms maxBlock=%.2fms delayFrames=%lld (%.1fms) frames=%zu\n",
                label, dev, rate, wallUs / 1e6, 100.0 * double(wallUs) / 1e7,
                (cpu1 - cpu0) / 1000.0, maxBlockUs / 1000.0, (long long)delayFrames,
                double(delayFrames) * 1000.0 / 48000.0, total / 480);
    snd_pcm_close(pcm);
    return 0;
}

int main(int argc, char **argv) {
    int fails = 0;
    const char *sink = argc > 1 ? argv[1] : "voracle_null";
    fails += benchPulse(sink);
    fails += benchAlsa("null", "null-pcm");
    fails += benchAlsa("hw:0", "real-hw");
    return fails ? 1 : 0;
}
