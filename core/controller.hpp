#pragma once
// GUI-independent session controller (2.6.0 phase 2).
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
        stage_.store(stage);
        pushEvent(ControllerEvent::StageChanged);
    }
    void onStreamUp() {
        recovery_.started();
        pushEvent(ControllerEvent::StateChanged);
    }
    void onReport(double rtf, double inDb, double outDb, double loopWall,
                  long capMs, long outMs, long resyncs) {
        std::lock_guard<std::mutex> lock(reportMutex_);
        report_ = {rtf, inDb, outDb, loopWall, capMs, outMs, resyncs, true};
    }
    void onDeviceError(const std::string &message) {
        recovery_.failed(recovery::Failure::DeviceError);
        lastError_ = message;
        if (recovery_.state() == recovery::State::Failed)
            pushEvent(ControllerEvent::Error);
        else
            pushEvent(ControllerEvent::StateChanged);
    }
    void onFatalError(const std::string &message) {
        recovery_.failed(recovery::Failure::Fatal);
        lastError_ = message;
        pushEvent(ControllerEvent::Error);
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
    std::string lastError() const { return lastError_; }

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

    void notifyDeviceAvailable() {
        std::string id;
        {
            std::lock_guard<std::mutex> lock(enumMutex_);
            id = cfg_.inputId;
        }
        recovery_.deviceAvailable(id);
        pushEvent(ControllerEvent::StateChanged);
    }

    // --- events (frontend thread) -----------------------------------------
    ControllerEvent takeEvent() { return pendingEvent_.exchange(ControllerEvent::None); }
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
    void pushEvent(ControllerEvent ev) { pendingEvent_.store(ev); }

    recovery::CaptureController recovery_;
    SessionConfig cfg_;
    std::atomic<bool> running_{false};
    std::atomic<bool> stopFlag_{false};
    std::atomic<int> stage_{0};
    std::atomic<ControllerEvent> pendingEvent_{ControllerEvent::None};
    std::string lastError_;
    mutable std::mutex reportMutex_;
    ReportLine report_;
    mutable std::mutex enumMutex_;
    Enumeration enumeration_;
    bool enumerationReady_ = false;
};

}  // namespace voracle::core
