#pragma once
// GUI-independent single-instance guard (2.6.0 phase 2).
//
// Same protocol as apps/desktop/single-instance.hpp, without Qt:
//   * an exclusive advisory lock (flock on Linux, where the Qt build uses
//     QLockFile on the same convention) in a private per-user directory;
//   * a unix-domain socket in that directory carrying one request,
//     "activate", which the primary answers by restoring its window
//     (the same showWindow path as the tray icon; capture untouched);
//   * AcquireMode::WaitForPrimaryExit for the internal restart handshake
//     (--voracle-restart): wait bounded time for the lock to free, never
//     notify the outgoing instance.
// Stale sockets are removed only while holding the lock. Failure is
// closed: a contender that cannot decide within the budget reports
// Failed with a diagnostic instead of running a second instance.
//
// Windows (2.6.0 phase 2, ported from Qt 2.5.0 apps/desktop/
// single-instance.cpp): a named pipe in the machine-global namespace
// named "voracle-<first 8 bytes of SHA-256(home UTF-8), hex>" (identical
// to Qt windowsServerNameForHome), the same activation protocol bytes
// ("voracle-activate-v1\n" / "voracle-activate-ack-v1\n"), and a
// LockFileEx byte lock on <directory>/voracle.lock instead of QLockFile.
// A Qt 2.5.0 primary and an FLTK primary therefore exclude each other
// exactly as two Qt instances do (same lock file, same pipe name, same
// request/ack), and the restart handshake (--voracle-restart) works
// across frontends. Linux is unchanged from phase 2 (flock + unix
// socket, "activate\n"/'k'): it shares the lock path convention with
// Qt but not the socket protocol, so on Linux a Qt and an FLTK primary
// still cannot run twice (lock conflicts are detected, never duplicated,
// just never cross-notified).
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <thread>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace voracle::instance {

enum class AcquireMode { ActivatePrimary, WaitForPrimaryExit };
enum class Role { Primary, DuplicateNotified, Failed };

struct Options {
    int totalBudgetMs = 3000;       // acquire deadline (ActivatePrimary)
    int restartBudgetMs = 10000;    // acquire deadline (WaitForPrimaryExit)
    int sliceMs = 50;               // unused on Windows (informational parity with Qt lockSliceMs)
    int activateSliceMs = 600;      // one activation attempt budget
    int pollSleepMs = 50;           // pause between loop iterations
    int listenAttempts = 3;         // pipe listen() attempts while holding the lock (Qt parity)
};

struct Paths {
    std::string directory;    // private per-user directory
    std::string lockPath;     // <directory>/voracle.lock
    std::string socketPath;   // POSIX: <directory>/voracle.sock; Windows: pipe name (no \\.\pipe\ prefix)
};

struct Result {
    Role role = Role::Failed;
    std::string diagnostic;   // set on Failed
};

// SHA-256 (FIPS 180-4), duplicated from core/pack-store.cpp's private
// copy so this header stays self-contained for the FLTK/CLI builds.
// (pack-store's Sha256 is in an anonymous namespace inside its .cpp.)
namespace si_detail {
struct Sha256 {
    std::uint32_t h[8]{0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                        0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    std::uint64_t total = 0;
    unsigned char buf[64]{};
    std::size_t buflen = 0;
    static std::uint32_t rotr(std::uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
    void block(const unsigned char *p) {
        static const std::uint32_t k[64] = {
            0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
            0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
            0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
            0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
            0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
            0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
            0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
            0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
        std::uint32_t w[64];
        for (int i = 0; i < 16; ++i)
            w[i] = (std::uint32_t(p[i * 4]) << 24) | (std::uint32_t(p[i * 4 + 1]) << 16) |
                   (std::uint32_t(p[i * 4 + 2]) << 8) | std::uint32_t(p[i * 4 + 3]);
        for (int i = 16; i < 64; ++i) {
            const std::uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const std::uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        std::uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; ++i) {
            const std::uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            const std::uint32_t ch = (e & f) ^ (~e & g);
            const std::uint32_t t1 = hh + S1 + ch + k[i] + w[i];
            const std::uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const std::uint32_t t2 = S0 + maj;
            hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }
    void update(const unsigned char *p, std::size_t n) {
        total += n;
        while (n) {
            const std::size_t take = std::min(n, sizeof(buf) - buflen);
            std::memcpy(buf + buflen, p, take);
            buflen += take; p += take; n -= take;
            if (buflen == sizeof(buf)) { block(buf); buflen = 0; }
        }
    }
    void digest(unsigned char out[32]) {
        const std::uint64_t bits = total * 8;
        const unsigned char pad = 0x80;
        update(&pad, 1);
        const unsigned char zero = 0;
        while (buflen != 56) update(&zero, 1);
        unsigned char lenb[8];
        for (int i = 0; i < 8; ++i) lenb[i] = static_cast<unsigned char>(bits >> (56 - 8 * i));
        std::memcpy(buf + buflen, lenb, 8);
        block(buf);
        for (int i = 0; i < 8; ++i)
            for (int s2 = 3; s2 >= 0; --s2) out[i * 4 + (3 - s2)] = static_cast<unsigned char>(h[i] >> (8 * s2));
    }
};
inline std::string sha256Hex(const std::string &input) {
    Sha256 ctx;
    ctx.update(reinterpret_cast<const unsigned char *>(input.data()), input.size());
    unsigned char d[32];
    ctx.digest(d);
    static const char *digits = "0123456789abcdef";
    std::string out;
    out.reserve(64);
    for (int i = 0; i < 32; ++i) { out += digits[d[i] >> 4]; out += digits[d[i] & 0xF]; }
    return out;
}
}  // namespace si_detail

// Windows pipe name, byte-identical to Qt 2.5.0
// windowsServerNameForHome(): "voracle-" + hex(first 8 bytes of
// SHA-256(homePath.toUtf8())). Pure function, testable on every platform.
inline std::string windowsPipeNameForHome(const std::string &homePath) {
    return "voracle-" + si_detail::sha256Hex(homePath).substr(0, 16);
}

inline Paths makeCorePaths(const std::string &directory) {
    Paths p;
    p.directory = directory;
    p.lockPath = directory + "/voracle.lock";
#ifdef _WIN32
    // No home known here: hash the directory itself. Production FLTK code
    // must use the home-based overload below for Qt interop; this form
    // stays deterministic (tests, explicit-paths callers).
    p.socketPath = windowsPipeNameForHome(directory);
#else
    p.socketPath = directory + "/voracle.sock";
    // sun_path is ~108 bytes; a too-long socket path fails closed below.
#endif
    return p;
}

// Production paths. `directory` is the per-user data dir (its parent
// conventions match the Qt build), `homePath` is the user's home dir
// string exactly as QStandardPaths::HomeLocation would produce it.
// On POSIX the home argument is unused (socket lives in directory).
inline Paths makeCorePaths(const std::string &directory, const std::string &homePath) {
    Paths p = makeCorePaths(directory);
#ifdef _WIN32
    p.socketPath = windowsPipeNameForHome(homePath);
#else
    (void)homePath;
#endif
    return p;
}

class SingleInstanceCore {
public:
    explicit SingleInstanceCore(Paths paths, Options options = {})
        : paths_(std::move(paths)), options_(options) {}
    ~SingleInstanceCore() { release(); }
    SingleInstanceCore(const SingleInstanceCore &) = delete;
    SingleInstanceCore &operator=(const SingleInstanceCore &) = delete;

    Result acquire(AcquireMode mode) {
        const int budget = mode == AcquireMode::WaitForPrimaryExit
                               ? options_.restartBudgetMs
                               : options_.totalBudgetMs;
        const auto deadline = std::chrono::steady_clock::now() +
                              std::chrono::milliseconds(budget);
        ensureDirectory();
        for (;;) {
#ifdef _WIN32
            const bool locked = tryLockWin();
#else
            const bool locked = tryLock();
#endif
            if (locked) {
                primary_ = true;
#ifdef _WIN32
                if (!startServerWin()) {
                    // Fail closed: never run a second instance unlocked.
                    releaseLockWin();
                    primary_ = false;
                    return failed("could not start the activation server while holding the lock; "
                                  "lock=" + paths_.lockPath + " pipe=" + paths_.socketPath);
                }
                listenPipeName_ = paths_.socketPath;
#else
                startServer();
#endif
                return {Role::Primary, ""};
            }
            if (mode == AcquireMode::WaitForPrimaryExit) {
                if (std::chrono::steady_clock::now() >= deadline)
                    return failed("timed out waiting for the previous instance to exit");
                sleepMs(options_.pollSleepMs);
                continue;
            }
#ifdef _WIN32
            const bool activated = tryActivateOnceWin();
#else
            const bool activated = tryActivateOnce();
#endif
            if (activated)
                return {Role::DuplicateNotified, ""};
            if (std::chrono::steady_clock::now() >= deadline) {
#ifdef _WIN32
                return failed("could not acquire the lock and the running instance did not "
                              "acknowledge an activation request; lock=" + paths_.lockPath +
                              " pipe=" + paths_.socketPath + " holderPid=" + readHolderPid());
#else
                return failed("another instance is starting but never answered; "
                              "lock=" + paths_.lockPath + " socket=" + paths_.socketPath);
#endif
            }
            sleepMs(options_.pollSleepMs);
        }
    }

    bool isPrimary() const { return primary_; }
    void setActivationHandler(std::function<void()> handler) { handler_ = std::move(handler); }
    // Runs the accept loop on a background thread serving "activate"
    // requests. The primary calls this after acquire(); the GUI thread
    // receives the handler invocation via its own event loop (FLTK polls
    // the flag with Fl::add_timeout, Qt would use a queued signal).
    void startServerThread() {
#ifdef _WIN32
        if (serverThread_.joinable() || listenPipe_ == INVALID_HANDLE_VALUE) return;
        // Pipe instances are created on demand by serveLoop(); the
        // listen handle only proves startServer() succeeded.
#else
        if (serverThread_.joinable() || listenFd_ < 0) return;
#endif
#ifdef _WIN32
        serverThread_ = std::thread([this] { serveLoopWin(); });
#else
        serverThread_ = std::thread([this] { serveLoop(); });
#endif
    }
    void stopServerThread() {
#ifdef _WIN32
        stopServer_.store(true);
        // Unblock the server thread's synchronous ConnectNamedPipe /
        // ReadFile so join() cannot hang on shutdown. MinGW's
        // std::thread::native_handle() is a numeric id, not a HANDLE, so
        // cancel via the thread id recorded by serveLoopWin itself.
        const DWORD tid = serverThreadId_.load();
        if (tid != 0) {
            HANDLE th = ::OpenThread(THREAD_ALL_ACCESS, FALSE, tid);
            if (th) {
                ::CancelSynchronousIo(th);
                ::CloseHandle(th);
            }
        }
        if (serverThread_.joinable()) serverThread_.join();
        stopServer_.store(false);
#else
        stopServer_.store(true);
        if (listenFd_ >= 0) ::shutdown(listenFd_, SHUT_RDWR);
        if (serverThread_.joinable()) serverThread_.join();
        stopServer_.store(false);
#endif
    }

private:
#ifdef _WIN32
    // ---- Windows named-pipe transport (Qt 2.5.0 parity) ------------------
    // Lock: LockFileEx exclusive lock on byte 0 of <directory>/voracle.lock
    // (QLockFile on Windows locks the same way). Holder pid is written into
    // the first bytes after acquisition for diagnostics; a contender that
    // loses the lock reads it best-effort (never trusted for decisions).
    // Pipe: \\.\pipe\voracle-<sha256(home)[0..8) hex>, PIPE_ACCESS_DUPLEX,
    // byte mode, max 4 instances (Qt setMaxPendingConnections(4)), user-only
    // DACL is inherited from the logged-on user's token (named pipes default
    // to the creator's user; QLocalServer::UserAccessOption is equivalent).
    static constexpr const char *kActivateRequest = "voracle-activate-v1\n";
    static constexpr const char *kActivateAck = "voracle-activate-ack-v1\n";
    static constexpr int kMaxPipeInstances = 4;

    static std::wstring widen(const std::string &utf8) {
        if (utf8.empty()) return {};
        const int n = ::MultiByteToWideChar(CP_UTF8, 0, utf8.data(), int(utf8.size()),
                                            nullptr, 0);
        if (n <= 0) return {};
        std::wstring out(std::size_t(n), L'\0');
        ::MultiByteToWideChar(CP_UTF8, 0, utf8.data(), int(utf8.size()), out.data(), n);
        return out;
    }

    std::wstring pipeFullName() const {
        return L"\\\\.\\pipe\\" + widen(paths_.socketPath);
    }

    void ensureDirectory() {
        const std::wstring wide = widen(paths_.directory);
        if (wide.empty()) return;
        // Recursive creation: a fresh profile (or an isolated test dir)
        // may lack every parent; a single-level CreateDirectoryW failed
        // closed with "could not acquire the lock" forever (observed on
        // Cassandra). Paths and protocol are unchanged.
        std::wstring cur;
        cur.reserve(wide.size());
        for (std::size_t i = 0; i < wide.size(); ++i) {
            cur.push_back(wide[i]);
            const wchar_t c = wide[i];
            const bool sep = (c == L'\\' || c == L'/');
            const bool last = (i + 1 == wide.size());
            if ((sep && cur.size() > 1) || last) ::CreateDirectoryW(cur.c_str(), nullptr);
        }
    }

    bool tryLockWin() {
        lockHandle_ = ::CreateFileW(widen(paths_.lockPath).c_str(), GENERIC_READ | GENERIC_WRITE,
                                    FILE_SHARE_READ, nullptr, OPEN_ALWAYS,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
        if (lockHandle_ == INVALID_HANDLE_VALUE) return false;
        OVERLAPPED ov{};
        const BOOL ok = ::LockFileEx(lockHandle_, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY,
                                     0, 1, 0, &ov);
        if (!ok) {
            ::CloseHandle(lockHandle_);
            lockHandle_ = INVALID_HANDLE_VALUE;
            return false;
        }
        // Best-effort holder record for diagnostics (pid only; Qt also
        // records host/app via QLockFile, which we do not fake).
        char rec[64];
        const int len = std::snprintf(rec, sizeof(rec), "%llu\n",
                                      static_cast<unsigned long long>(::GetCurrentProcessId()));
        DWORD written = 0;
        ::WriteFile(lockHandle_, rec, DWORD(len > 0 ? len : 0), &written, nullptr);
        ::FlushFileBuffers(lockHandle_);
        return true;
    }

    std::string readHolderPid() {
        HANDLE h = ::CreateFileW(widen(paths_.lockPath).c_str(), GENERIC_READ,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                 FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) return {};
        char buf[64] = {};
        DWORD got = 0;
        ::ReadFile(h, buf, sizeof(buf) - 1, &got, nullptr);
        ::CloseHandle(h);
        return std::string(buf, got);
    }

    static bool writeAll(HANDLE pipe, const char *data, DWORD len) {
        DWORD done = 0;
        while (done < len) {
            DWORD n = 0;
            if (!::WriteFile(pipe, data + done, len - done, &n, nullptr) || n == 0) return false;
            done += n;
        }
        return true;
    }

    static bool readAll(HANDLE pipe, std::string &out, int timeoutMsTotal) {
        const auto deadline = std::chrono::steady_clock::now() +
                              std::chrono::milliseconds(timeoutMsTotal);
        char buf[256];
        for (;;) {
            DWORD avail = 0;
            // A peek failure after the peer disconnected (233) is NOT a
            // failure if the ack was already read: the serve loop closes
            // right after writing it. Returning false here discarded a
            // complete ack and made every duplicate time out (Cassandra).
            if (!::PeekNamedPipe(pipe, nullptr, 0, nullptr, &avail, nullptr))
                return !out.empty();
            if (avail > 0) {
                DWORD want = std::min<DWORD>(avail, DWORD(sizeof(buf)));
                DWORD got = 0;
                if (!::ReadFile(pipe, buf, want, &got, nullptr)) return false;
                out.append(buf, got);
                if (got == 0) return true;
                continue;
            }
            if (std::chrono::steady_clock::now() >= deadline) return !out.empty();
            ::Sleep(5);
        }
    }

    bool tryActivateOnceWin() {
        const std::wstring name = pipeFullName();
        // WaitForSingleInstancePipeObject-style retry is covered by the
        // acquire loop + budget; one bounded attempt per call, like Qt.
        HANDLE pipe = ::CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                                    OPEN_EXISTING, 0, nullptr);
        if (pipe == INVALID_HANDLE_VALUE) {
            if (::GetLastError() == ERROR_PIPE_BUSY) {
                if (!::WaitNamedPipeW(name.c_str(), DWORD(options_.activateSliceMs)))
                    return false;
                pipe = ::CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                                     OPEN_EXISTING, 0, nullptr);
                if (pipe == INVALID_HANDLE_VALUE) return false;
            } else {
                return false;
            }
        }
        DWORD mode = PIPE_READMODE_BYTE;
        ::SetNamedPipeHandleState(pipe, &mode, nullptr, nullptr);
        const DWORD reqLen = DWORD(std::strlen(kActivateRequest));
        bool ok = writeAll(pipe, kActivateRequest, reqLen);
        std::string ack;
        if (ok) ok = readAll(pipe, ack, options_.activateSliceMs);
        ::CloseHandle(pipe);
        return ok && ack.find("voracle-activate-ack-v1") != std::string::npos;
    }

    HANDLE createPipeInstance() {
        // Synchronous instances (no FILE_FLAG_OVERLAPPED): the serve loop
        // blocks in ConnectNamedPipe and stopServerThread() unblocks it
        // with CancelSynchronousIo. The previous overlapped design treated
        // ERROR_IO_PENDING (normal "no client yet") as a fatal error,
        // closing/recreating the instance in a tight loop so a duplicate
        // could never complete the handshake (reproduced on Cassandra:
        // primary alive, duplicate never exits).
        SECURITY_ATTRIBUTES sa{};
        sa.nLength = sizeof(sa);
        sa.bInheritHandle = FALSE;
        return ::CreateNamedPipeW(pipeFullName().c_str(),
                                  PIPE_ACCESS_DUPLEX,
                                  PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
                                  kMaxPipeInstances, 4096, 4096,
                                  NMPWAIT_USE_DEFAULT_WAIT, &sa);
    }

    bool startServerWin() {
        // One probe instance proves the name is free; serveLoop creates
        // real instances per connection. Mirrors Qt listenAttempts.
        for (int attempt = 0; attempt < options_.listenAttempts; ++attempt) {
            listenPipe_ = createPipeInstance();
            if (listenPipe_ != INVALID_HANDLE_VALUE) return true;
            if (attempt + 1 < options_.listenAttempts) sleepMs(options_.pollSleepMs);
        }
        return false;
    }

    void serveLoopWin() {
        serverThreadId_.store(::GetCurrentThreadId());
        // Keep the probe instance as the first served instance.
        HANDLE current = listenPipe_;
        while (!stopServer_.load()) {
            if (current == INVALID_HANDLE_VALUE) current = createPipeInstance();
            if (current == INVALID_HANDLE_VALUE) {
                sleepMs(50);
                continue;
            }
            // Synchronous connect: blocks until a client arrives, the
            // server thread is cancelled on stop (CancelSynchronousIo),
            // or fails. ERROR_PIPE_CONNECTED means a client raced us
            // between CreateNamedPipe and here: the instance IS connected.
            const BOOL connected = ::ConnectNamedPipe(current, nullptr);
            const DWORD err = connected ? ERROR_SUCCESS : ::GetLastError();
            if (!connected && err != ERROR_PIPE_CONNECTED) {
                if (stopServer_.load()) break;
                ::CloseHandle(current);
                current = INVALID_HANDLE_VALUE;
                sleepMs(10);
                continue;
            }
            if (stopServer_.load()) {
                ::DisconnectNamedPipe(current);
                ::CloseHandle(current);
                current = INVALID_HANDLE_VALUE;
                break;
            }
            std::string request;
            {
                char buf[256];
                DWORD got = 0;
                // Bounded read: a peer that connects but never sends must
                // not stall the loop (Qt disconnects after 5 s).
                const auto deadline = std::chrono::steady_clock::now() +
                                      std::chrono::milliseconds(5000);
                for (;;) {
                    DWORD avail = 0;
                    if (!::PeekNamedPipe(current, nullptr, 0, nullptr, &avail, nullptr)) break;
                    if (avail > 0) {
                        const DWORD want = std::min<DWORD>(avail, DWORD(sizeof(buf)));
                        if (!::ReadFile(current, buf, want, &got, nullptr)) break;
                        request.append(buf, got);
                        break;  // one request per connection, like Qt's readAll
                    }
                    if (std::chrono::steady_clock::now() >= deadline) break;
                    ::Sleep(5);
                }
            }
            if (request.find("voracle-activate-v1") != std::string::npos) {
                pendingActivate_.store(true);
                writeAll(current, kActivateAck, DWORD(std::strlen(kActivateAck)));
            }
            ::FlushFileBuffers(current);
            ::DisconnectNamedPipe(current);
            ::CloseHandle(current);
            if (current == listenPipe_) listenPipe_ = INVALID_HANDLE_VALUE;
            current = INVALID_HANDLE_VALUE;
        }
        if (current != INVALID_HANDLE_VALUE) {
            ::CloseHandle(current);
            if (current == listenPipe_) listenPipe_ = INVALID_HANDLE_VALUE;
        }
        listenPipe_ = INVALID_HANDLE_VALUE;
    }
#else
    void ensureDirectory() {
        ::mkdir(paths_.directory.c_str(), 0700);
        ::chmod(paths_.directory.c_str(), 0700);
    }
    bool tryLock() {
        lockFd_ = ::open(paths_.lockPath.c_str(), O_CREAT | O_RDWR, 0600);
        if (lockFd_ < 0) return false;
        if (::flock(lockFd_, LOCK_EX | LOCK_NB) == 0) return true;
        ::close(lockFd_);
        lockFd_ = -1;
        return false;
    }
    bool tryActivateOnce() {
        if (paths_.socketPath.size() >= sizeof(sockaddr_un{}.sun_path)) return false;
        const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
        if (fd < 0) return false;
        struct timeval tv{};
        tv.tv_sec = options_.activateSliceMs / 1000;
        tv.tv_usec = (options_.activateSliceMs % 1000) * 1000;
        ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        sockaddr_un addr{};
        addr.sun_family = AF_UNIX;
        std::strncpy(addr.sun_path, paths_.socketPath.c_str(),
                     sizeof(addr.sun_path) - 1);
        bool ok = ::connect(fd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) == 0;
        if (ok) {
            const char msg[] = "activate\n";
            ok = ::send(fd, msg, sizeof(msg) - 1, 0) == static_cast<ssize_t>(sizeof(msg) - 1);
            char ack = 0;
            ok = ok && ::recv(fd, &ack, 1, 0) == 1 && ack == 'k';
        }
        ::close(fd);
        return ok;
    }
    void startServer() {
        if (paths_.socketPath.size() >= sizeof(sockaddr_un{}.sun_path)) return;
        ::unlink(paths_.socketPath.c_str());  // safe: we hold the lock
        listenFd_ = ::socket(AF_UNIX, SOCK_STREAM, 0);
        if (listenFd_ < 0) return;
        sockaddr_un addr{};
        addr.sun_family = AF_UNIX;
        std::strncpy(addr.sun_path, paths_.socketPath.c_str(),
                     sizeof(addr.sun_path) - 1);
        if (::bind(listenFd_, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0 ||
            ::listen(listenFd_, 4) != 0) {
            ::close(listenFd_);
            listenFd_ = -1;
            return;
        }
        ::chmod(paths_.socketPath.c_str(), 0600);
    }
    void serveLoop() {
        while (!stopServer_.load()) {
            fd_set rfds;
            FD_ZERO(&rfds);
            FD_SET(listenFd_, &rfds);
            struct timeval tv{0, 200000};
            const int n = ::select(listenFd_ + 1, &rfds, nullptr, nullptr, &tv);
            if (n <= 0) continue;
            const int c = ::accept(listenFd_, nullptr, nullptr);
            if (c < 0) continue;
            char buf[64];
            const ssize_t got = ::recv(c, buf, sizeof(buf) - 1, 0);
            if (got > 0) {
                buf[got] = 0;
                if (std::strstr(buf, "activate")) {
                    pendingActivate_.store(true);
                    const char ack = 'k';
                    ::send(c, &ack, 1, 0);
                }
            }
            ::close(c);
        }
    }
#endif

    Result failed(const std::string &what) {
        return {Role::Failed, "Voracle: " + what};
    }
    static void sleepMs(int ms) {
        std::this_thread::sleep_for(std::chrono::milliseconds(ms));
    }
#ifdef _WIN32
    void releaseLockWin() {
        if (lockHandle_ != INVALID_HANDLE_VALUE) {
            OVERLAPPED ov{};
            ::UnlockFileEx(lockHandle_, 0, 1, 0, &ov);
            ::CloseHandle(lockHandle_);
            lockHandle_ = INVALID_HANDLE_VALUE;
        }
    }
#endif
    void release() {
#ifdef _WIN32
        stopServerThread();
        if (listenPipe_ != INVALID_HANDLE_VALUE) {
            ::CloseHandle(listenPipe_);
            listenPipe_ = INVALID_HANDLE_VALUE;
        }
        releaseLockWin();
        primary_ = false;
#else
        stopServerThread();
        if (listenFd_ >= 0) {
            ::close(listenFd_);
            listenFd_ = -1;
        }
        if (primary_) ::unlink(paths_.socketPath.c_str());
        if (lockFd_ >= 0) {
            ::flock(lockFd_, LOCK_UN);
            ::close(lockFd_);
            lockFd_ = -1;
        }
        primary_ = false;
#endif
    }

    Paths paths_;
    Options options_;
    bool primary_ = false;
    std::function<void()> handler_;
#ifdef _WIN32
    HANDLE lockHandle_ = INVALID_HANDLE_VALUE;
    HANDLE listenPipe_ = INVALID_HANDLE_VALUE;
    std::string listenPipeName_;
    std::atomic<DWORD> serverThreadId_{0};
    std::thread serverThread_;
    std::atomic<bool> stopServer_{false};
    std::atomic<bool> pendingActivate_{false};
#else
    int lockFd_ = -1;
    int listenFd_ = -1;
    std::thread serverThread_;
    std::atomic<bool> stopServer_{false};
    std::atomic<bool> pendingActivate_{false};
#endif

public:
    // Polled by the frontend event loop (FLTK timeout): true exactly once
    // per acknowledged duplicate launch. (Defined here so both platforms
    // share one public surface; POSIX keep its inline definition above?
    // No — see below: the POSIX block defines it too, which would be a
    // duplicate. This definition is the single one; the POSIX block's
    // copy is removed by the patch.)
    bool takePendingActivation() { return pendingActivate_.exchange(false); }
};

}  // namespace voracle::instance
