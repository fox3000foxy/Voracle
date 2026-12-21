#pragma once
// GUI-independent device selection logic for the desktop live path.
//
// Pure value logic (moved from apps/desktop/device-enumeration.hpp in the
// 2.6.0 phase-1 extraction): refresh coalescing plus selection restore.
// Device ids are std::string (UTF-8 backend ids; empty = system default on
// Linux). No Qt types cross this boundary; the Qt enumeration (pactl /
// MMDevice) stays in apps/desktop/device-enumeration.hpp and fills these
// structs, so a future non-Qt frontend reuses the same policy verbatim.
#include <cstdint>
#include <string>
#include <vector>

namespace voracle::core {

struct Entry {
    std::string id;     // backend id (empty = system default on Linux)
    std::string label;  // display text (UTF-8)
    bool enabled = true;
};

struct Enumeration {
    std::vector<Entry> inputs;
    std::vector<Entry> outputs;
    std::string defaultInput;   // Windows only; unused on Linux
    std::string defaultOutput;  // Windows only; unused on Linux
    std::int64_t durationMs = 0;  // worker-side enumeration wall time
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
    std::uint64_t generation() const { return generation_; }
    bool running() const { return running_; }
    bool finish(std::uint64_t gen, bool &restart) {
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
    std::uint64_t generation_ = 0;
    bool running_ = false, pending_ = false, closed_ = false;
};

struct Restore {
    int index = -1;
    bool appendUnavailable = false;  // index == entries.size(): append disabled entry
};

// Pure selection restore (mirrors the previous in-widget logic).
inline Restore restoreSelection(const std::vector<Entry> &entries, const std::string &previousId,
                                bool havePrevious, const std::string &defaultId) {
    Restore restore;
    if (havePrevious) {
        for (std::size_t i = 0; i < entries.size(); ++i)
            if (entries[i].id == previousId) { restore.index = int(i); return restore; }
        if (!previousId.empty()) {
            restore.appendUnavailable = true;
            restore.index = int(entries.size());
            return restore;
        }
    }
    for (std::size_t i = 0; i < entries.size(); ++i)
        if (entries[i].id == defaultId) { restore.index = int(i); return restore; }
    restore.index = entries.empty() ? -1 : 0;
    return restore;
}

inline bool selectionPresent(const std::vector<Entry> &entries, int index) {
    return index >= 0 && index < int(entries.size()) && entries[size_t(index)].enabled;
}

}  // namespace voracle::core
