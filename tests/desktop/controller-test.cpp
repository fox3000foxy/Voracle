// Controller event-queue regression test (2.6.0).
//
// The FLTK frontend froze on "Opening audio devices..." while conversion
// was running audibly: the controller had a single overwriting event
// slot, so StageChanged(1) was replaced by StateChanged before the
// 250 ms poll read it, and onReport() never emitted ReportUpdated at
// all. This test drives the exact worker-callback sequence of a live
// session and asserts the frontend observes every transition in order,
// plus the coalescing/bounding contract and recovery-state steps.
#include "controller.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <thread>

namespace {
int fails = 0;
void check(bool c, const char *what) {
    if (c) {
        std::printf("ok %s\n", what);
    } else {
        std::printf("FAIL %s\n", what);
        ++fails;
    }
}
using namespace voracle::core;
using State = voracle::recovery::State;
}  // namespace

int main() {
    // --- ordered delivery: stage + state + report survive one poll ---
    {
        Controller c;
        SessionConfig cfg;
        cfg.inputId = "in0";
        cfg.outputId = "out0";
        check(c.start(cfg), "start accepted");
        check(c.takeEvent() == ControllerEvent::StateChanged, "start -> StateChanged");
        check(c.takeEvent() == ControllerEvent::None, "queue drained after start");

        // The exact sequence liveAudio produces at session start.
        c.onStage(0);   // opening devices (deduped: already stage 0)
        c.onStage(1);   // models loading
        c.onStreamUp(); // first report: started() + StateChanged
        c.onReport(0.05, -20.0, -18.0, 0.99, 10, 20, 0);
        c.onReport(0.04, -20.5, -18.5, 1.00, 10, 20, 0);

        // One poll must now observe, in order: StageChanged, StateChanged,
        // ReportUpdated (second report coalesced into its neighbour).
        check(c.takeEvent() == ControllerEvent::StageChanged,
              "stage(1) not lost behind state change");
        check(c.stage() == 1, "stage snapshot is 1");
        check(c.takeEvent() == ControllerEvent::StateChanged, "then StateChanged");
        check(c.state() == State::Running, "started() kept Running");
        check(c.takeEvent() == ControllerEvent::ReportUpdated, "then ReportUpdated");
        check(c.takeEvent() == ControllerEvent::None, "dup reports coalesced");
        check(c.reportGeneration() == 2, "report generation counts both reports");
        const ReportLine r = c.report();
        check(r.valid && std::fabs(r.rtf - 0.04) < 1e-9 &&
                  std::fabs(r.outDb + 18.5) < 1e-9,
              "report snapshot is the latest");
        check(c.reportLine().rfind("RTF 0.04", 0) == 0, "reportLine shape unchanged");

        // Duplicate stage callbacks do not queue again.
        c.onStage(1);
        check(c.takeEvent() == ControllerEvent::None, "stage dedupe");

        // --- recovery: device error -> WaitingRetry, reconnected path ---
        c.onDeviceError("boom");
        check(c.takeEvent() == ControllerEvent::StateChanged, "device error -> StateChanged");
        check(c.state() == State::WaitingRetry, "state WaitingRetry");
        check(c.nextDelayMs() > 0, "backoff delay published");
        c.onAttemptStarted();
        check(c.state() == State::Running, "attemptStarted re-arms Running");
        c.onStreamUp();
        check(c.takeEvent() == ControllerEvent::StateChanged, "reconnect -> StateChanged");
        check(c.attempts() == 0, "started() forgives failure streak");

        // --- device missing: parks without consuming retry budget ---
        c.onDeviceMissing();
        check(c.takeEvent() == ControllerEvent::StateChanged, "missing -> StateChanged");
        check(c.state() == State::WaitingDevice, "parked WaitingDevice");
        check(c.attempts() == 0, "retry budget untouched");
        c.onDeviceAvailable();
        check(c.takeEvent() == ControllerEvent::StateChanged, "available -> StateChanged");
        check(c.state() == State::Running, "deviceAvailable resumes");

        // --- stop/finish lifecycle ---
        c.stop();
        check(c.takeEvent() == ControllerEvent::StateChanged, "stop -> StateChanged");
        check(c.stopFlag().load(), "stop flag set");
        c.onFinished();
        check(c.takeEvent() == ControllerEvent::Finished, "finish -> Finished");
        check(!c.running() && !c.stopFlag().load(), "finished clears running/stop");
    }

    // --- fatal error keeps the raw cause, guidance fallback empty ---
    {
        Controller c;
        SessionConfig cfg;
        check(c.start(cfg), "fatal: start");
        (void)c.takeEvent();
        c.onFatalError("Cannot decode opus");
        check(c.takeEvent() == ControllerEvent::Error, "fatal -> Error");
        check(c.lastError() == "Cannot decode opus", "raw cause preserved");
        check(c.state() == State::Failed, "fatal -> Failed");
    }

    // --- bounded queue: worker spam cannot grow memory unbounded ---
    {
        Controller c;
        SessionConfig cfg;
        check(c.start(cfg), "bounded: start");
        for (int i = 0; i < 500; ++i) c.onReport(0.1, 0, 0, 1.0, 0, 0, i);
        int drained = 0;
        while (c.takeEvent() != ControllerEvent::None) ++drained;
        check(drained <= 64, "queue bounded at 64 events");
        check(c.report().resyncs == 499, "latest report survives the flood");
        check(c.reportGeneration() == 500, "generation counts every report");
    }

    // --- concurrent push/drain (worker vs frontend thread) ---
    {
        Controller c;
        SessionConfig cfg;
        check(c.start(cfg), "concurrent: start");
        (void)c.takeEvent();
        std::atomic<bool> pushed{false};
        std::thread worker([&c, &pushed] {
            c.onStage(1);
            for (int i = 0; i < 200; ++i) {
                c.onReport(0.1, 0, 0, 1.0, 0, 0, i);
                std::this_thread::sleep_for(std::chrono::microseconds(200));
            }
            c.onStreamUp();
            pushed.store(true);
        });
        int stages = 0, states = 0, reports = 0, other = 0;
        // Drain concurrently until the worker is done AND the queue is
        // empty (bounded: at most ~2 s of spinning at 1 ms polls).
        for (int iter = 0; iter < 2000; ++iter) {
            bool any = false;
            for (;;) {
                const ControllerEvent ev = c.takeEvent();
                if (ev == ControllerEvent::None) break;
                any = true;
                if (ev == ControllerEvent::StageChanged) ++stages;
                else if (ev == ControllerEvent::StateChanged) ++states;
                else if (ev == ControllerEvent::ReportUpdated) ++reports;
                else ++other;
            }
            if (pushed.load() && !any) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        worker.join();
        check(stages == 1, "stage delivered exactly once under concurrency");
        check(states == 1, "stream-up delivered under concurrency");
        check(reports >= 1, "reports delivered under concurrency");
        check(other == 0, "no spurious events");
    }

    std::printf(fails ? "FAILURES %d\n" : "ALL OK\n", fails);
    return fails ? 1 : 0;
}
