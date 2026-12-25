#include "cloud-bank.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <thread>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mmsystem.h>
#include <winhttp.h>
#endif

namespace voracle::fltk {

namespace fs = std::filesystem;
using core::BankFile;
using core::BankIndex;
using core::BankVoice;

namespace {

constexpr const char *kBankUrl = "https://github.com/fox3000foxy/Voracle/releases/download/voice-bank-v1/";
constexpr std::int64_t kMaxIndexBytes = 4 * 1024 * 1024;

// VORACLE_BANK_URL points tests and private mirrors at another bank.
std::string bankUrl() {
    const char *custom = std::getenv("VORACLE_BANK_URL");
    std::string url = custom && *custom ? custom : kBankUrl;
    if (url.back() != '/') url += '/';
    return url;
}

using Sink = std::function<bool(const char *, std::size_t)>;

#ifdef _WIN32
struct Handle {
    HINTERNET h = nullptr;
    ~Handle() { if (h) WinHttpCloseHandle(h); }
};
// WinHTTP keeps certificate checks on and never follows https -> http.
bool httpGet(const std::string &url, const Sink &sink) {
    const std::wstring wide(url.begin(), url.end());  // ASCII by construction
    wchar_t host[256] = {}, path[2048] = {};
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.lpszHostName = host;
    parts.dwHostNameLength = 255;
    parts.lpszUrlPath = path;
    parts.dwUrlPathLength = 2047;
    if (!WinHttpCrackUrl(wide.c_str(), 0, 0, &parts)) return false;
    Handle session, connection, request;
    session.h = WinHttpOpen(L"Voracle", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                            WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session.h) return false;
    WinHttpSetTimeouts(session.h, 10000, 10000, 15000, 15000);
    connection.h = WinHttpConnect(session.h, host, parts.nPort, 0);
    if (!connection.h) return false;
    request.h = WinHttpOpenRequest(connection.h, L"GET", path, nullptr, WINHTTP_NO_REFERER,
                                   WINHTTP_DEFAULT_ACCEPT_TYPES,
                                   parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0);
    if (!request.h || !WinHttpSendRequest(request.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                                          WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.h, nullptr))
        return false;
    DWORD status = 0, size = sizeof(status);
    if (!WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX) ||
        status != 200)
        return false;
    std::vector<char> buf(1 << 16);
    for (;;) {
        DWORD got = 0;
        if (!WinHttpReadData(request.h, buf.data(), DWORD(buf.size()), &got)) return false;
        if (!got) return true;
        if (!sink(buf.data(), got)) return false;
    }
}
#else
bool httpGet(const std::string &url, const Sink &sink) {
    for (char c : url)  // the URL goes through a shell
        if (!std::isalnum(static_cast<unsigned char>(c)) && !std::strchr(":/._-", c)) return false;
    std::FILE *pipe = ::popen(("curl -fsSL --max-time 300 '" + url + "'").c_str(), "r");
    if (!pipe) return false;
    std::vector<char> buf(1 << 16);
    bool ok = true;
    while (std::size_t got = std::fread(buf.data(), 1, buf.size(), pipe))
        if (!(ok = sink(buf.data(), got))) break;
    return ::pclose(pipe) == 0 && ok;
}
#endif

bool hasSize(const fs::path &path, std::int64_t size) {
    std::error_code ec;
    const auto actual = fs::file_size(path, ec);
    return !ec && std::int64_t(actual) == size;
}

}  // namespace

struct CloudBank::State {
    fs::path root, builtin;
    mutable std::mutex mutex;
    std::condition_variable wake;
    std::deque<Job> jobs;
    bool started = false;
    std::atomic<bool> stop{false};
    Index phase = Index::Idle;
    BankIndex index;
    std::map<std::string, Voice> status;
    std::uint64_t revision = 1;
    std::string playing;
    std::chrono::steady_clock::time_point playingUntil{};

