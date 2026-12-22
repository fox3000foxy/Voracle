#pragma once
// GUI-independent session controller.
//
// Owns everything a frontend needs to drive a conversion session without
// duplicating policy: the capture-recovery state machine (core/
// audio-recovery.hpp), device selection restore/coalescing (core/
// device-selection.hpp), live settings application (core/settings-store
// .hpp + core/live-settings.hpp) and the status-line text (localized via
// core/text-catalog.hpp). Frontends (Qt, FLTK, CLI) translate user
// actions into controller calls and render controller state; the state
// transitions themselves are pure and unit-tested here.
//
// Threading: the controller is touched from the frontend thread except
// the worker callbacks (onStreamUp/onReport/onStage), which arrive on
// the capture thread. Callbacks therefore only store atomics / snapshot
// under a mutex; the frontend polls takeEvent() from its event loop
// (FLTK timeout, Qt queued signal, CLI poll) — no locks are ever held
// across the audio path.
#include "audio-recovery.hpp"
#include "device-selection.hpp"
#include <atomic>
#include <cmath>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

namespace voracle::core {

struct SessionConfig {
    std::string modelsDir;
    int speaker = 0;
    int voicePitch = 0;
    int bufferMs = 350;
    std::string inputId;   // empty = system default (Linux)
    std::string outputId;  // empty = system default (Linux)
    std::string environmentId = "off";
    std::string environmentPath;  // opus asset path when profile != off
    float environmentVoiceDb = 0;
    float environmentAmbienceDb = -45;
    float environmentLowpassHz = 0;
};

struct ReportLine {
    double rtf = 0;        // compute time / 1 s over the last 100 frames
    double inDb = 0, outDb = 0;
    double loopWall = 0;   // wall seconds for the last 100 frames
    long capMs = 0, outMs = 0, resyncs = 0;
    bool valid = false;
};

enum class ControllerEvent { None, StateChanged, ReportUpdated, StageChanged, Finished, Error };

class Controller {
public:
    explicit Controller(recovery::Policy policy = {}) : recovery_(policy) {}

    // --- session lifecycle -------------------------------------------------
    bool start(const SessionConfig &cfg) {
        if (running_) return false;
        cfg_ = cfg;
        recovery_.setSelectedDevice(cfg.inputId);
        recovery_.setSelectedOutputDevice(cfg.outputId);
        recovery_.startRequested();
        running_ = true;
        stage_ = 0;
        pushEvent(ControllerEvent::StateChanged);
        return true;
    }
    void stop() {
        if (!running_) return;
        recovery_.stopRequested();
        stopFlag_.store(true);
        pushEvent(ControllerEvent::StateChanged);
    }
    bool running() const { return running_.load(); }
    std::atomic<bool> &stopFlag() { return stopFlag_; }
    const std::atomic<bool> &stopFlag() const { return stopFlag_; }
    const SessionConfig &config() const { return cfg_; }

    // --- worker-thread callbacks ------------------------------------------
    void onStage(int stage) {
        if (stage_.load() == stage) return;  // stage only advances 0 -> 1
        stage_.store(stage);
        pushEvent(ControllerEvent::StageChanged);
    }
    void onStreamUp() {
        recovery_.started();
        pushEvent(ControllerEvent::StateChanged);
    }
    void onReport(double rtf, double inDb, double outDb, double loopWall,
                  long capMs, long outMs, long resyncs) {
        {
            std::lock_guard<std::mutex> lock(reportMutex_);
            report_ = {rtf, inDb, outDb, loopWall, capMs, outMs, resyncs, true};
        }
        reportGen_.fetch_add(1, std::memory_order_relaxed);
        pushEvent(ControllerEvent::ReportUpdated);
    }
    std::uint64_t reportGeneration() const {
        return reportGen_.load(std::memory_order_relaxed);
    }
    void onDeviceError(const std::string &message) {
        recovery_.failed(recovery::Failure::DeviceError);
        setLastError(message);
        if (recovery_.state() == recovery::State::Failed)
            pushEvent(ControllerEvent::Error);
        else
            pushEvent(ControllerEvent::StateChanged);
    }
    void onFatalError(const std::string &message) {
        recovery_.failed(recovery::Failure::Fatal);
        setLastError(message);
        pushEvent(ControllerEvent::Error);
    }
    // Worker-thread recovery steps (mirrors the Qt AudioWorker loop):
    // selected device absent at (re)start -> park in WaitingDevice
    // without consuming the retry budget.
    void onDeviceMissing() {
        recovery_.failed(recovery::Failure::DeviceMissing);
        if (recovery_.state() == recovery::State::Failed) {
            setLastError(std::string());
            pushEvent(ControllerEvent::Error);
        } else {
            pushEvent(ControllerEvent::StateChanged);
        }
    }
    // A selected endpoint disappeared (worker thread, drained from the
    // OS notification queue at loop top): parks without budget spend.
    void onDeviceRemoved(const std::string &id) {
        recovery_.deviceRemoved(id);
        pushEvent(ControllerEvent::StateChanged);
    }
    // Selected devices are back (checked on the worker thread at loop top).
    void onDeviceAvailable() {
        recovery_.deviceAvailable(cfg_.inputId);
        recovery_.deviceAvailable(cfg_.outputId);
        pushEvent(ControllerEvent::StateChanged);
    }
    // A (re)attempt is about to open the stream (no event, like Qt).
    void onAttemptStarted() { recovery_.attemptStarted(); }
    std::uint64_t deviceHintGeneration() const {
        return deviceHintGen_.load(std::memory_order_relaxed);
    }
    void onFinished() {
        running_.store(false);
        stopFlag_.store(false);
        pushEvent(ControllerEvent::Finished);
    }

