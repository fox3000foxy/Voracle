// GUI-independent core interface tests.
//
// Exercises the extracted headers without Qt: live settings + ramps
// (core/live-settings.hpp), the capture-recovery controller
// (core/audio-recovery.hpp, std::string device ids), refresh/selection
// policy (core/device-selection.hpp) and pack-id rules
// (core/pack-ids.hpp). Semantics pinned here must match the pre-extraction
// desktop behavior; the Qt tests (live-settings-test, audio-recovery-test,
// device-refresh-test, voice-packs-test, locale-test) keep covering the
// Qt-facing surfaces.
// Usage: core-interfaces-test   (exit 0 = pass)
#include "audio-recovery.hpp"
#include "device-selection.hpp"
#include "live-settings.hpp"
#include "pack-ids.hpp"

#include <cmath>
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
static bool near(float a, float b, float eps = 1e-5f) { return std::fabs(a - b) <= eps; }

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

static void testLiveSettings() {
    LiveSettings live;
    check(live.addedPitch.load() == 0, "addedPitch default 0");
    check(near(live.inputGain.load(), 1.f), "inputGain default 1");
    check(near(live.outputGain.load(), 0.8f), "outputGain default 0.8");
    check(!live.preEnabled.load(), "pre off by default");
    check(live.postEnabled.load(), "post on by default");
    check(near(live.preStrength.load(), 1.f) && near(live.postStrength.load(), 0.7f),
          "strength defaults");
    check(live.enhance.load() && live.outputAgc.load(), "enhance/agc on by default");
    check(!live.breathEnabled.load() && near(live.breathAttenuationDb.load(), 16.f),
          "breath gate off, 16 dB default");
    check(near(clampLive(3.f, 0.f, 2.f), 2.f) && near(clampLive(-1.f, 0.f, 2.f), 0.f) &&
              near(clampLive(1.5f, 0.f, 2.f), 1.5f),
          "clampLive bounds");

    // FrameRamp: first frame snaps, then exponential approach.
    FrameRamp r;
    auto p0 = r.frame(1.f, 0.25f);
    check(near(p0.first, 1.f) && near(p0.second, 1.f), "ramp first frame snaps");
    FrameRamp up(0.f);
    auto p1 = up.frame(1.f, 0.25f);
    check(near(p1.first, 0.f) && near(p1.second, 0.25f), "ramp start,end pair");
    auto p2 = up.frame(1.f, 0.25f);
    check(near(p2.first, 0.25f) && near(p2.second, 0.4375f), "ramp second frame");
    check(near(up.value(), p2.second), "ramp value() tracks");
}

