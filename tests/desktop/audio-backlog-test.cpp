// Synthetic tests for the capture-backlog resync policy (audio-backlog.hpp).
// No audio device: byte counts are synthesized from millisecond backlogs at
// a chosen device rate, then driven through overload/recovery sequences
// (stall growth, resync drain, cooldown/re-arm, sustained overload flapping)
// asserting ordinary jitter never triggers and stalls resync exactly once
// per episode. Usage: audio-backlog-test
#include "audio-backlog.hpp"
#include <cstdint>
#include <cstdio>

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

using voracle::backlog::BacklogPolicy;
using voracle::backlog::captureBacklogMs;
using voracle::backlog::outputBacklogMs;

// Device bytes for `ms` of backlog at `bytesPerSecond` (exact for rates used).
static std::int64_t bytesFor(std::int64_t ms, std::int64_t bps) { return bps * ms / 1000; }

static void testConversions() {
    // 48 kHz float mono = 192000 B/s; stereo 44.1 kHz int16 = 176400 B/s.
    CHECK(captureBacklogMs(192000, 192000) == 1000, "192000B @192kB/s = 1000ms");
    CHECK(captureBacklogMs(19200, 192000) == 100, "19200B @192kB/s = 100ms");
    CHECK(captureBacklogMs(bytesFor(37, 192000), 192000) == 37, "roundtrip 37ms at 192000B/s");
    CHECK(captureBacklogMs(0, 192000) == 0, "empty device = 0ms");
    CHECK(captureBacklogMs(1000, 0) == 0, "zero rate guarded");
    CHECK(captureBacklogMs(-5, 192000) == 0, "negative bytes guarded");
    CHECK(outputBacklogMs(0, 192000, 192000) == 1000, "full output buffer = 1000ms");
    CHECK(outputBacklogMs(192000, 192000, 192000) == 0, "empty output buffer = 0ms");
    CHECK(outputBacklogMs(96000, 192000, 192000) == 500, "half-full output = 500ms");
    CHECK(outputBacklogMs(300000, 192000, 192000) == 0, "free>size clamped to 0ms");
    CHECK(outputBacklogMs(-1, 192000, 192000) == 1000, "negative free clamps to full");
    CHECK(outputBacklogMs(0, 192000, 0) == 0, "zero rate guarded (output)");
}

static void testNormalJitterNeverTriggers() {
    BacklogPolicy p;
    const std::int64_t bps = 192000;
    long resyncs = 0;
    // Deterministic pseudo-jitter in 0..140 ms plus a draining userspace
    // queue (one 10 ms frame): ordinary speech/scheduling noise.
    for (int i = 0; i < 2000; ++i) {
        const std::int64_t ms = (i * 37) % 141;
        if (p.excessive(bytesFor(ms, bps), bps, 480)) ++resyncs;
    }
    CHECK(resyncs == 0, "jitter up to 140ms never resyncs, got %ld", resyncs);
    CHECK(p.armed(), "policy stays armed under normal jitter");
}

static void testThresholdBoundary() {
    const std::int64_t bps = 192000;
    {
        BacklogPolicy p;
        CHECK(!p.excessive(bytesFor(150, bps), bps, 0), "exactly 150ms does not fire");
        CHECK(p.excessive(bytesFor(151, bps), bps, 0), "151ms fires");
    }
    {
        // Userspace queue contributes: 100ms device + 60ms queued (2880 @48k).
        BacklogPolicy p;
        CHECK(!p.excessive(bytesFor(100, bps), bps, 2400),
              "100ms device + 50ms queued = 150ms does not fire");
        CHECK(p.excessive(bytesFor(100, bps), bps, 2880),
              "100ms device + 60ms queued = 160ms fires");
    }
    {
        BacklogPolicy p;
        CHECK(!p.excessive(bytesFor(1000, 0), 0, 0), "zero device rate never fires");
        CHECK(!p.excessive(bytesFor(100, bps), bps, -480),
              "negative queue treated as 0 (100ms device alone stays quiet)");
    }
}