    // --- recovery helpers (worker thread; mirrors main.cpp policy) -------
    recovery::State state() const { return recovery_.state(); }
    int nextDelayMs() const { return recovery_.nextDelayMs(); }
    int attempts() const { return recovery_.attempts(); }
    int stage() const { return stage_.load(); }
    std::string lastError() const {
        std::lock_guard<std::mutex> lock(reportMutex_);
        return lastError_;
    }

    // --- device selection --------------------------------------------------
    void setEnumeration(Enumeration enumeration) {
        std::lock_guard<std::mutex> lock(enumMutex_);
        enumeration_ = std::move(enumeration);
        enumerationReady_ = true;
    }
    bool enumerationReady() const {
        std::lock_guard<std::mutex> lock(enumMutex_);
        return enumerationReady_;
    }
    Enumeration enumeration() const {
        std::lock_guard<std::mutex> lock(enumMutex_);
        return enumeration_;
    }
    bool selectionValid() const { return selectionValidFor(cfg_.inputId, cfg_.outputId); }

    bool selectionValidFor(const std::string &inputId, const std::string &outputId) const {
        std::lock_guard<std::mutex> lock(enumMutex_);
        if (!enumerationReady_) return false;
        auto present = [](const std::vector<Entry> &v, const std::string &id) {
            for (const auto &e : v)
                if (e.id == id && e.enabled) return true;
            return id.empty();  // empty id = system default, always present
        };
        return present(enumeration_.inputs, inputId) && present(enumeration_.outputs, outputId);
    }

    // Hotplug removal notification (UI thread, from the OS callback):
    // only bumps the hint generation -- the state machine stays
    // worker-owned; the worker observes the loss at its next presence
    // check or via the stream error that follows.
    void notifyDeviceRemoved() {
        deviceHintGen_.fetch_add(1, std::memory_order_relaxed);
    }

    // UI thread hotplug hint: bumps a generation the worker's backoff
    // sleep observes (Qt deviceEvents_ pattern), then wakes the frontend.
    // The recovery state machine itself is only touched on the worker.
    void notifyDeviceAvailable() {
        deviceHintGen_.fetch_add(1, std::memory_order_relaxed);
        pushEvent(ControllerEvent::StateChanged);
    }

    // --- events (frontend thread) -----------------------------------------
    // Ordered queue: a single overwriting slot loses transitions that
    // arrive inside one frontend poll (a single-slot design silently
    // lost transitions, e.g. StageChanged(1) overwritten by the next
    // StateChanged before the frontend read it). Consecutive duplicates are
    // coalesced (events carry no payload; handlers re-read snapshots),
    // and the queue is bounded by dropping the oldest beyond the cap.
    ControllerEvent takeEvent() {
        std::lock_guard<std::mutex> lock(eventMutex_);
        if (events_.empty()) return ControllerEvent::None;
        const ControllerEvent ev = events_.front();
        events_.pop_front();
        return ev;
    }
    ReportLine report() const {
        std::lock_guard<std::mutex> lock(reportMutex_);
        return report_;
    }

    // Status line identical in shape to the Qt worker message:
    // "RTF %1 | Loop %2s | Cap %3ms | Out %4ms | Resync %5 | In %6 | Out %7"
    static std::string formatReport(double rtf, double inDb, double outDb,
                                    double loopWall, long capMs, long outMs, long resyncs) {
        char buf[256];
        std::snprintf(buf, sizeof(buf),
                      "RTF %.2f | Loop %.2fs | Cap %ldms | Out %ldms | Resync %ld | In %.1f | Out %.1f",
                      rtf, loopWall, capMs, outMs, resyncs, inDb, outDb);
        return buf;
    }
    std::string reportLine() const {
        const ReportLine r = report();
        return r.valid ? formatReport(r.rtf, r.inDb, r.outDb, r.loopWall, r.capMs, r.outMs,
                                      r.resyncs)
                       : std::string();
    }

private:
    void setLastError(const std::string &message) {
        std::lock_guard<std::mutex> lock(reportMutex_);
        lastError_ = message;
    }
    void pushEvent(ControllerEvent ev) {
        std::lock_guard<std::mutex> lock(eventMutex_);
        if (!events_.empty() && events_.back() == ev) return;  // coalesce
        constexpr std::size_t kMaxEvents = 64;
        if (events_.size() >= kMaxEvents) events_.pop_front();
        events_.push_back(ev);
    }

    recovery::CaptureController recovery_;
    SessionConfig cfg_;
    std::atomic<bool> running_{false};
    std::atomic<bool> stopFlag_{false};
    std::atomic<int> stage_{0};
    std::atomic<std::uint64_t> reportGen_{0};
    std::atomic<std::uint64_t> deviceHintGen_{0};
    mutable std::mutex eventMutex_;
    std::deque<ControllerEvent> events_;
    std::string lastError_;  // guarded by reportMutex_
    mutable std::mutex reportMutex_;
    ReportLine report_;
    mutable std::mutex enumMutex_;
    Enumeration enumeration_;
    bool enumerationReady_ = false;
};

}  // namespace voracle::core
