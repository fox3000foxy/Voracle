#include "single-instance.hpp"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QLockFile>
#include <QLocalServer>
#include <QLocalSocket>
#include <QStandardPaths>
#include <QThread>
#include <QElapsedTimer>
#include <QCoreApplication>
#include <QTimer>
#include <QObject>

namespace voracle::instance {
namespace {

constexpr const char *kActivateRequest = "voracle-activate-v1\n";
const QString kActivateAck = QStringLiteral("voracle-activate-ack-v1\n");

void sleepMs(int ms) {
    // Pumps the event loop so a primary's activation ack (and, in tests,
    // the server side) can make progress while this process waits.
    QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
    QThread::msleep(static_cast<unsigned long>(ms));
}

void removeServerQuietly(const QString &name) {
    // Only ever called by a process holding the QLockFile (or when no
    // instance exists): deleting a live peer's socket file would let a
    // second server hijack the name.
    QLocalServer::removeServer(name);
}

}  // namespace

QString windowsServerNameForHome(const QString &homePath) {
    const QByteArray hash = QCryptographicHash::hash(homePath.toUtf8(), QCryptographicHash::Sha256);
    return QStringLiteral("voracle-%1").arg(QString::fromLatin1(hash.left(8).toHex()));
}

Paths makePaths(const QString &directory, const QString &serverName) {
    Paths p;
    p.directory = directory;
    p.lockPath = QDir(directory).filePath(QStringLiteral("voracle.lock"));
    p.serverName = serverName;
    return p;
}

Paths defaultPaths() {
    // GenericDataLocation (not AppDataLocation): main.cpp never sets an
    // application name on QCoreApplication, so AppDataLocation would not
    // reliably append one; the explicit "Voracle" subdirectory is stable
    // across installs/versions and always inside the user's own data home.
    QString dir = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    if (dir.isEmpty())
        dir = QStandardPaths::writableLocation(QStandardPaths::TempLocation);
    if (dir.isEmpty())
        dir = QDir::tempPath();
    dir = QDir(dir).filePath(QStringLiteral("Voracle"));
    QDir().mkpath(dir);
#ifndef Q_OS_WIN
    // Private per-user directory, best effort (the socket itself is
    // owner-only via UserAccessOption regardless).
    QFile::setPermissions(dir, QFileDevice::ReadUser | QFileDevice::WriteUser |
                                   QFileDevice::ExeUser);
#endif
#ifdef Q_OS_WIN
    const QString home = QStandardPaths::writableLocation(QStandardPaths::HomeLocation).isEmpty()
                             ? dir
                             : QStandardPaths::writableLocation(QStandardPaths::HomeLocation);
    return makePaths(dir, windowsServerNameForHome(home));
#else
    return makePaths(dir, QDir(dir).filePath(QStringLiteral("voracle.sock")));
#endif
}

SingleInstance::SingleInstance(Paths paths, Options options)
    : paths_(std::move(paths)), options_(options) {
    lock_ = new QLockFile(paths_.lockPath);
    lock_->setStaleLockTime(options_.staleLockTimeMs);
}

SingleInstance::~SingleInstance() {
    if (server_) {
        server_->close();
        delete server_;
        server_ = nullptr;
    }
    if (lock_) {
        if (holdingLock_) {
            // Our socket file is dead once we stop listening; clear it now
            // so a crash-then-relaunch never has to reason about it. The
            // lock is ours, so no live peer is affected.
            removeServerQuietly(paths_.serverName);
            lock_->unlock();
            holdingLock_ = false;
        }
        delete lock_;
        lock_ = nullptr;
    }
}

Result SingleInstance::acquire(AcquireMode mode) {
    Result result;
    if (!QDir().mkpath(paths_.directory)) {
        result.role = Role::Failed;
        result.diagnostic = describeFailure(
            QStringLiteral("could not create the per-user instance directory"));
        return result;
    }
    const int budget = mode == AcquireMode::WaitForPrimaryExit ? options_.restartBudgetMs
                                                               : options_.totalBudgetMs;
    QElapsedTimer deadline;
    deadline.start();

    bool triedStaleRemoval = false;
    while (deadline.elapsed() < budget) {
        if (lock_->tryLock(options_.lockSliceMs)) {
            holdingLock_ = true;
            QString serverError;
            if (startServer(&serverError)) {
                primary_ = true;
                result.role = Role::Primary;
                return result;
            }
            // Fail closed: never run a second instance unlocked.
            lock_->unlock();
            holdingLock_ = false;
            result.role = Role::Failed;
            result.diagnostic = describeFailure(
                QStringLiteral("could not start the activation server while holding the lock"));
            return result;
        }
        lastLockError_ = QStringLiteral("QLockFile error %1").arg(int(lock_->error()));
        noteHolder();

        if (!triedStaleRemoval) {
            triedStaleRemoval = true;
            // Dead holder (crash/killed): QLockFile can reclaim the file.
            // A live holder makes this a no-op; the file is never force
            // unlinked while another instance may be starting.
            if (lock_->removeStaleLockFile())
                continue;
        }

        if (mode == AcquireMode::ActivatePrimary) {
            // The primary may still be starting (lock held, server not yet
            // listening): retry activation until the deadline instead of
            // failing on the first refused connection.
            if (tryActivateOnce(options_.activateSliceMs)) {
                result.role = Role::DuplicateNotified;
                result.holderPid = holderPid_;
                result.holderHost = holderHost_;
                result.holderApp = holderApp_;
                return result;
            }
        }
        sleepMs(options_.pollSleepMs);
    }

    result.role = Role::Failed;
    result.holderPid = holderPid_;
    result.holderHost = holderHost_;
    result.holderApp = holderApp_;
    result.diagnostic = describeFailure(
        mode == AcquireMode::WaitForPrimaryExit
            ? QStringLiteral("timed out waiting for the previous instance to exit")
            : QStringLiteral("could not acquire the lock and the running instance did not "
                             "acknowledge an activation request"));
    return result;
}

bool SingleInstance::startServer(QString *serverError) {
    server_ = new QLocalServer();
    server_->setSocketOptions(QLocalServer::UserAccessOption);
    server_->setMaxPendingConnections(4);
    QObject::connect(server_, &QLocalServer::newConnection, server_, [this] {
        while (server_ && server_->hasPendingConnections()) {
            QLocalSocket *socket = server_->nextPendingConnection();
            if (!socket)
                continue;
            QObject::connect(socket, &QLocalSocket::readyRead, server_, [this, socket] {
                if (socket->readAll().contains(QLatin1String(kActivateRequest).trimmed())) {
                    if (handler_)
                        handler_();
                    socket->write(kActivateAck.toUtf8());
                    socket->flush();
                }
            });
            QObject::connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
            // A peer that connects but never sends must not pile up.
            QTimer::singleShot(5000, socket, [socket] { socket->disconnectFromServer(); });
        }
    });
    for (int attempt = 0; attempt < options_.listenAttempts; ++attempt) {
        // Clear a socket file left by a crashed previous holder. Safe here:
        // this process holds the lock, so no live peer owns the name.
        removeServerQuietly(paths_.serverName);
        if (server_->listen(paths_.serverName))
            return true;
        lastServerError_ = server_->errorString();
        if (attempt + 1 < options_.listenAttempts)
            sleepMs(options_.pollSleepMs);
    }
    if (serverError)
        *serverError = lastServerError_;
    delete server_;
    server_ = nullptr;
    return false;
}

bool SingleInstance::tryActivateOnce(int sliceMs) {
    QLocalSocket socket;
    QElapsedTimer timer;
    timer.start();
    socket.connectToServer(paths_.serverName);
    if (!socket.waitForConnected(sliceMs))
        return false;
    socket.write(kActivateRequest);
    if (!socket.waitForBytesWritten(sliceMs))
        return false;
    while (timer.elapsed() < sliceMs) {
        if (socket.waitForReadyRead(qMax(1, sliceMs - int(timer.elapsed())))) {
            const QString ack = QString::fromUtf8(socket.readAll());
            if (ack.contains(kActivateAck.trimmed()))
                return true;
        }
        if (socket.state() == QLocalSocket::UnconnectedState)
            return false;
    }
    return false;
}

void SingleInstance::noteHolder() {
    qint64 pid = -1;
    QString host, app;
    if (lock_->getLockInfo(&pid, &host, &app)) {
        holderPid_ = pid;
        holderHost_ = host;
        holderApp_ = app;
    }
}

QString SingleInstance::describeFailure(const QString &what) {
    QString text = QStringLiteral("Voracle single-instance check failed: %1.\n"
                                  "lock file: %2\n"
                                  "activation server: %3")
                       .arg(what, paths_.lockPath, paths_.serverName);
    if (holderPid_ > 0)
        text += QStringLiteral("\nlock holder: pid %1, host %2, app %3")
                    .arg(holderPid_)
                    .arg(holderHost_, holderApp_);
    if (!lastLockError_.isEmpty())
        text += QStringLiteral("\nlast lock result: %1").arg(lastLockError_);
    if (!lastServerError_.isEmpty())
        text += QStringLiteral("\nlast server error: %1").arg(lastServerError_);
    text += QStringLiteral("\nIf Voracle is not running, quit any Voracle process and "
                           "remove the lock file above, then start Voracle again.");
    return text;
}

}  // namespace voracle::instance