static void testStallResyncsOnceThenRecovers() {
    BacklogPolicy p;
    const std::int64_t bps = 192000;
    long resyncs = 0;
    // 100 healthy frames at ~10ms backlog.
    for (int i = 0; i < 100; ++i)
        if (p.excessive(bytesFor(10, bps), bps, 480)) ++resyncs;
    CHECK(resyncs == 0, "healthy start: no resync");
    // Worker stalls: backlog grows ~20ms/frame past the 150ms threshold.
    int firedAt = -1;
    for (int i = 0; i < 80; ++i) {
        const std::int64_t ms = 10 + 20LL * i;
        if (p.excessive(bytesFor(ms, bps), bps, 480)) {
            ++resyncs;
            if (firedAt < 0) firedAt = i;
        }
    }
    CHECK(resyncs == 1, "stall resyncs exactly once, got %ld", resyncs);
    CHECK(firedAt >= 0 && firedAt <= 8, "resync fires promptly past threshold (frame %d)", firedAt);
    // Caller drained the device: backlog collapses to ~10ms. During the
    // cooldown the policy must stay quiet, then re-arm after 3 low samples.
    for (int i = 0; i < 100; ++i) {
        if (p.excessive(bytesFor(10, bps), bps, 480)) ++resyncs;
        if (i == 60) CHECK(p.armed(), "re-armed after cooldown + low samples");
    }
    CHECK(resyncs == 1, "no repeat resync during recovery, got %ld", resyncs);
    // A second, independent stall fires again now that the policy re-armed.
    if (p.excessive(bytesFor(400, bps), bps, 0)) ++resyncs;
    CHECK(resyncs == 2, "second stall after recovery resyncs again, got %ld", resyncs);
}

static void testCooldownRearmHysteresis() {
    BacklogPolicy p;
    const std::int64_t bps = 192000;
    auto sample = [&](std::int64_t ms) { return p.excessive(bytesFor(ms, bps), bps, 0); };
    CHECK(sample(400), "initial overload fires");
    // Cooldown alone is not enough: backlogs above the 50ms re-arm mark keep
    // the policy disarmed no matter how long they persist.
    for (int i = 0; i < 80; ++i) CHECK(!sample(100), "100ms during disarm: quiet (i=%d)", i);
    CHECK(!sample(400), "still disarmed at 400ms without low samples");
    // Two low samples are not enough; a high sample resets the streak.
    CHECK(!sample(40) && !sample(40), "two low samples stay quiet");
    CHECK(!sample(100), "high sample resets re-arm streak");
    CHECK(!sample(40) && !sample(40), "streak rebuilds silently");
    CHECK(!p.armed(), "not yet re-armed after reset streak");
    CHECK(!sample(40), "third consecutive low sample re-arms quietly");
    CHECK(p.armed(), "re-armed after 3 consecutive low samples");
    CHECK(sample(400), "overload fires again once re-armed");
}

static void testSustainedOverloadBoundedFlapping() {
    BacklogPolicy p;
    const std::int64_t bps = 192000;
    // RTF > 1 forever: backlog pinned at 400ms, caller drains on each fire
    // but the device immediately refills. Resyncs must stay rare (bounded
    // by the cooldown), not fire per sample.
    long resyncs = 0;
    for (int i = 0; i < 600; ++i)  // ~6 s of frames
        if (p.excessive(bytesFor(400, bps), bps, 0)) ++resyncs;
    CHECK(resyncs >= 1 && resyncs <= 12,
          "sustained overload: bounded resync rate, got %ld in 600 samples", resyncs);
}

static void testDrainRecoverySequence() {
    // Full synthetic episode: healthy -> stall (growth to 350ms device
    // buffer) -> caller resync drains to 0 -> healthy. Exactly one resync,
    // and latency (backlog) never exceeds the device buffer once bounded.
    BacklogPolicy p;
    const std::int64_t bps = 192000;
    long resyncs = 0;
    std::int64_t peakMs = 0;
    for (int frame = 0; frame < 400; ++frame) {
        std::int64_t ms;
        if (frame < 100) ms = 10;                                // healthy
        else if (frame < 140) ms = 10 + 8LL * (frame - 100);     // stall grows to ~330ms
        else if (frame < 300) ms = 10;                           // drained + healthy
        else ms = 10 + 8LL * (frame - 300);                      // second stall
        if (ms > peakMs && resyncs == 0) peakMs = ms;
        if (p.excessive(bytesFor(ms, bps), bps, 480)) ++resyncs;
    }
    CHECK(resyncs == 2, "two stall episodes -> exactly two resyncs, got %ld", resyncs);
    std::printf("info: first-episode peak backlog before resync: %lld ms\n",
                static_cast<long long>(peakMs));
}

int main() {
    testConversions();
    testNormalJitterNeverTriggers();
    testThresholdBoundary();
    testStallResyncsOnceThenRecovers();
    testCooldownRearmHysteresis();
    testSustainedOverloadBoundedFlapping();
    testDrainRecoverySequence();
    if (failures) {
        std::printf("%d FAILURE(S)\n", failures);
        return 1;
    }
    std::printf("all audio-backlog tests passed\n");
    return 0;
}
