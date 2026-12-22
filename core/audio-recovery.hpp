#pragma once
// Automatic microphone-capture recovery state machine.
//
// Device ids are plain UTF-8 std::string (backend ids are already UTF-8 on
// Windows/Linux; the Qt frontend converts with toStdString()).
//
// The AudioWorker thread (see main.cpp) owns one instance for the lifetime
// of a capture session and is the only thread that mutates it; the UI
// thread influences it indirectly through the worker's stop flag and the
// device-available wakeup. The controller itself is pure logic (like
// locale.hpp) so the retry policy is unit-testable without audio devices:
// tests/desktop/audio-recovery-test.cpp drives it through every transition.
//
// Recovery only engages while the user intends capture to keep running
// (`wantsCapture`, set by startRequested() and cleared by stopRequested(),
// quit, a device switch, or a terminal failure). An unexpected stream
// error/disconnect then moves Running -> WaitingRetry with a bounded
// exponential backoff (1 s, 2 s, 4 s, 8 s, capped); a stream that comes
// up again (started()) resets the failure streak. Consecutive failures
// beyond the policy budget end in Failed instead of retrying forever.
//
// A selected device that is known to be absent (hotplug removal, or a
// presence check before an attempt) parks the session in WaitingDevice:
// missing-device waits do not consume the retry budget and have no
// attempt limit, because the user may reconnect the microphone minutes
// later. deviceAvailable() for the selected device starts a fresh
// attempt cycle; other devices are ignored so a different microphone is
// never selected silently. An empty selected id means "system default",
// which the OS always provides, so hotplug events never park it.
//
// Stale or duplicate events are ignored by construction: failures only
// count in Running (attemptStarted() arms a retry attempt first), and
// started()/failed() are no-ops once the session has stopped or failed.
#include <chrono>
#include <string>

namespace voracle::recovery {

enum class State { Stopped, Running, WaitingRetry, WaitingDevice, Failed };

enum class Failure {
    DeviceError,    // capture/playback stream failed unexpectedly (retryable)
    DeviceMissing,  // selected device is absent (does not consume retries)
    Fatal,          // non-device error, e.g. model loading (never retried)
};

struct Policy {
    int baseDelayMs = 1000;
    int maxDelayMs = 8000;
    int maxConsecutiveFailures = 5;
    // A stream that dies again within this uptime after coming up is a
    // "quick failure": it does NOT forgive the streak (see started()).
    // Without this, a device that opens then dies instantly retries
    // forever at ~1 s cadence. 0 disables the guard (tests).
    int minUptimeMs = 0;

    // Backoff before the retry that follows failure number `attempt`
    // (1-based): base, base*2, base*4, ... capped at maxDelayMs.
    int delayForAttempt(int attempt) const {
        int delay = baseDelayMs;
        for (int i = 1; i < attempt && delay < maxDelayMs; ++i)
            delay = delay * 2 < maxDelayMs ? delay * 2 : maxDelayMs;
        return delay < maxDelayMs ? delay : maxDelayMs;
    }
};

class CaptureController {
    Policy policy_;
    State state_ = State::Stopped;
    bool wantsCapture_ = false;
    int attempts_ = 0;  // consecutive retryable failures since last success
    std::string selectedDevice_;  // capture endpoint id (empty = default)
    std::string selectedOutputDevice_;  // render endpoint id (empty = default)
    // Flapping guard: uptime of the current/last Running period. A quick
    // death (uptime < minUptimeMs) keeps the streak across the next
    // started(); only a healthy-length run forgives it.
    std::chrono::steady_clock::time_point upSince_{};
    bool up_ = false;
    bool lastRunHealthy_ = true;

public:
    explicit CaptureController(Policy policy = {}) : policy_(policy) {}

    // Records the device the session must restore. Switching devices
    // cancels any pending retry cycle (and a running session logically):
    // the caller must also stop the underlying stream. Re-selecting the
    // same device is a no-op.
    void setSelectedDevice(const std::string &id) {
        if (id == selectedDevice_) return;
        selectedDevice_ = id;
        attempts_ = 0;
        if (state_ == State::WaitingRetry || state_ == State::WaitingDevice ||
            state_ == State::Running || state_ == State::Failed) {
            state_ = State::Stopped;
            wantsCapture_ = false;
        }
    }

