#pragma once
// Asynchronous audio-device enumeration for the desktop UI.
//
// The backend enumeration itself is allowed to block (Windows: native
// MMDevice COM calls, see windows-mmdevice.hpp; Linux: pactl subprocesses),
// so it always runs on a worker thread via enumerateDevices() below. Only
// plain value data crosses threads: QList<Entry> plus the default-device
// ids. All widget work stays on the GUI thread in main.cpp, which uses
// RefreshController to coalesce refresh requests (initial load, hotplug
// signals, the Linux polling timer) into at most one running enumeration
// plus one follow-up, and to drop stale results after shutdown.
//
// Selection semantics are unchanged from the previous synchronous refresh:
// restore by id, a previously selected but now-absent device stays as a
// disabled "unavailable" entry (never silently replaced), otherwise the
// system default, otherwise the first entry. Linux always prepends the
// synthetic "Default" entry (empty id) in the GUI apply step, on top of the
// raw pactl names returned here.
//
// Windows ids are the native MMDevice endpoint ids (UTF-8) activated
// directly by the WASAPI streams in live.hpp (windows-wasapi.hpp); labels
// are the endpoint friendly names. They are byte-identical to
// QAudioDevice::id()/description() under Qt's default windows backend (see
// windows-mmdevice.hpp), which is what the optional Qt cross-check compares.
#include <QByteArray>
#include <QList>
#include <QMetaType>
#include <QProcess>
#include <QString>
#ifdef _WIN32
#include "windows-mmdevice.hpp"
#endif
#include <atomic>
#include <chrono>
#include <cstdlib>