    fs::path models() const { return root / "models"; }
    bool installed(const BankVoice &v) const {
        if (!hasSize(models() / v.model.name, v.model.size)) return false;
        for (const auto &f : index.shared)
            if (!hasSize(models() / f.name, f.size)) return false;
        return true;
    }
    bool readCachedIndex() {
        std::ifstream in(root / "index.json", std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        return !text.empty() && core::parseBankIndex(text, index);
    }
    void set(const std::string &id, Voice v) {
        std::lock_guard lock(mutex);
        status[id] = v;
        ++revision;
    }
    void setPhase(Index p) {
        std::lock_guard lock(mutex);
        phase = p;
        ++revision;
    }
    const BankVoice *find(const std::string &id) const {
        for (const auto &v : index.voices)
            if (v.id == id) return &v;
        return nullptr;
    }

    // Final name only once size and digest match.
    bool fetch(const BankFile &file, const fs::path &target) const {
        std::error_code ec;
        fs::create_directories(target.parent_path(), ec);
        const fs::path part = target.string() + ".part";
        std::int64_t total = 0;
        bool ok = false;
        {
            std::ofstream out(part, std::ios::binary | std::ios::trunc);
            ok = out && httpGet(bankUrl() + file.name, [&](const char *data, std::size_t n) {
                total += std::int64_t(n);
                return !stop.load() && total <= file.size && out.write(data, std::streamsize(n)).good();
            });
            out.close();
            ok = ok && !out.fail();
        }
        ok = ok && total == file.size && core::sha256File(part.string()) == file.sha256;
        if (ok) {
            fs::rename(part, target, ec);
            ok = !ec;
        }
        if (!ok) fs::remove(part, ec);
        return ok;
    }
    bool ensureShared(const BankFile &file) const {
        const fs::path target = models() / file.name;
        if (hasSize(target, file.size)) return true;
        // The built-in voices ship the same phone and pitch weights.
        const fs::path local = builtin / file.name;
        std::error_code ec;
        if (hasSize(local, file.size) && core::sha256File(local.string()) == file.sha256) {
            fs::create_directories(models(), ec);
            const fs::path part = target.string() + ".part";
            fs::copy_file(local, part, fs::copy_options::overwrite_existing, ec);
            if (!ec) fs::rename(part, target, ec);
            if (!ec) return true;
        }
        return fetch(file, target);
    }

    void doIndex() {
        std::string text;
        BankIndex fresh;
        const bool ok = httpGet(bankUrl() + "index.json", [&](const char *data, std::size_t n) {
                            text.append(data, n);
                            return !stop.load() && std::int64_t(text.size()) <= kMaxIndexBytes;
                        }) && core::parseBankIndex(text, fresh);
        const fs::path portraits = root / "portraits.bin";
        if (!ok || !((hasSize(portraits, fresh.portraits.size) &&
                      core::sha256File(portraits.string()) == fresh.portraits.sha256) ||
                     fetch(fresh.portraits, portraits))) {
            setPhase(Index::Failed);
            return;
        }
        std::error_code ec;
        const fs::path part = root / "index.json.part";
        std::ofstream(part, std::ios::binary | std::ios::trunc) << text;
        fs::rename(part, root / "index.json", ec);
        std::lock_guard lock(mutex);
        index = std::move(fresh);
        for (const auto &v : index.voices)
            if (installed(v)) status[v.id] = Voice::Ready;
        phase = Index::Ready;
        ++revision;
    }
    void doInstall(const std::string &id) {
        BankVoice voice;
        std::vector<BankFile> shared;
        {
            std::lock_guard lock(mutex);
            const BankVoice *v = find(id);
            if (!v) return;
            voice = *v;
            shared = index.shared;
        }
        bool ok = true;
        for (const auto &f : shared) ok = ok && ensureShared(f);
        const fs::path target = models() / voice.model.name;
        ok = ok && (hasSize(target, voice.model.size) || fetch(voice.model, target));
        set(id, ok ? Voice::Ready : Voice::Failed);
    }
    void doPreview(const std::string &id) {
        BankFile file;
        {
            std::lock_guard lock(mutex);
            const BankVoice *v = find(id);
            if (!v) return;
            file = v->preview;
        }
        const fs::path path = root / "previews" / file.name;
        const bool ok = hasSize(path, file.size) || fetch(file, path);
        std::lock_guard lock(mutex);
        if (playing != id) return;  // another sample was asked for meanwhile
        ++revision;
        if (!ok) {
            playing.clear();
            return;
        }
#ifdef _WIN32
        PlaySoundW(path.wstring().c_str(), nullptr, SND_FILENAME | SND_ASYNC | SND_NODEFAULT);
#else
        std::string quoted;
        for (char c : path.string()) quoted += c == '\'' ? std::string("'\\''") : std::string(1, c);
        (void)!std::system(("(aplay -q '" + quoted + "' || paplay '" + quoted + "') >/dev/null 2>&1 &").c_str());
#endif
        // 24 kHz mono 16-bit samples with a 44 byte header.
        playingUntil = std::chrono::steady_clock::now() + std::chrono::milliseconds((file.size - 44) / 48);
    }
};

CloudBank::CloudBank(std::string root, std::string builtinModels) : state_(std::make_shared<State>()) {
    state_->root = std::move(root);
    state_->builtin = std::move(builtinModels);
}
CloudBank::~CloudBank() {
    state_->stop.store(true);
    state_->wake.notify_all();
    stopPreview();
}

std::vector<BankVoice> CloudBank::installed() {
    std::lock_guard lock(state_->mutex);
    std::vector<BankVoice> out;
    if (state_->index.voices.empty() && !state_->readCachedIndex()) return out;
    for (const auto &v : state_->index.voices)
        if (state_->installed(v)) {
            state_->status[v.id] = Voice::Ready;
            out.push_back(v);
        }
    return out;
}

void CloudBank::push(Job job) {
    std::lock_guard lock(state_->mutex);
    // Samples are answered before queued downloads.
    if (job.kind == Job::Preview) state_->jobs.push_front(std::move(job));
    else state_->jobs.push_back(std::move(job));
    ++state_->revision;
    if (!state_->started) {
        state_->started = true;
        // Detached: a stalled connection must never delay quitting. The
        // worker keeps the state alive and leaves only .part files behind.
        std::thread(&CloudBank::run, state_).detach();
    }
    state_->wake.notify_one();
}

void CloudBank::run(std::shared_ptr<State> s) {
    for (;;) {
        Job job;
        {
            std::unique_lock lock(s->mutex);
            s->wake.wait(lock, [&] { return s->stop.load() || !s->jobs.empty(); });
            if (s->stop.load()) return;
            job = std::move(s->jobs.front());
            s->jobs.pop_front();
        }
        try {
            if (job.kind == Job::LoadIndex) s->doIndex();
            else if (job.kind == Job::Install) s->doInstall(job.id);
            else s->doPreview(job.id);
        } catch (const std::exception &) {
            if (job.kind == Job::LoadIndex) s->setPhase(Index::Failed);
            else if (job.kind == Job::Install) s->set(job.id, Voice::Failed);
        }
    }
}

void CloudBank::loadIndex() {
    {
        std::lock_guard lock(state_->mutex);
        if (state_->phase == Index::Loading || state_->phase == Index::Ready) return;
        state_->phase = Index::Loading;
    }
    push({Job::LoadIndex, {}});
}
void CloudBank::install(const std::string &id) {
    {
        std::lock_guard lock(state_->mutex);
        auto &v = state_->status[id];
        if (v == Voice::Busy || v == Voice::Ready) return;
        v = Voice::Busy;
    }
    push({Job::Install, id});
}
bool CloudBank::remove(const std::string &id) {
    std::lock_guard lock(state_->mutex);
    const BankVoice *v = state_->find(id);
    if (!v) return false;
    std::error_code ec;
    if (!fs::remove(state_->models() / v->model.name, ec) || ec) return false;
    state_->status[id] = Voice::Remote;
    ++state_->revision;
    return true;
}
void CloudBank::preview(const std::string &id) {
    stopPreview();
    {
        std::lock_guard lock(state_->mutex);
        const bool same = state_->playing == id;
        state_->playing = same ? std::string() : id;
        state_->playingUntil = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        ++state_->revision;
        if (same) return;
    }
    push({Job::Preview, id});
}
void CloudBank::stopPreview() {
#ifdef _WIN32
    PlaySoundW(nullptr, nullptr, 0);
#endif
}

CloudBank::Index CloudBank::indexState() const {
    std::lock_guard lock(state_->mutex);
    return state_->phase;
}
std::vector<BankVoice> CloudBank::voices() const {
    std::lock_guard lock(state_->mutex);
    return state_->index.voices;
}
CloudBank::Voice CloudBank::voiceState(const std::string &id) const {
    std::lock_guard lock(state_->mutex);
    const auto it = state_->status.find(id);
    return it == state_->status.end() ? Voice::Remote : it->second;
}
std::uint64_t CloudBank::revision() const {
    std::lock_guard lock(state_->mutex);
    if (!state_->playing.empty() && std::chrono::steady_clock::now() >= state_->playingUntil) {
        state_->playing.clear();
        ++state_->revision;
    }
    return state_->revision;
}
std::string CloudBank::playing() const {
    std::lock_guard lock(state_->mutex);
    return state_->playing;
}
std::string CloudBank::modelsDir() const { return state_->models().string(); }
std::string CloudBank::portrait(const BankVoice &v) const {
    std::string bytes(std::size_t(v.portraitSize), '\0');
    std::ifstream in(state_->root / "portraits.bin", std::ios::binary);
    if (!in.seekg(v.portraitOffset) || !in.read(bytes.data(), v.portraitSize)) return {};
    return bytes;
}

}  // namespace voracle::fltk