static void testRecovery() {
    Policy policy;
    check(policy.delayForAttempt(1) == 1000 && policy.delayForAttempt(2) == 2000 &&
              policy.delayForAttempt(3) == 4000 && policy.delayForAttempt(4) == 8000 &&
              policy.delayForAttempt(9) == 8000,
          "backoff exponential capped");
    const std::string mic = "mic-usb";
    {
        CaptureController c;
        c.setSelectedDevice(mic);
        c.failed(Failure::DeviceError);
        expect(c, State::Stopped, 0, 0, "failure without intent ignored");
    }
    {
        CaptureController c;
        c.setSelectedDevice(mic);
        c.startRequested();
        c.started();
        c.failed(Failure::DeviceError);
        expect(c, State::WaitingRetry, 1, 1000, "failure -> WaitingRetry 1s");
        c.failed(Failure::DeviceError);
        expect(c, State::WaitingRetry, 1, 1000, "duplicate failure ignored");
        c.attemptStarted();
        c.started();
        expect(c, State::Running, 0, 0, "stream up resets streak");
    }
    {
        CaptureController c;
        c.setSelectedDevice(mic);
        c.startRequested();
        c.deviceRemoved("other-mic");
        expect(c, State::Running, 0, 0, "other device removal ignored");
        c.deviceRemoved(mic);
        expect(c, State::WaitingDevice, 0, 8000, "selected gone -> WaitingDevice");
        c.deviceAvailable("other-mic");
        expect(c, State::WaitingDevice, 0, 8000, "other return ignored");
        c.deviceAvailable(mic);
        expect(c, State::Running, 0, 0, "selected return resumes");
        check(c.selectedDevice() == mic, "selected device stored as std::string");
    }
    {
        CaptureController c;
        c.setSelectedDevice("");
        c.startRequested();
        c.deviceRemoved("");
        expect(c, State::Running, 0, 0, "empty id never parks");
    }
    {
        CaptureController c;
        c.setSelectedDevice(mic);
        c.startRequested();
        c.failed(Failure::Fatal);
        expect(c, State::Failed, 0, 0, "fatal -> Failed");
        c.stopRequested();
        expect(c, State::Stopped, 0, 0, "stop after Failed");
    }
    {
        Policy custom{500, 2000, 3};
        CaptureController c(custom);
        c.setSelectedDevice(mic);
        c.startRequested();
        c.failed(Failure::DeviceError);
        expect(c, State::WaitingRetry, 1, 500, "custom first retry 500ms");
        c.attemptStarted();
        c.failed(Failure::DeviceError);
        expect(c, State::WaitingRetry, 2, 1000, "custom second retry 1s");
        c.attemptStarted();
        c.failed(Failure::DeviceError);
        expect(c, State::Failed, 3, 0, "custom budget exhausted");
    }
    {
        // Flapping guard: with minUptimeMs set, a started() after a
        // quick death must NOT forgive the streak, so an open-die loop
        // still exhausts the budget. Time is real here (the guard reads
        // the steady clock), so the "quick" run is simply immediate.
        Policy flap{1000, 8000, 3};
        flap.minUptimeMs = 60000;  // any immediate death is "quick"
        CaptureController c(flap);
        c.setSelectedDevice(mic);
        c.startRequested();
        c.started();  // stream up
        c.failed(Failure::DeviceError);  // dies immediately -> quick
        expect(c, State::WaitingRetry, 1, 1000, "flap guard: first quick death retries");
        c.attemptStarted();
        c.started();  // up again right away: streak NOT forgiven
        check(c.attempts() == 1, "flap guard: started() keeps the streak after quick death");
        c.failed(Failure::DeviceError);
        expect(c, State::WaitingRetry, 2, 2000, "flap guard: second quick death retries");
        c.attemptStarted();
        c.started();
        c.failed(Failure::DeviceError);
        expect(c, State::Failed, 3, 0, "flap guard: quick-death loop exhausts");
    }
    {
        // Output endpoint is tracked too: its loss parks, its return
        // resumes, and a quick-death cycle through WaitingDevice must
        // not reset the streak via deviceAvailable().
        Policy flap{1000, 8000, 3};
        flap.minUptimeMs = 60000;
        CaptureController c(flap);
        c.setSelectedDevice(mic);
        c.setSelectedOutputDevice("out-usb");
        c.startRequested();
        c.deviceRemoved("out-usb");
        expect(c, State::WaitingDevice, 0, 8000, "output loss parks");
        c.deviceAvailable("out-usb");
        expect(c, State::Running, 0, 0, "output return resumes");
        c.started();
        c.failed(Failure::DeviceError);  // quick death
        expect(c, State::WaitingRetry, 1, 1000, "quick death after output return retries");
        c.deviceRemoved(mic);
        expect(c, State::WaitingDevice, 1, 8000, "input loss parks keeping streak");
        c.deviceAvailable(mic);
        check(c.attempts() == 1, "device return after quick death keeps streak");
        c.attemptStarted();
        c.started();
        c.failed(Failure::DeviceError);
        expect(c, State::WaitingRetry, 2, 2000, "second quick death via park retries harder");
    }
    {
        // Stop during recovery: stale callbacks after stopRequested
        // must be ignored in every state (retry, device park, failed).
        CaptureController c;
        c.setSelectedDevice(mic);
        c.setSelectedOutputDevice("out-usb");
        c.startRequested();
        c.failed(Failure::DeviceError);
        expect(c, State::WaitingRetry, 1, 1000, "stop-test: waiting retry");
        c.stopRequested();
        expect(c, State::Stopped, 0, 0, "stop during WaitingRetry settles");
        c.failed(Failure::DeviceError);
        expect(c, State::Stopped, 0, 0, "stale failure after stop ignored");
        c.started();
        expect(c, State::Stopped, 0, 0, "stale started() after stop ignored");
        c.deviceRemoved(mic);
        expect(c, State::Stopped, 0, 0, "stale removal after stop ignored");
        c.deviceAvailable(mic);
        expect(c, State::Stopped, 0, 0, "stale return after stop ignored");

        CaptureController p;
        p.setSelectedDevice(mic);
        p.startRequested();
        p.deviceRemoved("out-usb");  // not selected output here: ignored
        expect(p, State::Running, 0, 0, "unselected output removal ignored");
        p.failed(Failure::DeviceMissing);
        expect(p, State::WaitingDevice, 0, 8000, "stop-test: parked on device");
        p.stopRequested();
        expect(p, State::Stopped, 0, 0, "stop during WaitingDevice settles");
        p.deviceAvailable(mic);
        expect(p, State::Stopped, 0, 0, "return after stop-during-park ignored");
    }
    {
        // Counterpoint: a healthy-length run (minUptimeMs=0 in the
        // default policy reading) still forgives immediately.
        CaptureController c;
        c.setSelectedDevice(mic);
        c.startRequested();
        c.failed(Failure::DeviceError);
        c.attemptStarted();
        c.started();
        check(c.attempts() == 0, "default policy: started() forgives as before");
    }
}

