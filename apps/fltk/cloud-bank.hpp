#pragma once
// Online voice bank: fetches the index, installs voices and plays samples.
//
// Nothing goes online until the bank page asks for it. One detached worker
// owns all network and disk work; the GUI thread polls snapshots. Every file
// is checked against the SHA-256 of the index before it gets its final name.
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <condition_variable>
#include <string>
#include <vector>

#include "voice-bank.hpp"

namespace voracle::fltk {

class CloudBank {
public:
    enum class Index { Idle, Loading, Ready, Failed };
    enum class Voice { Remote, Busy, Ready, Failed };

    CloudBank(std::string root, std::string builtinModels);
    ~CloudBank();
    CloudBank(const CloudBank &) = delete;
    CloudBank &operator=(const CloudBank &) = delete;

    // Local only: voices installed earlier, readable without any network.
    std::vector<core::BankVoice> installed();

    void loadIndex();
    void install(const std::string &voiceId);
    bool remove(const std::string &voiceId);
    void preview(const std::string &voiceId);  // same id again stops it
    static void stopPreview();

    Index indexState() const;
    std::vector<core::BankVoice> voices() const;
    Voice voiceState(const std::string &voiceId) const;
    // Changes whenever a snapshot is worth re-reading.
    std::uint64_t revision() const;
    std::string playing() const;
    std::string modelsDir() const;
    // JPEG bytes of a portrait, empty when unavailable.
    std::string portrait(const core::BankVoice &voice) const;

private:
    struct State;
    struct Job {
        enum Kind { LoadIndex, Install, Preview } kind;
        std::string id;
    };
    void push(Job job);
    static void run(std::shared_ptr<State> state);
    std::shared_ptr<State> state_;
};

}  // namespace voracle::fltk
