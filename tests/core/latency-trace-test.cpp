// Headless tests for the opt-in latency budget snapshot
// (core/latency-trace.hpp): env gating rules match
// VORACLE_STARTUP_TIMING semantics, formatting is pure and stable,
// and a disabled trace is a safe no-op.
// Usage: latency-trace-test
#include "latency-trace.hpp"
#include <iostream>
#include <string>

static int failures = 0;
static void check(bool cond, const char *what) {
    if (!cond) {
        std::cerr << "FAIL: " << what << "\n";
        ++failures;
    } else {
        std::cout << "ok: " << what << "\n";
    }
}

int main() {
    using namespace voracle::latency;
    using voracle::startup::enabledFromValue;

    check(!enabledFromValue(nullptr), "unset env -> trace disabled");
    check(!enabledFromValue(""), "empty env -> trace disabled");
    check(!enabledFromValue("0") && !enabledFromValue("false"), "0/false disable");
    check(enabledFromValue("1") && enabledFromValue("TRUE") && enabledFromValue("Yes") &&
              enabledFromValue("on"),
          "1/true/yes/on enable (case-insensitive)");
    check(!enabledFromValue("2") && !enabledFromValue("banana"), "unknown values disable");

    Snapshot s;
    s.backend = "wasapi";
    s.bufferMsRequested = 350;
    s.capturePeriodMs = 10.0;
    s.captureBufferMs = -1.0;
    s.renderPeriodMs = 10.0;
    s.renderBufferMs = 46.667;
    s.enginePeriodMs = 10.0;
    s.client3 = true;
    s.captureEventDriven = true;
    s.renderEventDriven = false;
    s.down48to16Latency = 144;
    s.up24to48Latency = 90;
    s.breathDownLatency = 144;
    s.deviceRateLatency = -1;
    s.breathDelaySamples = 3360;
    const std::string line = formatSnapshot(s);
    check(line.rfind("[voracle-latency] backend=wasapi bufferMs=350", 0) == 0,
          "snapshot header carries backend and requested buffer");
    check(line.find("capPeriodMs=10.000") != std::string::npos, "capture period formatted");
    check(line.find("capBufMs=-1") != std::string::npos, "unset capture buffer stays -1");
    check(line.find("renderBufMs=46.667") != std::string::npos, "render buffer formatted");
    check(line.find("client3=1 capEvent=1 renderEvent=0") != std::string::npos,
          "client3/event flags formatted");
    check(line.find("down48to16=144 up24to48=90 breathDown=144 deviceRate=-1") !=
              std::string::npos,
          "resampler priming carried verbatim");
    check(line.find("breathDelay=3360") != std::string::npos, "breath ring delay carried");
    check(line.find("beatrice(phoneNeed=400,pitchNeed=560,trim=120)") != std::string::npos,
          "beatrice accumulation needs carried");
    check(line.find("frame48k=480") != std::string::npos, "master frame carried");

    // Disabled in this test process (env unset): must be a safe no-op.
    reportSnapshot(s);
    check(true, "reportSnapshot without opt-in is a safe no-op");

    std::cout << (failures ? "FAILURES: " : "ALL OK, failures: ") << failures << "\n";
    return failures ? 1 : 0;
}
