// LiveSettings + FrameRamp tests: smoothing behavior and lock-free
// concurrent access under a hot writer (mimics slider drags).
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <thread>

#include "live-settings.hpp"

static int failures = 0;
#define CHECK(cond, ...)                                       \
    do {                                                       \
        if (!(cond)) {                                         \
            ++failures;                                        \
            std::printf("FAIL %s:%d: ", __FILE__, __LINE__);   \
            std::printf(__VA_ARGS__);                          \
            std::printf("\n");                                 \
        }                                                      \
    } while (0)

static void testRamp() {
    FrameRamp r;
    auto [s0, e0] = r.frame(1.f, 0.25f);
    CHECK(s0 == 1.f && e0 == 1.f, "first frame must snap to target, got %g->%g", s0, e0);
    auto [s1, e1] = r.frame(0.f, 0.25f);
    CHECK(s1 == 1.f && e1 == 0.75f, "ramp frame 1: %g->%g", s1, e1);
    float prev = e1;
    for (int i = 0; i < 200; ++i) {
        auto [s, e] = r.frame(0.f, 0.25f);
        CHECK(s == prev && e < s && e >= 0.f, "ramp must decrease monotonically without overshoot");
        prev = e;
    }
    CHECK(prev < 1e-6f, "ramp must converge, residual %g", prev);
    // No overshoot upward either.
    FrameRamp up(0.f);
    float p = 0.f;
    for (int i = 0; i < 200; ++i) {
        auto [s, e] = up.frame(1.f, 0.3f);
        CHECK(e >= s && e <= 1.f, "up ramp overshoot");
        p = e;
    }
    CHECK(p > 0.999f, "up ramp converges");
}

static void testConcurrentHotUpdates() {
    LiveSettings live;
    std::atomic<bool> stop{false};
    std::atomic<long> reads{0};
    std::thread writer([&] {
        float v = 0.f;
        bool b = false;
        while (!stop.load(std::memory_order_relaxed)) {
            v = v >= 2.f ? 0.f : v + 0.001f;
            live.inputGain.store(v, std::memory_order_relaxed);
            live.outputGain.store(2.f - v, std::memory_order_relaxed);
            live.addedPitch.store(int(v * 6.f) - 6, std::memory_order_relaxed);
            live.preEnabled.store(b, std::memory_order_relaxed);
            live.postStrength.store(v * 0.5f, std::memory_order_relaxed);
            live.breathEnabled.store(!b, std::memory_order_relaxed);
            live.breathAttenuationDb.store(v * 20.f, std::memory_order_relaxed);
            b = !b;
        }
    });
    std::thread reader([&] {
        FrameRamp g(1.f);
        long n = 0;
        while (!stop.load(std::memory_order_relaxed)) {
            const float ig = clampLive(live.inputGain.load(std::memory_order_relaxed), 0.f, 2.f);
            const float og = clampLive(live.outputGain.load(std::memory_order_relaxed), 0.f, 2.f);
            const int pitch = std::clamp(live.addedPitch.load(std::memory_order_relaxed), -12, 12);
            const float att = clampLive(live.breathAttenuationDb.load(std::memory_order_relaxed), 0.f, 40.f);
            auto [s, e] = g.frame(ig, 0.25f);
            if (!(s >= 0.f && e >= 0.f && s <= 2.f && e <= 2.f &&
                  og >= 0.f && og <= 2.f && att >= 0.f && att <= 40.f &&
                  pitch >= -12 && pitch <= 12)) {
                ++failures;
                std::printf("FAIL out-of-range hot value\n");
                break;
            }
            ++n;
        }
        reads.store(n, std::memory_order_relaxed);
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    stop.store(true, std::memory_order_relaxed);
    writer.join();
    reader.join();
    CHECK(reads.load() > 10000, "reader iterations %ld too low", reads.load());
    std::printf("hot-update hammer: %ld reader iterations in 300 ms\n", reads.load());
}

int main() {
    testRamp();
    testConcurrentHotUpdates();
    if (failures) {
        std::printf("%d FAILURE(S)\n", failures);
        return 1;
    }
    std::printf("all live-settings tests passed\n");
    return 0;
}
