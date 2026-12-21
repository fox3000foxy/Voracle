#pragma once
// Native PipeWire backend for the live path (opt-in, VORACLE_LINUX_PIPEWIRE).
//
// No PulseAudio compatibility layer: two pw_streams (capture + playback)
// talk to the PipeWire daemon directly. RT callbacks only copy samples
// into/out of preallocated SpscAudioRing buffers (no allocation, no
// locks, no syscalls beyond the daemon's own buffer handoff):
//   capture process(): dequeue -> downmix to mono float -> ring (drop+count on overflow)
//   playback process(): ring -> dequeue buffer (silence+count on underrun)
// The conversion loop in live.hpp waits on the rings with 1 ms polls
// (interruptible by the stop flag), exactly like the Pulse simple-API
// blocking reads it replaces. Device selection uses PW_KEY_TARGET_OBJECT
// with the node name; empty = daemon default. Hotplug/disconnect arrives
// as stream state Error/Disconnected -> error_ flag -> AudioDeviceError
// -> the existing recovery loop restarts the session.
//
// Format is negotiated explicitly (F32/48k/mono); the daemon converts if
// the device differs. Capture downmix takes channel 0 of whatever was
// negotiated (stride-correct). Buffers use daemon defaults (quantum);
// latency is therefore the daemon quantum, measured in the bench.
#include "spsc_audio_ring.h"

#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>
#include <spa/param/audio/raw.h>
#include <spa/pod/builder.h>
#include <spa/utils/result.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>

// AudioDeviceError is used by throw sites below; live.hpp defines it
// before including this header (include order is load-bearing).

namespace voracle::pipewire_backend {

struct PipeWireStreams {
    voracle::audio::SpscAudioRing captureRing{48000};
    voracle::audio::SpscAudioRing playbackRing{48000};
    std::atomic<bool> error_{false};
    std::atomic<unsigned long long> capOverruns_{0}, playUnderruns_{0};
    std::atomic<int> captureState_{0}, playbackState_{0};  // pw_stream_state

    struct Impl {
        pw_thread_loop *loop = nullptr;
        pw_stream *stream = nullptr;  // per-record stream (this record)
        // pw_stream_new_simple REFERENCES the events struct (spa_hook does
        // not copy it), so it must outlive the stream: heap-allocate it in
        // the record and free it in stop() after pw_stream_destroy.
        pw_stream_events events{};
        pw_stream *capture = nullptr;
        pw_stream *playback = nullptr;
        Impl *captureRec = nullptr;
        Impl *playbackRec = nullptr;
        PipeWireStreams *self = nullptr;
        bool captureStream = true;
    };
    Impl *impl_ = nullptr;

    PipeWireStreams() = default;
    ~PipeWireStreams() { stop(); }
    PipeWireStreams(const PipeWireStreams &) = delete;
    PipeWireStreams &operator=(const PipeWireStreams &) = delete;

