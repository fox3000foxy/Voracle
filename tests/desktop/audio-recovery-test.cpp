// Headless tests for the capture-recovery state machine (audio-recovery.hpp).
// Drives the controller through its transitions directly: user intent is
// the gate for every retry, backoff is exponential and bounded, a device
// that goes missing parks the session without burning the retry budget,
// device switches and explicit stops cancel pending retries, and stale
// callbacks after stop/exhaustion are ignored. No audio device needed.
// Usage: audio-recovery-test
#include "audio-recovery.hpp"
#include <QCoreApplication>
#include <iostream>

static int failures = 0;
static void check(bool cond, const char *what) {
    if (!cond) {
        std::cerr << "FAIL: " << what << "\n";
        ++failures;
    } else {
        std::cout << "ok: " << what << "\n";
    }
}

using voracle::recovery::CaptureController;
using voracle::recovery::Failure;
using voracle::recovery::Policy;
using voracle::recovery::State;

static void expect(const CaptureController &c, State state, int attempts,
                   int delayMs, const char *what) {
    check(c.state() == state && c.attempts() == attempts &&
              c.nextDelayMs() == delayMs,
          what);
}

// One retryable failure of the attempt currently in Running.
static void failOnce(CaptureController &c) {
    c.failed(Failure::DeviceError);
}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    const QString mic = QStringLiteral("mic-usb");

    // Backoff policy: exponential, capped.
    Policy policy;
    check(policy.delayForAttempt(1) == 1000, "delay attempt 1 = 1s");
    check(policy.delayForAttempt(2) == 2000, "delay attempt 2 = 2s");
    check(policy.delayForAttempt(3) == 4000, "delay attempt 3 = 4s");
    check(policy.delayForAttempt(4) == 8000, "delay attempt 4 = 8s (cap)");
    check(policy.delayForAttempt(9) == 8000, "delay stays capped at 8s");

    // No intent, no retry: failures before Start are ignored.
    {
        CaptureController c;
        c.setSelectedDevice(mic);
        failOnce(c);
        expect(c, State::Stopped, 0, 0, "failure without intent is ignored");
        check(!c.wantsCapture(), "no capture intent initially");
        c.started();
        expect(c, State::Stopped, 0, 0, "stale started() ignored when stopped");
    }

    // Happy path plus a single transient failure and recovery.
    {
        CaptureController c;
        c.setSelectedDevice(mic);
        c.startRequested();
        expect(c, State::Running, 0, 0, "start -> Running");
        c.started();
        failOnce(c);
        expect(c, State::WaitingRetry, 1, 1000, "failure -> WaitingRetry 1s");
        check(c.wantsCapture(), "intent kept while waiting to retry");
        failOnce(c);  // duplicate report for the same failure
        expect(c, State::WaitingRetry, 1, 1000, "duplicate failure not double-counted");
        c.started();  // stale success report while waiting
        expect(c, State::WaitingRetry, 1, 1000, "started() ignored while WaitingRetry");
        c.attemptStarted();
        expect(c, State::Running, 1, 0, "retry attempt -> Running, streak kept");
        c.started();
        expect(c, State::Running, 0, 0, "stream up resets failure streak");
        failOnce(c);
        expect(c, State::WaitingRetry, 1, 1000, "post-recovery failure restarts backoff");
    }

    // Exhaustion: bounded retries, then Failed with no pending timer.
    {
        CaptureController c;
        c.setSelectedDevice(mic);
        c.startRequested();
        const int delays[] = {1000, 2000, 4000, 8000};
        for (int i = 0; i < 4; ++i) {
            failOnce(c);
            expect(c, State::WaitingRetry, i + 1, delays[i], "retry backoff grows");
            c.attemptStarted();
        }
        failOnce(c);  // 5th consecutive failure exhausts the budget
        expect(c, State::Failed, 5, 0, "budget exhausted -> Failed");
        check(!c.wantsCapture(), "intent dropped on exhaustion");
        failOnce(c);
        expect(c, State::Failed, 5, 0, "failure after Failed ignored (stale)");
        c.deviceAvailable(mic);
        expect(c, State::Failed, 5, 0, "device return does not revive Failed");
        c.startRequested();  // user presses Start again
        expect(c, State::Running, 0, 0, "manual restart after Failed resets");
        check(c.wantsCapture(), "intent restored by manual restart");
    }

    // Explicit stop cancels a pending retry immediately.
    {
        CaptureController c;
        c.setSelectedDevice(mic);
        c.startRequested();
        failOnce(c);
        expect(c, State::WaitingRetry, 1, 1000, "waiting before stop");
        c.stopRequested();
        expect(c, State::Stopped, 0, 0, "explicit stop cancels retry");
        check(!c.wantsCapture(), "explicit stop drops intent");
        c.attemptStarted();
        c.started();
        failOnce(c);
        expect(c, State::Stopped, 0, 0, "post-stop events are stale and ignored");
    }

    // Disconnect: parks in WaitingDevice without consuming retries,
    // and only the selected device's return resumes the session.
    {
        CaptureController c;
        c.setSelectedDevice(mic);
        c.startRequested();
        c.started();
        c.deviceRemoved(QStringLiteral("other-mic"));
        expect(c, State::Running, 0, 0, "removal of another device ignored");
        c.deviceRemoved(mic);
        expect(c, State::WaitingDevice, 0, 8000, "selected mic gone -> WaitingDevice");
        failOnce(c);  // the stream's own error arrives after the hotplug event
        expect(c, State::WaitingDevice, 0, 8000, "stream error while WaitingDevice ignored");
        c.deviceAvailable(QStringLiteral("other-mic"));
        expect(c, State::WaitingDevice, 0, 8000, "other mic return does not resume");
        c.deviceAvailable(mic);
        expect(c, State::Running, 0, 0, "selected mic return -> fresh attempt");
        failOnce(c);
        expect(c, State::WaitingRetry, 1, 1000, "fresh budget after device return");
        c.stopRequested();
        c.deviceAvailable(mic);
        expect(c, State::Stopped, 0, 0, "device return after stop ignored");
    }

    // Missing device detected before an attempt (presence check):
    // same parking, and a later failure streak still gets its full budget.
    {
        CaptureController c;
        c.setSelectedDevice(mic);
        c.startRequested();
        c.failed(Failure::DeviceMissing);
        expect(c, State::WaitingDevice, 0, 8000, "missing before attempt -> WaitingDevice");
        c.failed(Failure::DeviceMissing);
        expect(c, State::WaitingDevice, 0, 8000, "repeated missing stays parked");
        c.deviceAvailable(mic);
        c.attemptStarted();
        failOnce(c);
        expect(c, State::WaitingRetry, 1, 1000, "full retry budget after wait");
    }

    // Device switch cancels pending recovery and forgets the old device.
    {
        CaptureController c;
        c.setSelectedDevice(mic);
        c.startRequested();
        failOnce(c);
        expect(c, State::WaitingRetry, 1, 1000, "waiting before switch");
        c.setSelectedDevice(mic);  // same device: no-op
        expect(c, State::WaitingRetry, 1, 1000, "re-selecting same device is a no-op");
        c.setSelectedDevice(QStringLiteral("mic-builtin"));
        expect(c, State::Stopped, 0, 0, "device switch cancels retry");
        check(!c.wantsCapture(), "device switch drops intent");
        check(c.selectedDevice() == QStringLiteral("mic-builtin"), "new device recorded");
        c.deviceAvailable(mic);
        expect(c, State::Stopped, 0, 0, "old device return ignored after switch");
    }

    // System-default selection (empty id) is never parked by hotplug.
    {
        CaptureController c;
        c.setSelectedDevice(QString());
        c.startRequested();
        c.deviceRemoved(QString());
        expect(c, State::Running, 0, 0, "default device ignores hotplug removal");
        c.deviceAvailable(QString());
        expect(c, State::Running, 0, 0, "default device ignores hotplug return");
    }

    // Fatal errors (e.g. models fail to load) are never retried.
    {
        CaptureController c;
        c.setSelectedDevice(mic);
        c.startRequested();
        c.failed(Failure::Fatal);
        expect(c, State::Failed, 0, 0, "fatal failure -> Failed, no retry");
        check(!c.wantsCapture(), "fatal failure drops intent");
        c.stopRequested();
        expect(c, State::Stopped, 0, 0, "stop after Failed settles to Stopped");
    }

    // Custom policy is honoured end to end.
    {
        Policy custom{500, 2000, 3};
        check(custom.delayForAttempt(1) == 500 && custom.delayForAttempt(2) == 1000 &&
                  custom.delayForAttempt(3) == 2000 && custom.delayForAttempt(8) == 2000,
              "custom policy delays capped at 2s");
        CaptureController c(custom);
        c.setSelectedDevice(mic);
        c.startRequested();
        failOnce(c);
        expect(c, State::WaitingRetry, 1, 500, "custom: first retry after 500ms");
        c.attemptStarted();
        failOnce(c);
        expect(c, State::WaitingRetry, 2, 1000, "custom: second retry after 1s");
        c.attemptStarted();
        failOnce(c);
        expect(c, State::Failed, 3, 0, "custom: third failure exhausts");
    }

    std::cout << (failures ? "FAILURES: " : "ALL OK, failures: ") << failures << "\n";
    return failures ? 1 : 0;
}