static void testDeviceSelection() {
    using voracle::core::Entry;
    using voracle::core::RefreshController;
    RefreshController rc;
    check(rc.request() && rc.generation() == 1, "refresh first request starts");
    check(!rc.request(), "refresh coalesces while running");
    bool restart = false;
    check(rc.finish(1, restart) && restart && rc.generation() == 2, "coalesced follow-up");
    check(rc.finish(2, restart) && !restart, "follow-up completes");
    check(!rc.finish(1, restart), "stale generation dropped");
    rc.invalidate();
    check(!rc.request() && rc.closed(), "closed after invalidate");

    std::vector<Entry> entries{{"a", "A", true}, {"b", "B", true}, {"c", "C", false}};
    auto r1 = voracle::core::restoreSelection(entries, "b", true, "a");
    check(r1.index == 1 && !r1.appendUnavailable, "restore by id");
    auto r2 = voracle::core::restoreSelection(entries, "gone", true, "a");
    check(r2.appendUnavailable && r2.index == 3, "absent selected -> unavailable tail");
    auto r3 = voracle::core::restoreSelection(entries, "", true, "b");
    check(r3.index == 1, "empty previous -> default id");
    auto r4 = voracle::core::restoreSelection(entries, "", false, "zzz");
    check(r4.index == 0, "no previous/no default -> first");
    auto r5 = voracle::core::restoreSelection({}, "", false, "");
    check(r5.index == -1, "empty list -> no selection");
    check(voracle::core::selectionPresent(entries, 1), "enabled entry present");
    check(!voracle::core::selectionPresent(entries, 2), "disabled entry absent");
    check(!voracle::core::selectionPresent(entries, 9), "out of range absent");
}

static void testPackIds() {
    check(voracle::core::isValidPackId("mypack"), "pack id ok");
    check(voracle::core::isValidPackId("my-pack_1.2"), "pack id with separators ok");
    check(!voracle::core::isValidPackId("con"), "reserved con refused");
    check(!voracle::core::isValidPackId("con.txt"), "reserved con.txt refused");
    check(!voracle::core::isValidPackId("COM3"), "uppercase pack id refused");
    check(!voracle::core::isValidPackId("../escape"), "traversal refused");
    check(!voracle::core::isValidPackId("a..b"), "double dot refused");
    check(!voracle::core::isValidPackId("trailing-"), "trailing separator refused");
    check(!voracle::core::isValidPackId(""), "empty pack id refused");
    check(std::string(voracle::core::kOfficialPackId) == "official-flamingo", "official id");
    // Official id is shape-valid; refusal happens in the store, not here.
    check(voracle::core::isValidPackIdShape("official-flamingo"), "official shape valid");
    check(voracle::core::isValidVoiceId("alice-1"), "voice id ok");
    check(voracle::core::isValidVoiceId("Alice.Smith"), "voice id case/dots ok");
    check(!voracle::core::isValidVoiceId("alice:1"), "colon voice id refused");
    check(!voracle::core::isValidVoiceId("alice..1"), "voice double dot refused");
    check(voracle::core::namespacedId("mypack", "alice") == "mypack:alice", "namespaced id");
    check(voracle::core::namespacedId("official-flamingo", "v0") == "official-flamingo:v0",
          "namespaced official id");
}

int main() {
    testLiveSettings();
    testRecovery();
    testDeviceSelection();
    testPackIds();
    std::cout << (failures ? "FAILURES: " : "ALL OK, failures: ") << failures << "\n";
    return failures ? 1 : 0;
}