    void open(const std::string &sourceNode, const std::string &sinkNode,
              const std::string &inputName, const std::string &outputName,
              const std::atomic<bool> &stop) {
        static std::once_flag initOnce;
        std::call_once(initOnce, [] { pw_init(nullptr, nullptr); });
        impl_ = new Impl();
        impl_->self = this;
        impl_->loop = pw_thread_loop_new("voracle", nullptr);
        if (!impl_->loop) failOpen("pw_thread_loop_new failed");
        impl_->capture = makeStream(true, sourceNode, inputName);
        impl_->playback = makeStream(false, sinkNode, outputName);
        if (!impl_->capture || !impl_->playback) failOpen("pw_stream_new failed");
        if (!connectStream(impl_->capture, true) || !connectStream(impl_->playback, false))
            failOpen("pw_stream_connect failed");
        if (pw_thread_loop_start(impl_->loop) < 0) failOpen("pw_thread_loop_start failed");
        // Wait (bounded) until both streams leave Connecting/Unconnected.
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (std::chrono::steady_clock::now() < deadline) {
            if (stop.load()) failOpen("stopped while opening audio devices");
            const int cs = captureState_.load(), ps = playbackState_.load();
            const bool cOk = cs == PW_STREAM_STATE_STREAMING || cs == PW_STREAM_STATE_PAUSED;
            const bool pOk = ps == PW_STREAM_STATE_STREAMING || ps == PW_STREAM_STATE_PAUSED;
            if (cOk && pOk) return;
            if (error_.load()) failOpen("PipeWire stream error while opening");
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        failOpen("timed out opening PipeWire streams");
    }

    void stop() {
        if (!impl_) return;
        if (impl_->loop) {
            // Stop the loop first (no callbacks in flight), then destroy
            // streams under the lock. Destroying first crashed inside
            // pw_impl_node_set_state on the loop thread: it processed
            // queued registry events against half-torn-down streams.
            pw_thread_loop_lock(impl_->loop);
            if (impl_->capture) pw_stream_disconnect(impl_->capture);
            if (impl_->playback) pw_stream_disconnect(impl_->playback);
            pw_thread_loop_unlock(impl_->loop);
            pw_thread_loop_stop(impl_->loop);
            pw_thread_loop_lock(impl_->loop);
            if (impl_->capture) pw_stream_destroy(impl_->capture);
            if (impl_->playback) pw_stream_destroy(impl_->playback);
            impl_->capture = impl_->playback = nullptr;
            pw_thread_loop_unlock(impl_->loop);
            pw_thread_loop_destroy(impl_->loop);
            impl_->loop = nullptr;
        }
        delete impl_->captureRec;
        delete impl_->playbackRec;
        impl_->captureRec = impl_->playbackRec = nullptr;
        delete impl_;
        impl_ = nullptr;
    }

    bool failed() const { return error_.load(); }
    unsigned long long overruns() const { return capOverruns_.load(); }
    unsigned long long underruns() const { return playUnderruns_.load(); }

    bool readFrame(float *dst, const std::atomic<bool> &stop) {
        while (!stop.load()) {
            if (error_.load()) return false;
            if (captureRing.available() >= 480) {
                captureRing.read(dst, 480);
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return false;
    }
    bool writeFrame(const float *src, const std::atomic<bool> &stop) {
        while (!stop.load()) {
            if (error_.load()) return false;
            if (playbackRing.free_space() >= 480) {
                playbackRing.write(src, 480);
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return false;
    }

private:
    [[noreturn]] void failOpen(const char *what) {
        stop();
        throw AudioDeviceError(what);
    }

    static void onState(void *data, enum pw_stream_state oldState, enum pw_stream_state state,
                        const char *error) {
        (void)oldState; (void)error;
        // data is the per-stream Impl record (self + direction flag).
        auto *impl = static_cast<Impl *>(data);
        PipeWireStreams *s = impl->self;
        if (impl->captureStream)
            s->captureState_.store(int(state));
        else
            s->playbackState_.store(int(state));
        if (state == PW_STREAM_STATE_ERROR || state == PW_STREAM_STATE_UNCONNECTED)
            s->error_.store(true);
    }

    static void onCaptureProcess(void *data) {
        auto *impl = static_cast<Impl *>(data);
        PipeWireStreams *self = impl->self;
        struct pw_buffer *b = pw_stream_dequeue_buffer(impl->stream);
        if (!b) return;
        struct spa_data *d = &b->buffer->datas[0];
        if (d->data && d->chunk->size > 0) {
            const uint32_t stride = d->chunk->stride ? d->chunk->stride : sizeof(float);
            const std::size_t frames = d->chunk->size / stride;
            if (frames > 0) {
                // Downmix to channel 0 into a stack scratch (<= quantum).
                // Quantum is daemon-sized (typically <=1024); guard large
                // buffers by chunking through the ring directly.
                const float *pcm = static_cast<const float *>(d->data) + d->chunk->offset / sizeof(float);
                if (stride == sizeof(float)) {
                    const std::size_t w = self->captureRing.write(pcm, frames);
                    if (w < frames) self->capOverruns_.fetch_add(frames - w);
                } else {
                    // Strided (multi-channel): copy channel 0 in chunks so
                    // no large stack buffer is needed.
                    float scratch[480];
                    std::size_t done = 0;
                    while (done < frames) {
                        const std::size_t m = std::min<std::size_t>(480, frames - done);
                        for (std::size_t i = 0; i < m; ++i)
                            scratch[i] = pcm[(done + i) * (stride / sizeof(float))];
                        const std::size_t w = self->captureRing.write(scratch, m);
                        if (w < m) self->capOverruns_.fetch_add(m - w);
                        done += m;
                    }
                }
            }
        }
        pw_stream_queue_buffer(impl->stream, b);
    }

    static void onPlaybackProcess(void *data) {
        auto *impl = static_cast<Impl *>(data);
        PipeWireStreams *self = impl->self;
        struct pw_buffer *b = pw_stream_dequeue_buffer(impl->stream);
        if (!b) return;
        struct spa_data *d = &b->buffer->datas[0];
        if (d->data) {
            const uint32_t stride = d->chunk->stride ? d->chunk->stride : sizeof(float);
            const std::size_t channels = stride / sizeof(float);
            const std::size_t frames = d->maxsize / stride;
            float *pcm = static_cast<float *>(d->data) + d->chunk->offset / sizeof(float);
            if (channels == 1) {
                const std::size_t got = self->playbackRing.read(pcm, frames);
                if (got < frames) {
                    std::memset(pcm + got, 0, (frames - got) * sizeof(float));
                    self->playUnderruns_.fetch_add(frames - got);
                }
            } else {
                // Upmix mono to negotiated channels.
                float scratch[480];
                std::size_t done = 0;
                while (done < frames) {
                    const std::size_t m = std::min<std::size_t>(480, frames - done);
                    const std::size_t got = self->playbackRing.read(scratch, m);
                    if (got < m) {
                        std::memset(scratch + got, 0, (m - got) * sizeof(float));
                        self->playUnderruns_.fetch_add(m - got);
                    }
                    for (std::size_t i = 0; i < m; ++i)
                        for (std::size_t ch = 0; ch < channels; ++ch)
                            pcm[(done + i) * channels + ch] = scratch[i];
                    done += m;
                }
            }
            d->chunk->offset = 0;
            d->chunk->stride = stride;
            d->chunk->size = uint32_t(frames * stride);
        }
        pw_stream_queue_buffer(impl->stream, b);
    }

    pw_stream *makeStream(bool capture, const std::string &node, const std::string &desc) {
        struct pw_properties *props = pw_properties_new(nullptr, nullptr);
        pw_properties_set(props, PW_KEY_MEDIA_TYPE, "Audio");
        pw_properties_set(props, PW_KEY_MEDIA_CATEGORY, "Capture");
        pw_properties_set(props, PW_KEY_MEDIA_ROLE, "Music");
        pw_properties_set(props, PW_KEY_APP_NAME, capture ? "Voracle (capture)" : "Voracle (playback)");
        pw_properties_set(props, PW_KEY_NODE_DESCRIPTION, desc.c_str());
        if (!node.empty()) pw_properties_set(props, PW_KEY_TARGET_OBJECT, node.c_str());
        auto *rec = new Impl();
        rec->loop = impl_->loop;
        rec->self = this;
        rec->captureStream = capture;
        rec->events.version = PW_VERSION_STREAM_EVENTS;
        rec->events.state_changed = &PipeWireStreams::onState;
        rec->events.process = capture ? &PipeWireStreams::onCaptureProcess
                                      : &PipeWireStreams::onPlaybackProcess;
        pw_stream *stream = pw_stream_new_simple(pw_thread_loop_get_loop(impl_->loop),
                                                 capture ? "VoracleCapture" : "VoraclePlayback",
                                                 props, &rec->events, rec);
        rec->stream = stream;  // callbacks may fire before impl_->* is set
        if (!stream) {
            delete rec;
            return nullptr;
        }
        // Keep the record alive with the stream; freed in stop() by
        // walking both records (stored on impl_).
        capture ? (impl_->capture = stream, impl_->captureRec = rec)
                : (impl_->playback = stream, impl_->playbackRec = rec);
        return stream;
    }

    bool connectStream(pw_stream *stream, bool capture) {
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
        if (!pod) return false;
        const struct spa_pod *params[1] = {pod};
        const int rc = pw_stream_connect(
            stream, capture ? PW_DIRECTION_INPUT : PW_DIRECTION_OUTPUT, PW_ID_ANY,
            static_cast<enum pw_stream_flags>(PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS),
            params, 1);
        return rc >= 0;
    }

};

}  // namespace voracle::pipewire_backend
