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
// Windows named pipes are a Qt-specific transport in the shipped build;
// THIS core is POSIX-only. The FLTK Windows frontend keeps using the Qt
// single-instance implementation until a named-pipe port is validated
// (documented in phase2-report.md); Linux shares the lock file path
// convention with the Qt build but not the socket protocol, so a Qt and
// an FLTK primary still cannot run simultaneously twice (lock conflicts
// are detected and reported, never silently duplicated).
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <thread>

#ifndef _WIN32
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
    int totalBudgetMs = 3000;
    int restartBudgetMs = 10000;
    int sliceMs = 50;
    int activateSliceMs = 600;
    int pollSleepMs = 50;
};

struct Paths {
    std::string directory;    // private per-user directory
    std::string lockPath;     // <directory>/voracle.lock
    std::string socketPath;   // <directory>/voracle.sock
};

struct Result {
    Role role = Role::Failed;
    std::string diagnostic;   // set on Failed
};

inline Paths makeCorePaths(const std::string &directory) {
    Paths p;
    p.directory = directory;
    p.lockPath = directory + "/voracle.lock";
    p.socketPath = directory + "/voracle.sock";
    // sun_path is ~108 bytes; a too-long socket path fails closed below.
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
#ifdef _WIN32
        (void)mode;
        return {Role::Failed, "single-instance core is POSIX-only (see header comment)"};
#else
        const int budget = mode == AcquireMode::WaitForPrimaryExit
                               ? options_.restartBudgetMs
                               : options_.totalBudgetMs;
        const auto deadline = std::chrono::steady_clock::now() +
                              std::chrono::milliseconds(budget);
        ensureDirectory();
        for (;;) {
            if (tryLock()) {
                primary_ = true;
                startServer();
                return {Role::Primary, ""};
            }
            if (mode == AcquireMode::WaitForPrimaryExit) {
                if (std::chrono::steady_clock::now() >= deadline)
                    return failed("timed out waiting for the previous instance to exit");
                sleepMs(options_.pollSleepMs);
                continue;
            }
            if (tryActivateOnce())
                return {Role::DuplicateNotified, ""};
            if (std::chrono::steady_clock::now() >= deadline)
                return failed("another instance is starting but never answered; "
                              "lock=" + paths_.lockPath + " socket=" + paths_.socketPath);
            sleepMs(options_.pollSleepMs);
        }
#endif
    }

    bool isPrimary() const { return primary_; }
    void setActivationHandler(std::function<void()> handler) { handler_ = std::move(handler); }
    // Runs the accept loop on a background thread serving "activate"
    // requests. The primary calls this after acquire(); the GUI thread
    // receives the handler invocation via its own event loop (FLTK polls
    // the flag with Fl::add_timeout, Qt would use a queued signal).
    void startServerThread() {
#ifdef _WIN32
        return;
#else
        if (serverThread_.joinable() || listenFd_ < 0) return;
        serverThread_ = std::thread([this] { serveLoop(); });
#endif
    }
    void stopServerThread() {
#ifdef _WIN32
        return;
#else
        stopServer_.store(true);
        if (listenFd_ >= 0) ::shutdown(listenFd_, SHUT_RDWR);
        if (serverThread_.joinable()) serverThread_.join();
        stopServer_.store(false);
#endif
    }

private:
#ifndef _WIN32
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
public:
    // Polled by the frontend event loop (FLTK timeout): true exactly once
    // per acknowledged duplicate launch.
    bool takePendingActivation() { return pendingActivate_.exchange(false); }
#endif

    Result failed(const std::string &what) {
        return {Role::Failed, "Voracle: " + what};
    }
    static void sleepMs(int ms) {
        std::this_thread::sleep_for(std::chrono::milliseconds(ms));
    }
    void release() {
#ifdef _WIN32
        return;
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
#ifndef _WIN32
    int lockFd_ = -1;
    int listenFd_ = -1;
    std::thread serverThread_;
    std::atomic<bool> stopServer_{false};
    std::atomic<bool> pendingActivate_{false};
#endif
};

}  // namespace voracle::instance