    // User pressed Start: capture is intended to run until explicit stop.
    // Records the render endpoint that must also be present for the
    // session to run. Output loss parks exactly like input loss.
    void setSelectedOutputDevice(const std::string &id) {
        if (id == selectedOutputDevice_) return;
        selectedOutputDevice_ = id;
        attempts_ = 0;
        if (state_ == State::WaitingRetry || state_ == State::WaitingDevice ||
            state_ == State::Running || state_ == State::Failed) {
            state_ = State::Stopped;
            wantsCapture_ = false;
        }
    }

    void startRequested() {
        wantsCapture_ = true;
        attempts_ = 0;
        lastRunHealthy_ = true;
        up_ = false;
        state_ = State::Running;
    }

    // A (re)attempt is about to open the stream after a backoff wait.
    // Arms the Running state so the attempt's outcome counts exactly once.
    void attemptStarted() {
        if (wantsCapture_ && state_ == State::WaitingRetry)
            state_ = State::Running;
    }

    // The stream is actually up (first frames flowing): the failure
    // streak that led here is forgiven -- unless the previous run died
    // quickly (flapping device): a run shorter than minUptimeMs does
    // not reset the streak, so repeated open-die cycles still exhaust
    // the retry budget instead of looping forever.
    void started() {
        if (wantsCapture_ && state_ == State::Running) {
            if (policy_.minUptimeMs <= 0 || lastRunHealthy_) attempts_ = 0;
            up_ = true;
            upSince_ = std::chrono::steady_clock::now();
        }
    }

    void failed(Failure failure) {
        if (!wantsCapture_ || state_ == State::Stopped || state_ == State::Failed)
            return;  // stale callback after explicit stop/exhaustion
        // Judge the run that just ended for the flapping guard.
        if (up_) {
            const auto upMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                  std::chrono::steady_clock::now() - upSince_)
                                  .count();
            lastRunHealthy_ = policy_.minUptimeMs <= 0 || upMs >= policy_.minUptimeMs;
            up_ = false;
        }
        switch (failure) {
        case Failure::Fatal:
            state_ = State::Failed;
            wantsCapture_ = false;
            break;
        case Failure::DeviceMissing:
            if (state_ == State::Running || state_ == State::WaitingRetry)
                state_ = State::WaitingDevice;
            break;
        case Failure::DeviceError:
            if (state_ != State::Running) break;  // duplicate/stale report
            if (attempts_ + 1 >= policy_.maxConsecutiveFailures) {
                attempts_ = policy_.maxConsecutiveFailures;
                state_ = State::Failed;
                wantsCapture_ = false;
            } else {
                ++attempts_;
                state_ = State::WaitingRetry;
            }
            break;
        }
    }

    // Hotplug: a selected endpoint (capture OR render) disappeared.
    // Park in WaitingDevice without consuming retry budget; the
    // stream's own error (which follows on real backends) is then a
    // stale duplicate and ignored.
    void deviceRemoved(const std::string &id) {
        if (id.empty() || !wantsCapture_) return;
        if (id == selectedDevice_ || id == selectedOutputDevice_)
            failed(Failure::DeviceMissing);
    }

    // Hotplug: the selected device is back. Only a WaitingDevice session
    // reacts, starting a fresh attempt cycle; a Failed session stays
    // ended until the user presses Start again.
    void deviceAvailable(const std::string &id) {
        if (id.empty() || !wantsCapture_) return;
        if (id != selectedDevice_ && id != selectedOutputDevice_) return;
        if (state_ == State::WaitingDevice) {
            // Fresh budget only after a healthy run: repeated
            // invalidate/return cycles of a flapping endpoint must
            // still exhaust the budget (see started()).
            if (policy_.minUptimeMs <= 0 || lastRunHealthy_) attempts_ = 0;
            state_ = State::Running;
        }
    }

    // Explicit stop / quit / device switch: cancel any pending retry.
    void stopRequested() {
        wantsCapture_ = false;
        attempts_ = 0;
        state_ = State::Stopped;
    }

    State state() const { return state_; }
    bool wantsCapture() const { return wantsCapture_; }
    int attempts() const { return attempts_; }
    const std::string &selectedDevice() const { return selectedDevice_; }
    const std::string &selectedOutputDevice() const { return selectedOutputDevice_; }

    // How long to wait before the next step: the backoff delay while
    // WaitingRetry, the (capped) device-presence poll while
    // WaitingDevice, and 0 whenever no retry is pending.
    int nextDelayMs() const {
        if (state_ == State::WaitingRetry)
            return policy_.delayForAttempt(attempts_ < 1 ? 1 : attempts_);
        if (state_ == State::WaitingDevice)
            return policy_.maxDelayMs;
        return 0;
    }
};

}  // namespace voracle::recovery
