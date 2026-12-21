// Full-duplex validation of the native PipeWire backend header against
// the private PipeWire session (null sink + monitor source).
// Exercises capture+playback simultaneously through the same rings and
// waits used by live.hpp; reports pacing, CPU and under/overruns.
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <thread>

// live.hpp defines AudioDeviceError before including live-pipewire.hpp;
// this standalone TU does the same (ODR-clean within this TU only).
struct AudioDeviceError : std::runtime_error { using std::runtime_error::runtime_error; };

#include "live-pipewire.hpp"

int main(int argc, char **argv) {
    const char *sink = argc > 1 ? argv[1] : "voracle_null";
    voracle::pipewire_backend::PipeWireStreams pw;
    std::atomic<bool> stop{false};
    try {
        pw.open("", sink, "Microphone", "Converted audio", stop);
    } catch (const std::exception &e) {
        std::printf("open failed: %s\n", e.what());
        return 1;
    }
    std::printf("opened sink=%s\n", sink);
    float inFrame[480];
    float outFrame[480];
    const auto t0 = std::chrono::steady_clock::now();
    const auto cpu0 = [&] {
        struct timespec ts {};
        clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
        return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
    }();
    long long badReads = 0;
    for (int f = 0; f < 1000; ++f) {
        if (!pw.readFrame(inFrame, stop)) { badReads++; break; }
        // pass-through with gain (simulates conversion loop cost ~0)
        for (int i = 0; i < 480; ++i) outFrame[i] = inFrame[i] * 0.9f;
        if (!pw.writeFrame(outFrame, stop)) { badReads++; break; }
    }
    stop.store(true);
    const double wallS = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    const double cpuMs = [&] {
        struct timespec ts {};
        clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
        return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
    }() - cpu0;
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    std::printf("fullduplex wall=%.2fs cpu=%.1fms badReads=%lld overruns=%llu underruns=%llu failed=%d\n",
                wallS, cpuMs, badReads, pw.overruns(), pw.underruns(), int(pw.failed()));
    pw.stop();
    return (badReads == 0 && wallS >= 9.0) ? 0 : 2;
}
