// Real-library backend bench vs the private PipeWire session:
//  A) PulseAudio simple API (current) -> pipewire-pulse null sink
//  B) miniaudio default (PulseAudio backend) -> same null sink
//  C) miniaudio forced ALSA backend -> ALSA (pipewire-alsa) default
//  D) native PipeWire pw_stream -> output to the null sink node
// Workload: 10 s of 48 kHz mono float32. Metrics: wall time, client CPU,
// pacing error (callback/frame cadence), first-frame latency proxy.
#define MINIAUDIO_IMPLEMENTATION
#include <alsa/asoundlib.h>
#include <pulse/simple.h>
#include <pulse/error.h>
#include <pipewire/pipewire.h>
#include "spa-0.2/spa/param/audio/format-utils.h"
#include "spa-0.2/spa/param/audio/raw.h"
#include "spa-0.2/spa/utils/result.h"

#define MA_NO_DEVICEIO
#include "miniaudio.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <thread>

static long long nowUs() {
    return std::chrono::duration_cast<std::chrono::microseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}
static long long cpuUs() {
    struct timespec ts {};
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
    return ts.tv_sec * 1000000LL + ts.tv_nsec / 1000;
}
static void fillTone(float *buf, std::size_t n, std::size_t absolute) {
    for (std::size_t i = 0; i < n; ++i)
        buf[i] = float(0.5 * std::sin(2 * M_PI * 440.0 * double(absolute + i) / 48000.0));
}

// ---------- A: Pulse simple ----------
static int benchPulse(const char *sink) {
    pa_sample_spec spec{PA_SAMPLE_FLOAT32NE, 48000, 1};
    pa_buffer_attr attr{(uint32_t)-1, 480 * 4 * 35, (uint32_t)-1, 480 * 4, 480 * 4};
    int err = 0;
    pa_simple *out = pa_simple_new(nullptr, "VoracleBench", PA_STREAM_PLAYBACK,
                                   sink && *sink ? sink : nullptr, "Bench", &spec, nullptr,
                                   &attr, &err);
    if (!out) { std::printf("pulse: open failed %s\n", pa_strerror(err)); return 1; }
    const long long t0 = nowUs(), c0 = cpuUs();
    float frame[480];
    std::size_t total = 0;
    long long maxBlock = 0;
    for (int f = 0; f < 1000; ++f) {
        fillTone(frame, 480, total);
        const long long b0 = nowUs();
        if (pa_simple_write(out, frame, sizeof(frame), &err) < 0) break;
        maxBlock = std::max(maxBlock, nowUs() - b0);
        total += 480;
    }
    pa_simple_drain(out, &err);
    const long long wall = nowUs() - t0, cpu = cpuUs() - c0;
    std::printf("pulse(simple)  wall=%.2fs cpu=%.1fms maxBlock=%.1fms frames=%zu\n",
                wall / 1e6, cpu / 1000.0, maxBlock / 1000.0, total / 480);
    pa_simple_free(out);
    return 0;
}

// ---------- B/C: miniaudio ----------
static void maCallback(ma_device *dev, void *out, const void *in, ma_uint32 frames) {
    (void)in;
    auto *st = static_cast<std::size_t *>(dev->pUserData);
    float *dst = static_cast<float *>(out);
    const std::size_t total = *st;
    for (ma_uint32 i = 0; i < frames; ++i)
        dst[i] = float(0.5 * std::sin(2 * M_PI * 440.0 * double(total + i) / 48000.0));
    *st += frames;
    (void)dev;
}

static int benchMiniaudio(const char *label, const ma_backend *backends, ma_uint32 nBackends) {
    ma_device_config cfg = ma_device_config_init(ma_device_type_playback);
    cfg.playback.format = ma_format_f32;
    cfg.playback.channels = 1;
    cfg.sampleRate = 48000;
    cfg.dataCallback = maCallback;
    cfg.periodSizeInFrames = 480;
    std::size_t state = 0;
    cfg.pUserData = &state;
    ma_device dev{};
    ma_result rc;
    if (backends) {
        ma_context_config cctx = ma_context_config_init();
        rc = ma_device_init_ex(backends, nBackends, &cctx, &cfg, &dev);
    } else {
        rc = ma_device_init(nullptr, &cfg, &dev);
    }
    if (rc != MA_SUCCESS) {
        std::printf("miniaudio %s: init failed rc=%d\n", label, int(rc));
        return 1;
    }
    std::printf("miniaudio %s: backend=%s period=%u\n", label,
                ma_get_backend_name(dev.pContext->backend), dev.playback.internalPeriodSizeInFrames);
    const long long t0 = nowUs(), c0 = cpuUs();
    rc = ma_device_start(&dev);
    if (rc != MA_SUCCESS) { std::printf("miniaudio %s: start failed %d\n", label, int(rc)); ma_device_uninit(&dev); return 1; }
    std::this_thread::sleep_for(std::chrono::seconds(10));
    ma_device_stop(&dev);
    const long long wall = nowUs() - t0, cpu = cpuUs() - c0;
    const double expected = 480000.0;
    std::printf("miniaudio %s wall=%.2fs cpu=%.1fms framesProduced=%zu (%.1f%% of realtime)\n",
                label, wall / 1e6, cpu / 1000.0, state, 100.0 * double(state) / expected);
    ma_device_uninit(&dev);
    return 0;
}

