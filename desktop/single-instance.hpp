#pragma once
// Per-user single-instance guard for the desktop app (see main.cpp).
//
// One Voracle process per OS user, independent of the install path and the
// application version: the lock file lives in a private per-user directory
// (QStandardPaths data location, never next to the executable), and the
// activation channel is a QLocalServer with user-only access
// (QLocalServer::UserAccessOption) bound only after the lock is held.
//
// Protocol (acquire()):
//   - tryLock() the QLockFile in bounded slices. On success this process is
//     the primary candidate: clear any crash-leftover socket
//     (QLocalServer::removeServer, safe only while holding the lock --
//     QLocalServer::listen() would otherwise happily hijack a live peer's
//     socket file) and listen() with user-only access. Listen failure after
//     bounded retries releases the lock and fails closed.
//   - On lock failure a live (or starting) primary exists: send one bounded
//     "activate" request over QLocalSocket and exit as a duplicate once the
//     primary acknowledges. The primary answers by restoring its window
//     with the same showWindow() used by the tray icon, so a conversion in
//     progress (possibly hidden in the tray) is never interrupted.
//   - Concurrent startup is handled by looping lock attempts and activation
//     attempts until a bounded deadline: a contender whose peer is still
//     starting retries until the peer listens; if the peer dies first, the
//     contender acquires the lock and becomes the primary. If neither
//     happens before the deadline the contender fails closed with a
//     diagnostic (lock path, holder pid/host/app when available) instead
//     of stealing the lock or running unlocked. Stale-lock removal is left
//     to QLockFile (removeStaleLockFile(), a no-op unless the recorded
//     holder is gone); a crashed holder releases the OS lock immediately,
//     so recovery does not wait out the stale time on a local disk.
//   - AcquireMode::WaitForPrimaryExit (internal --voracle-restart, used by
//     Window::restartApp()) never activates the outgoing instance: it waits
//     bounded time for the lock to free up and then becomes the primary,
//     so a restarted app cannot have its replacement dismissed by the
//     instance that is about to quit.
//
// Scope and limitations:
//   - Per user, not per machine: different OS users run independent
//     instances. On Linux the lock/socket live in the user's data home, so
//     the instance is shared across logind sessions of the same user
//     (desktop + SSH), unlike a RuntimeLocation-scoped lock.
//   - A same-user process can connect to the socket; the only request
//     honoured is "activate" (restore the window), so this is not a
//     privilege boundary against the user themselves.
//   - Window activation is best-effort: Windows may refuse foreground
//     theft (the window is shown/raised and the taskbar button flashes,
//     same as a tray restore) and Wayland compositors mediate focus
//     requests. Restoring visibility is not guaranteed to steal focus.
//   - The Unix socket path must fit the ~108-byte sun_path limit; with a
//     very long home directory listen() fails and startup fails closed
//     with a diagnostic rather than running a second instance.
#include <QString>
#include <functional>

class QLockFile;
class QLocalServer;

namespace voracle::instance {

enum class AcquireMode {
    ActivatePrimary,     // normal launch: notify the live primary, if any
    WaitForPrimaryExit,  // restart: wait for the old instance, never notify it
};

struct Options {
    int totalBudgetMs = 3000;       // acquire deadline (ActivatePrimary)
    int restartBudgetMs = 10000;    // acquire deadline (WaitForPrimaryExit)
    int lockSliceMs = 50;           // tryLock() slice per loop iteration
    int activateSliceMs = 600;      // one activation attempt budget
    int pollSleepMs = 50;           // pause between loop iterations
    int listenAttempts = 3;         // listen() attempts while holding the lock
    int staleLockTimeMs = 30000;    // QLockFile default, set explicitly
};

struct Paths {
    QString directory;    // private per-user directory holding the lock file
    QString lockPath;     // <directory>/voracle.lock
    QString serverName;   // Unix: socket path in <directory>; Windows: pipe name
};

enum class Role { Primary, DuplicateNotified, Failed };

struct Result {
    Role role = Role::Failed;
    QString diagnostic;        // set on Failed: paths, holder info, last errors
    qint64 holderPid = -1;     // lock holder recorded by QLockFile, when known
    QString holderHost;
    QString holderApp;
};

// Windows named pipes live in a machine-global namespace, so the pipe name
// carries a stable per-user suffix derived from the home path.
QString windowsServerNameForHome(const QString &homePath);

// Explicit paths (tests): serverName is used verbatim on every platform.
Paths makePaths(const QString &directory, const QString &serverName);

// Production paths: <per-user data location>/Voracle (stable across
// install paths and versions; the application name is never relied on, it
// is not set on QCoreApplication), falling back to the temp location.
Paths defaultPaths();

class SingleInstance {
public:
    SingleInstance(Paths paths, Options options = {});
    ~SingleInstance();
    SingleInstance(const SingleInstance &) = delete;
    SingleInstance &operator=(const SingleInstance &) = delete;

    // Bounded, blocking acquisition; run on the main thread before any
    // window/audio setup. Requires a QCoreApplication to exist.
    Result acquire(AcquireMode mode);

    bool isPrimary() const { return primary_; }
    const Paths &paths() const { return paths_; }

    // Invoked (main thread, event loop running) for each acknowledged
    // activation request from a duplicate launch.
    void setActivationHandler(std::function<void()> handler) { handler_ = std::move(handler); }

private:
    bool startServer(QString *serverError);       // lock must be held
    bool tryActivateOnce(int sliceMs);            // bounded connect/write/ack
    void noteHolder();                            // refresh holder diagnostics
    QString describeFailure(const QString &what);

    Paths paths_;
    Options options_;
    QLockFile *lock_ = nullptr;
    QLocalServer *server_ = nullptr;
    bool primary_ = false;
    bool holdingLock_ = false;
    std::function<void()> handler_;
    qint64 holderPid_ = -1;
    QString holderHost_, holderApp_;
    QString lastLockError_, lastServerError_;
};

}  // namespace voracle::instance