namespace voracle::devices {

struct Entry {
    QByteArray id;      // backend id (empty = system default on Linux)
    QString label;      // display text (Windows description, Linux pactl name)
    bool enabled = true;
};

struct Enumeration {
    QList<Entry> inputs;
    QList<Entry> outputs;
    QByteArray defaultInput;   // Windows only; unused on Linux
    QByteArray defaultOutput;  // Windows only; unused on Linux
    qint64 durationMs = 0;     // worker-side enumeration wall time
};

// Coalesces refresh requests. GUI thread only; no internal locking.
//
// request(): true when the caller must start a new enumeration now; false
// when one is already running (the request is remembered and finish() will
// ask for exactly one follow-up run no matter how many requests arrived).
// finish(gen): true when the result for `gen` is current and may be applied;
// `restart` is set when a coalesced follow-up is required, in which case
// generation() has already advanced to the follow-up's generation. Stale
// generations and any result after invalidate() are dropped.
class RefreshController {
public:
    bool request() {
        if (closed_) return false;
        if (running_) {
            pending_ = true;
            return false;
        }
        running_ = true;
        pending_ = false;
        ++generation_;
        return true;
    }
    quint64 generation() const { return generation_; }
    bool running() const { return running_; }
    bool finish(quint64 gen, bool &restart) {
        restart = false;
        if (closed_ || gen != generation_) return false;
        if (pending_) {
            pending_ = false;
            ++generation_;
            restart = true;  // running_ stays true for the follow-up
        } else {
            running_ = false;
        }
        return true;
    }
    // Shutdown while detection may be pending: late results are dropped and
    // no new enumeration is started.
    void invalidate() {
        closed_ = true;
        pending_ = false;
        ++generation_;
    }
    bool closed() const { return closed_; }

private:
    quint64 generation_ = 0;
    bool running_ = false, pending_ = false, closed_ = false;
};

struct Restore {
    int index = -1;
    bool appendUnavailable = false;  // index == entries.size(): append disabled entry
};

// Pure selection restore (mirrors the previous in-widget logic).
inline Restore restoreSelection(const QList<Entry> &entries, const QByteArray &previousId,
                                bool havePrevious, const QByteArray &defaultId) {
    Restore restore;
    if (havePrevious) {
        for (int i = 0; i < entries.size(); ++i)
            if (entries[i].id == previousId) { restore.index = i; return restore; }
        if (!previousId.isEmpty()) {
            restore.appendUnavailable = true;
            restore.index = entries.size();
            return restore;
        }
    }
    for (int i = 0; i < entries.size(); ++i)
        if (entries[i].id == defaultId) { restore.index = i; return restore; }
    restore.index = entries.isEmpty() ? -1 : 0;
    return restore;
}

inline bool selectionPresent(const QList<Entry> &entries, int index) {
    return index >= 0 && index < entries.size() && entries[index].enabled;
}

// Parse `pactl list short <sources|sinks>` output: tab-separated, the device
// name (field 1) doubles as the id.
inline QList<Entry> parsePactlShort(const QString &output) {
    QList<Entry> entries;
    for (const auto &line : output.split(QLatin1Char('\n'))) {
        const auto fields = line.split(QLatin1Char('\t'));
        if (fields.size() > 1 && !fields[1].isEmpty())
            entries.append({fields[1].toUtf8(), fields[1], true});
    }
    return entries;
}

#ifdef _WIN32
// Presence of a selected device by id (friendly name accepted, matching
// live.hpp's historical matching). Presence checks are the only native
// callers besides enumeration, so they never load Qt's multimedia backend
// just to re-check a list. An empty id is the system default: always
// present. The caller caches one enumeration per recovery attempt.
inline bool nativeDevicePresent(const QString &id, bool isInput) {
    if (id.isEmpty()) return true;
    const win::NativeEnumeration current = win::enumerateEndpoints();
    return win::endpointPresent(isInput ? current.inputs : current.outputs, id);
}
inline bool nativeSelectionPresent(const QList<Entry> &entries, int index) {
    return selectionPresent(entries, index);
}
#endif

// Per-call pactl timeout (ms). VORACLE_PACTL_TIMEOUT_MS overrides the 1000ms
// default (clamped to [50, 30000]); used by the slow-pactl smoke test.
inline int pactlTimeoutMs() {
    const char *value = std::getenv("VORACLE_PACTL_TIMEOUT_MS");
    if (!value) return 1000;
    const int ms = std::atoi(value);
    return ms < 50 ? 1000 : (ms > 30000 ? 30000 : ms);
}

// Runs one pactl listing and returns its stdout (empty on any failure).
// Blocking with sliced waits so a shutdown `cancel` flag (or the timeout) is
// honoured promptly. Worker thread only.
inline QString runPactlList(const char *kind, int timeoutMs,
                            const std::atomic<bool> *cancel = nullptr) {
    QProcess proc;
    proc.start(QStringLiteral("pactl"),
               {QStringLiteral("list"), QStringLiteral("short"), QLatin1String(kind)});
    if (!proc.waitForStarted(200)) return {};
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(timeoutMs);
    while (!proc.waitForFinished(50)) {
        if ((cancel && cancel->load()) || std::chrono::steady_clock::now() >= deadline) {
            proc.kill();
            proc.waitForFinished(200);
            return {};
        }
    }
    if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) return {};
    return QString::fromUtf8(proc.readAllStandardOutput());
}

// Full enumeration. Blocking: call on the device worker thread only, never
// from the GUI thread. `cancel` (Linux) aborts between/inside pactl calls.
inline Enumeration enumerateDevices(const std::atomic<bool> *cancel = nullptr) {
    Enumeration result;
    const auto started = std::chrono::steady_clock::now();
#ifdef _WIN32
    // Native MMDevice enumeration (windows-mmdevice.hpp): milliseconds,
    // and no Qt multimedia backend load on the refresh path. `cancel` is
    // honoured between endpoints; each list is short.
    const win::NativeEnumeration native = win::enumerateEndpoints(cancel);
    for (const auto &endpoint : native.inputs)
        result.inputs.append({endpoint.id, endpoint.label, true});
    for (const auto &endpoint : native.outputs)
        result.outputs.append({endpoint.id, endpoint.label, true});
    result.defaultInput = native.defaultInput;
    result.defaultOutput = native.defaultOutput;
#else
    const int timeout = pactlTimeoutMs();
    result.inputs = parsePactlShort(runPactlList("sources", timeout, cancel));
    if (!cancel || !cancel->load())
        result.outputs = parsePactlShort(runPactlList("sinks", timeout, cancel));
#endif
    result.durationMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now() - started)
                            .count();
    return result;
}

}  // namespace voracle::devices

Q_DECLARE_METATYPE(voracle::devices::Enumeration)