// ---------- D: native PipeWire pw_stream ----------
struct PwState {
    pw_stream *stream = nullptr;
    std::atomic<std::size_t> frames{0};
    std::atomic<long long> firstAt{-1};
    long long t0 = 0;
};

static void pwProcess(void *data) {
    auto *st = static_cast<PwState *>(data);
    struct pw_buffer *b = pw_stream_dequeue_buffer(st->stream);
    if (!b) return;
    struct spa_data *d = &b->buffer->datas[0];
    const std::size_t frames = d->maxsize / sizeof(float);
    float *dst = static_cast<float *>(d->data);
    const std::size_t total = st->frames.load();
    if (frames > 0 && st->firstAt.load() < 0) st->firstAt.store(nowUs());
    fillTone(dst, frames, total);
    d->chunk->offset = 0;
    d->chunk->stride = sizeof(float);
    d->chunk->size = uint32_t(frames * sizeof(float));
    st->frames.fetch_add(frames);
    pw_stream_queue_buffer(st->stream, b);
}

static int benchPipeWire(const char *target) {
    pw_init(nullptr, nullptr);
    struct pw_thread_loop *loop = pw_thread_loop_new("voracle-bench", nullptr);
    if (!loop) { std::printf("pw: no loop\n"); return 1; }
    PwState st;
    struct pw_properties *props = pw_properties_new(nullptr, nullptr);
    pw_properties_set(props, PW_KEY_MEDIA_TYPE, "Audio");
    pw_properties_set(props, PW_KEY_MEDIA_CATEGORY, "Playback");
    pw_properties_set(props, PW_KEY_MEDIA_ROLE, "Music");
    pw_properties_set(props, PW_KEY_APP_NAME, "VoracleBench");
    if (target && *target) pw_properties_set(props, PW_KEY_TARGET_OBJECT, target);
    struct pw_stream_events events{};
    events.version = PW_VERSION_STREAM_EVENTS;
    events.process = pwProcess;
    struct pw_stream *stream = pw_stream_new_simple(
        pw_thread_loop_get_loop(loop), "VoracleBench", props, &events, &st);
    st.stream = stream;
    if (!stream) { std::printf("pw: stream_new failed\n"); pw_thread_loop_destroy(loop); return 1; }
    struct spa_audio_info info{};
    info.media_type = SPA_MEDIA_TYPE_audio;
    info.media_subtype = SPA_MEDIA_SUBTYPE_raw;
    info.info.raw.format = SPA_AUDIO_FORMAT_F32;
    info.info.raw.rate = 48000;
    info.info.raw.channels = 1;
    info.info.raw.position[0] = SPA_AUDIO_CHANNEL_MONO;
    uint8_t buffer[1024];
    struct spa_pod_builder b = SPA_POD_BUILDER_INIT(buffer, sizeof(buffer));
    struct spa_pod *pod = spa_format_audio_build(&b, SPA_PARAM_EnumFormat, &info);
    if (!pod) {
        std::printf("pw: no format pod\n");
        pw_stream_destroy(stream);
        pw_thread_loop_destroy(loop);
        return 1;
    }
    const struct spa_pod *params[1] = {pod};
    int rc = pw_stream_connect(stream, PW_DIRECTION_OUTPUT, PW_ID_ANY,
                               static_cast<enum pw_stream_flags>(PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS),
                               params, 1);
    if (rc < 0) { std::printf("pw: connect failed %d (%s)\n", rc, spa_strerror(rc)); pw_stream_destroy(stream); pw_thread_loop_destroy(loop); return 1; }
    rc = pw_thread_loop_start(loop);
    if (rc < 0) { std::printf("pw: loop start failed %d\n", rc); pw_stream_destroy(stream); pw_thread_loop_destroy(loop); return 1; }
    const long long t0 = nowUs(), c0 = cpuUs();
    st.t0 = t0;
    double latencyMs = -1;
    std::this_thread::sleep_for(std::chrono::seconds(10));
    const long long wall = nowUs() - t0, cpu = cpuUs() - c0;
    if (st.firstAt.load() >= 0) latencyMs = double(st.firstAt.load() - t0) / 1000.0;
    std::printf("pipewire(native) wall=%.2fs cpu=%.1fms firstFrameAfter=%.1fms frames=%zu (%.1f%% realtime)\n",
                wall / 1e6, cpu / 1000.0, latencyMs, st.frames.load(),
                100.0 * double(st.frames.load()) / 480000.0);
    // pw_stream_destroy must run with the thread loop locked/acquired.
    pw_thread_loop_lock(loop);
    pw_stream_destroy(stream);
    pw_thread_loop_unlock(loop);
    pw_thread_loop_stop(loop);
    pw_thread_loop_destroy(loop);
    pw_deinit();
    return 0;
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    int fails = 0;
    fails += benchPulse("voracle_null");
    fails += benchMiniaudio("pulse(default)", nullptr, 0);
    {
        const ma_backend alsa[] = {ma_backend_alsa};
        fails += benchMiniaudio("alsa-forced", alsa, 1);
    }
    fails += benchPipeWire("voracle_null");
    return fails ? 1 : 0;
}
