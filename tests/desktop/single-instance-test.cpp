// Deterministic multiprocess tests for the desktop single-instance guard
// (single-instance.hpp/.cpp). This binary is both the orchestrator and the
// helper: run with no arguments (or "run") it drives scenarios by spawning
// copies of itself in helper modes, polls marker files with generous
// deadlines (conditions, not fixed sleeps, except where a scenario is
// inherently about a peer not being ready yet), and exits non-zero on any
// failure. The python driver (single-instance-test.py) wraps the same
// scenarios and adds a kill -9 smoke test from outside the process tree.
//
// Helper modes:
//   primary <dir> <serverName> <ready> <activated> <quit>
//       Acquires (ActivatePrimary, generous budget), writes <ready> with
//       its pid, appends to <activated> per activation request, quits
//       cleanly when <quit> appears. Exit 1 (+ "<ready>.failed") on failure.
//   try <activate|restart> <dir> <serverName> <result> <quit> <budgetMs>
//       One bounded acquisition attempt. Writes role=<primary|duplicate|
//       failed> (+ diagnostic) to <result>. A primary then waits for
//       <quit> before exiting 0; duplicate exits 0 at once; failed exits 1.
//   hold <dir> <ready> <holdMs>
//       Raw QLockFile only (a peer still starting): no server ever listens.
//   deaf <dir> <serverName> <ready> <holdMs>
//       Lock + listening server that never reads/acknowledges (unresponsive
//       primary): contenders must fail closed, never steal the lock.
#include "single-instance.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QLockFile>
#include <QLocalServer>
#include <QProcess>
#include <QThread>
#include <iostream>
#include <memory>
#include <vector>

using namespace voracle::instance;

static int failures = 0;
static void check(bool cond, const char *what) {
    if (!cond) {
        std::cerr << "FAIL: " << what << "\n";
        ++failures;
    } else {
        std::cout << "ok: " << what << "\n";
    }
}

static void pump(int ms) {
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < ms) {
        QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
        QThread::msleep(5);
    }
}

static bool waitForFile(const QString &path, int timeoutMs) {
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < timeoutMs) {
        if (QFileInfo::exists(path))
            return true;
        pump(10);
    }
    return QFileInfo::exists(path);
}

static bool waitExit(QProcess *p, int timeoutMs) {
    // spawn() blocks on waitForStarted, so NotRunning here reliably means
    // "finished" (not "not started yet"). Wait in bounded slices, pumping
    // events so finished() bookkeeping and marker files progress.
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < timeoutMs) {
        if (p->waitForFinished(50))
            return true;
        QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
    }
    return p->state() != QProcess::Running;
}

static bool waitForContent(const QString &path, const QString &needle, int timeoutMs) {
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < timeoutMs) {
        QString content;
        {
            QFile f(path);
            if (f.open(QIODevice::ReadOnly))
                content = QString::fromUtf8(f.readAll());
        }
        if (content.contains(needle))
            return true;
        pump(10);
    }
    return false;
}

static QString readAll(const QString &path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return QString::fromUtf8(f.readAll());
}

static void dumpChild(QProcess *p) {
    if (p->state() == QProcess::Running && p->bytesAvailable() == 0)
        return;
    const QString out = QString::fromUtf8(p->readAllStandardOutput());
    if (!out.isEmpty())
        std::cerr << "  child output: " << out.toStdString() << "\n";
}

static void dumpFile(const QString &path) {
    const QString content = readAll(path);
    std::cerr << "  [" << path.toStdString() << "] "
              << (content.isEmpty() ? QStringLiteral("(empty/missing)") : content).toStdString()
              << "\n";
}

static bool writeAll(const QString &path, const QString &text) {
    QFile f(path);
    return f.open(QIODevice::WriteOnly | QIODevice::Truncate) && f.write(text.toUtf8()) >= 0;
}

static void touch(const QString &path) { writeAll(path, QStringLiteral("x\n")); }

static void appendLine(const QString &path, const QString &line) {
    QFile f(path);
    if (f.open(QIODevice::WriteOnly | QIODevice::Append))
        f.write((line + QLatin1Char('\n')).toUtf8());
}

static QString serverNameFor(const QString &dir) {
#ifdef Q_OS_WIN
    return windowsServerNameForHome(dir);
#else
    return QDir(dir).filePath(QStringLiteral("voracle.sock"));
#endif
}

// Runs the event loop until <quitFile> appears, then returns. Used by the
// primary/try helper modes so the orchestrator controls clean shutdown.
static void runUntilQuit(const QString &quitFile) {
    QElapsedTimer guard;
    guard.start();
    while (!QFileInfo::exists(quitFile) && guard.elapsed() < 120000) {
        QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
        QThread::msleep(10);
    }
}

static int helperPrimary(const QStringList &args) {
    // primary <dir> <serverName> <ready> <activated> <quit>
    const QString dir = args.at(2), name = args.at(3), ready = args.at(4), activated = args.at(5),
                  quit = args.at(6);
    QDir().mkpath(dir);
    Options options;
    options.totalBudgetMs = 15000;
    SingleInstance guard(makePaths(dir, name), options);
    guard.setActivationHandler([activated] { appendLine(activated, QStringLiteral("activated")); });
    const Result r = guard.acquire(AcquireMode::ActivatePrimary);
    if (r.role == Role::DuplicateNotified)
        return 0;  // ordinary losing launch: prompt clean exit, no failure marker
    if (r.role != Role::Primary) {
        writeAll(ready + QStringLiteral(".failed"), r.diagnostic);
        std::cerr << "helper primary failed: " << r.diagnostic.toStdString() << "\n";
        return 1;
    }
    writeAll(ready, QString::number(QCoreApplication::applicationPid()) + QLatin1Char('\n'));
    runUntilQuit(quit);
    return 0;
}

static int helperTry(const QStringList &args) {
    // try <activate|restart> <dir> <serverName> <result> <quit> <budgetMs>
    const QString mode = args.at(2), dir = args.at(3), name = args.at(4), result = args.at(5),
                  quit = args.at(6);
    const int budget = args.at(7).toInt();
    QDir().mkpath(dir);
    Options options;
    options.totalBudgetMs = budget;
    options.restartBudgetMs = budget;
    options.activateSliceMs = 300;
    SingleInstance guard(makePaths(dir, name), options);
    const Result r = guard.acquire(mode == QLatin1String("restart")
                                       ? AcquireMode::WaitForPrimaryExit
                                       : AcquireMode::ActivatePrimary);
    if (r.role == Role::Primary) {
        writeAll(result, QStringLiteral("role=primary\n"));
        runUntilQuit(quit);
        return 0;
    }
    if (r.role == Role::DuplicateNotified) {
        writeAll(result, QStringLiteral("role=duplicate\n"));
        return 0;
    }
    writeAll(result, QStringLiteral("role=failed\n") + r.diagnostic + QLatin1Char('\n'));
    return 1;
}

static int helperHold(const QStringList &args) {
    // hold <dir> <ready> <holdMs>
    const QString dir = args.at(2), ready = args.at(3);
    const int holdMs = args.at(4).toInt();
    QDir().mkpath(dir);
    QLockFile lock(QDir(dir).filePath(QStringLiteral("voracle.lock")));
    if (!lock.tryLock(0))
        return 9;
    writeAll(ready, QString::number(QCoreApplication::applicationPid()) + QLatin1Char('\n'));
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < holdMs)
        QThread::msleep(20);
    return 0;  // destructor unlocks
}

static int helperDeaf(const QStringList &args) {
    // deaf <dir> <serverName> <ready> <holdMs>
    const QString dir = args.at(2), name = args.at(3), ready = args.at(4);
    const int holdMs = args.at(5).toInt();
    QDir().mkpath(dir);
    QLockFile lock(QDir(dir).filePath(QStringLiteral("voracle.lock")));
    if (!lock.tryLock(0))
        return 9;
    QLocalServer server;
    server.setSocketOptions(QLocalServer::UserAccessOption);
    QLocalServer::removeServer(name);
    if (!server.listen(name))
        return 9;
    writeAll(ready, QString::number(QCoreApplication::applicationPid()) + QLatin1Char('\n'));
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < holdMs) {
        QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
        QThread::msleep(20);
    }
    return 0;
}

struct Orchestrator {
    std::vector<std::unique_ptr<QProcess>> children;
    QString root;

    QProcess *spawn(const QStringList &args) {
        auto p = std::make_unique<QProcess>();
        p->setProgram(QCoreApplication::applicationFilePath());
        p->setArguments(args);
        p->setProcessChannelMode(QProcess::MergedChannels);
        p->start();
        // Block until the OS spawn finished so later state() checks cannot
        // confuse "not started yet" with "already exited".
        if (!p->waitForStarted(10000))
            std::cerr << "  spawn failed for mode " << args.value(0).toStdString() << "\n";
        QProcess *raw = p.get();
        children.push_back(std::move(p));
        return raw;
    }
    void killAll() {
        for (auto &c : children)
            if (c->state() == QProcess::Running)
                c->kill();
        for (auto &c : children)
            c->waitForFinished(5000);
    }
};

static void unitChecks() {
    const QString a = windowsServerNameForHome(QStringLiteral("/home/someone"));
    const QString b = windowsServerNameForHome(QStringLiteral("/home/someone"));
    const QString c = windowsServerNameForHome(QStringLiteral("/home/other"));
    check(a == b && a != c && a.startsWith(QStringLiteral("voracle-")),
          "windows pipe name is stable per home and differs across homes");
    const Paths p = defaultPaths();
    check(QFileInfo(p.lockPath).fileName() == QStringLiteral("voracle.lock") &&
              !p.serverName.isEmpty() && p.directory.endsWith(QStringLiteral("Voracle")),
          "default paths: <user data>/Voracle/voracle.lock, named server");
}

static void scenarioConcurrentBurst(Orchestrator &o, const QString &dir) {
    QDir().mkpath(dir);
    const QString name = serverNameFor(dir);
    const QString activated = QDir(dir).filePath(QStringLiteral("activated"));
    constexpr int kContenders = 6;
    std::vector<QProcess *> procs;
    std::vector<QString> readys, quits;
    for (int i = 0; i < kContenders; ++i) {
        const QString ready = QDir(dir).filePath(QStringLiteral("ready%1").arg(i));
        const QString quit = QDir(dir).filePath(QStringLiteral("quit%1").arg(i));
        readys.push_back(ready);
        quits.push_back(quit);
        procs.push_back(o.spawn({QStringLiteral("primary"), dir, name, ready, activated, quit}));
    }
    // Wait until exactly one primary is ready and the rest have exited.
    QElapsedTimer t;
    t.start();
    int readyCount = 0, exitedCount = 0;
    while (t.elapsed() < 30000) {
        readyCount = 0;
        exitedCount = 0;
        for (const QString &r : readys)
            if (QFileInfo::exists(r))
                ++readyCount;
        for (QProcess *p : procs)
            if (p->state() != QProcess::Running)
                ++exitedCount;
        if (readyCount == 1 && exitedCount == kContenders - 1)
            break;
        pump(20);
    }
    check(readyCount == 1, "concurrent burst: exactly one primary");
    check(exitedCount == kContenders - 1, "concurrent burst: other launches exited");
    bool losersClean = true, noFailures = true;
    for (int i = 0; i < kContenders; ++i) {
        if (QFileInfo::exists(readys[i] + QStringLiteral(".failed")))
            noFailures = false;
        if (!QFileInfo::exists(readys[i]) && procs[i]->exitCode() != 0)
            losersClean = false;
    }
    check(losersClean, "concurrent burst: duplicates exit 0 promptly");
    check(noFailures, "concurrent burst: no contender fails closed");

    // One more launch notifies the survivor, then the survivor quits clean.
    const QString result = QDir(dir).filePath(QStringLiteral("late-result"));
    const QString lateQuit = QDir(dir).filePath(QStringLiteral("late-quit"));
    QProcess *late = o.spawn({QStringLiteral("try"), QStringLiteral("activate"), dir, name, result,
                              lateQuit, QStringLiteral("5000")});
    const bool lateDone = waitExit(late, 15000);
    const bool lateOk = lateDone && late->exitCode() == 0 &&
                        waitForContent(result, QStringLiteral("role=duplicate"), 5000);
    check(lateOk, "concurrent burst: late launch is a notified duplicate");
    if (!lateOk) {
        std::cerr << "  late exit=" << late->exitCode() << " done=" << lateDone << "\n";
        dumpFile(result);
        dumpChild(late);
    }
    check(waitForFile(activated, 5000), "concurrent burst: primary recorded the activation");
    for (int i = 0; i < kContenders; ++i)
        if (QFileInfo::exists(readys[i]))
            touch(quits[i]);
    bool survivorClean = true;
    for (QProcess *p : procs)
        if (!waitExit(p, 15000) || p->exitCode() != 0)
            survivorClean = false;
    check(survivorClean, "concurrent burst: primary exits cleanly on quit");
}

static void scenarioStartupRace(Orchestrator &o, const QString &dir) {
    // Peer holds the lock but has not started listening yet; a contender
    // with a budget longer than the peer's startup becomes primary after
    // the peer goes away instead of failing or activating a ghost.
    const QString sub = QDir(dir).filePath(QStringLiteral("race"));
    QDir().mkpath(sub);
    const QString name = serverNameFor(sub);
    const QString holdReady = QDir(sub).filePath(QStringLiteral("hold-ready"));
    QProcess *hold = o.spawn({QStringLiteral("hold"), sub, holdReady, QStringLiteral("1500")});
    check(waitForFile(holdReady, 10000), "startup race: lock-holding peer is up");
    const QString result = QDir(sub).filePath(QStringLiteral("result"));
    const QString quit = QDir(sub).filePath(QStringLiteral("quit"));
    QProcess *contender = o.spawn({QStringLiteral("try"), QStringLiteral("activate"), sub, name,
                                   result, quit, QStringLiteral("6000")});
    const bool becamePrimary = waitForFile(result, 20000) &&
                               readAll(result).contains(QStringLiteral("role=primary"));
    check(becamePrimary, "startup race: contender becomes primary once the peer releases");
    touch(quit);
    check(waitExit(contender, 15000) && contender->exitCode() == 0,
          "startup race: contender exits cleanly");
    check(waitExit(hold, 5000), "startup race: holding peer exited");

    // Same shape, but the peer outlasts the contender's budget: fail closed.
    const QString sub2 = QDir(dir).filePath(QStringLiteral("race-fail"));
    QDir().mkpath(sub2);
    const QString name2 = serverNameFor(sub2);
    const QString holdReady2 = QDir(sub2).filePath(QStringLiteral("hold-ready"));
    QProcess *hold2 = o.spawn({QStringLiteral("hold"), sub2, holdReady2, QStringLiteral("8000")});
    check(waitForFile(holdReady2, 10000), "startup race (fail): lock-holding peer is up");
    const QString result2 = QDir(sub2).filePath(QStringLiteral("result"));
    QProcess *impatient = o.spawn({QStringLiteral("try"), QStringLiteral("activate"), sub2, name2,
                                   result2, QDir(sub2).filePath(QStringLiteral("quit")),
                                   QStringLiteral("1000")});
    const bool failedClosed = waitExit(impatient, 15000) && impatient->exitCode() == 1 &&
                              readAll(result2).contains(QStringLiteral("role=failed")) &&
                              readAll(result2).contains(QStringLiteral("voracle.lock"));
    check(failedClosed, "startup race (fail): outlasted budget fails closed with diagnostic");
    if (!failedClosed) {
        dumpFile(result2);
        dumpChild(impatient);
    }
    hold2->kill();
    waitExit(hold2, 5000);
}

static void scenarioCrashRecovery(Orchestrator &o, const QString &dir) {
    const QString sub = QDir(dir).filePath(QStringLiteral("crash"));
    QDir().mkpath(sub);
    const QString name = serverNameFor(sub);
    const QString ready = QDir(sub).filePath(QStringLiteral("ready"));
    const QString activated = QDir(sub).filePath(QStringLiteral("activated"));
    const QString quit = QDir(sub).filePath(QStringLiteral("quit"));
    QProcess *victim = o.spawn({QStringLiteral("primary"), sub, name, ready, activated, quit});
    check(waitForFile(ready, 15000), "crash recovery: primary is up");
#ifndef Q_OS_WIN
    check(QFileInfo::exists(name), "crash recovery: socket file exists while primary runs");
#endif
    victim->kill();  // SIGKILL/TerminateProcess: no destructors run
    check(waitExit(victim, 10000), "crash recovery: victim process is gone");
#ifndef Q_OS_WIN
    check(QFileInfo::exists(name),
          "crash recovery: crashed primary leaves its socket file behind");
#endif
    const QString result = QDir(sub).filePath(QStringLiteral("result"));
    const QString quit2 = QDir(sub).filePath(QStringLiteral("quit2"));
    QElapsedTimer t;
    t.start();
    QProcess *next = o.spawn({QStringLiteral("try"), QStringLiteral("activate"), sub, name, result,
                              quit2, QStringLiteral("6000")});
    const bool recovered = waitForFile(result, 20000) &&
                           readAll(result).contains(QStringLiteral("role=primary"));
    check(recovered && t.elapsed() < 15000,
          "crash recovery: relaunch becomes primary without waiting out stale time");
    touch(quit2);
    check(waitExit(next, 15000) && next->exitCode() == 0, "crash recovery: new primary exits cleanly");
}

static void scenarioRestartHandshake(Orchestrator &o, const QString &dir) {
    const QString sub = QDir(dir).filePath(QStringLiteral("restart"));
    QDir().mkpath(sub);
    const QString name = serverNameFor(sub);
    const QString ready = QDir(sub).filePath(QStringLiteral("ready"));
    const QString activated = QDir(sub).filePath(QStringLiteral("activated"));
    const QString quit = QDir(sub).filePath(QStringLiteral("quit"));
    QProcess *old = o.spawn({QStringLiteral("primary"), sub, name, ready, activated, quit});
    check(waitForFile(ready, 15000), "restart: outgoing primary is up");
    const QString result = QDir(sub).filePath(QStringLiteral("result"));
    const QString quit2 = QDir(sub).filePath(QStringLiteral("quit2"));
    QProcess *replacement = o.spawn({QStringLiteral("try"), QStringLiteral("restart"), sub, name,
                                     result, quit2, QStringLiteral("10000")});
    pump(700);
    check(replacement->state() == QProcess::Running && !QFileInfo::exists(result),
          "restart: replacement waits while the outgoing instance runs");
    check(!QFileInfo::exists(activated),
          "restart: replacement never activates the outgoing instance");
    touch(quit);
    check(waitExit(old, 15000) && old->exitCode() == 0, "restart: outgoing instance exits cleanly");
    const bool tookOver = waitForFile(result, 20000) &&
                          readAll(result).contains(QStringLiteral("role=primary"));
    check(tookOver, "restart: replacement becomes primary after the old instance exits");
    check(!QFileInfo::exists(activated), "restart: activation was never delivered");
    touch(quit2);
    check(waitExit(replacement, 15000) && replacement->exitCode() == 0,
          "restart: replacement exits cleanly");
}

static void scenarioUnresponsivePrimary(Orchestrator &o, const QString &dir) {
    const QString sub = QDir(dir).filePath(QStringLiteral("deaf"));
    QDir().mkpath(sub);
    const QString name = serverNameFor(sub);
    const QString ready = QDir(sub).filePath(QStringLiteral("ready"));
    QProcess *deaf = o.spawn({QStringLiteral("deaf"), sub, name, ready, QStringLiteral("30000")});
    check(waitForFile(ready, 15000), "unresponsive: deaf primary is up");
    const QString result = QDir(sub).filePath(QStringLiteral("result"));
    QProcess *contender = o.spawn({QStringLiteral("try"), QStringLiteral("activate"), sub, name,
                                   result, QDir(sub).filePath(QStringLiteral("quit")),
                                   QStringLiteral("2500")});
    const bool failedClosed = waitExit(contender, 20000) && contender->exitCode() == 1;
    const QString diag = readAll(result);
    check(failedClosed && diag.contains(QStringLiteral("role=failed")),
          "unresponsive: contender fails closed instead of running unlocked");
    if (!failedClosed || !diag.contains(QStringLiteral("role=failed"))) {
        dumpFile(result);
        dumpChild(contender);
    }
    check(diag.contains(QStringLiteral("voracle.lock")) &&
              diag.contains(QString::number(deaf->processId())),
          "unresponsive: diagnostic names the lock file and holder pid");
    if (!diag.contains(QStringLiteral("voracle.lock")))
        std::cerr << "  expected deaf pid " << deaf->processId() << "\n";
    deaf->kill();
    waitExit(deaf, 5000);
    // Clean-exit release: after the deaf holder is gone, a fresh launch
    // becomes primary (stale socket from the killed holder included).
    const QString result2 = QDir(sub).filePath(QStringLiteral("result2"));
    const QString quit2 = QDir(sub).filePath(QStringLiteral("quit2"));
    QProcess *fresh = o.spawn({QStringLiteral("try"), QStringLiteral("activate"), sub, name, result2,
                               quit2, QStringLiteral("6000")});
    const bool recovered = waitForContent(result2, QStringLiteral("role=primary"), 20000);
    check(recovered, "unresponsive: after holder death the next launch becomes primary");
    if (!recovered) {
        dumpFile(result2);
        dumpChild(fresh);
    }
    touch(quit2);
    check(waitExit(fresh, 15000) && fresh->exitCode() == 0, "unresponsive: fresh primary exits cleanly");
}

static int runAll() {
    Orchestrator o;
    o.root = QDir(QDir::temp()).filePath(
        QStringLiteral("voracle-instance-test-%1").arg(QCoreApplication::applicationPid()));
    QDir().mkpath(o.root);
    unitChecks();
    scenarioConcurrentBurst(o, QDir(o.root).filePath(QStringLiteral("burst")));
    scenarioStartupRace(o, QDir(o.root).filePath(QStringLiteral("race-root")));
    scenarioCrashRecovery(o, QDir(o.root).filePath(QStringLiteral("crash-root")));
    scenarioRestartHandshake(o, QDir(o.root).filePath(QStringLiteral("restart-root")));
    scenarioUnresponsivePrimary(o, QDir(o.root).filePath(QStringLiteral("deaf-root")));
    o.killAll();
    QDir(o.root).removeRecursively();
    std::cout << (failures ? "FAILURES: " : "ALL OK, failures: ") << failures << "\n";
    return failures ? 1 : 0;
}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    const QStringList args = app.arguments();
    const QString mode = args.size() > 1 ? args.at(1) : QStringLiteral("run");
    if (mode == QLatin1String("run"))
        return runAll();
    if (mode == QLatin1String("primary"))
        return helperPrimary(args);
    if (mode == QLatin1String("try"))
        return helperTry(args);
    if (mode == QLatin1String("hold"))
        return helperHold(args);
    if (mode == QLatin1String("deaf"))
        return helperDeaf(args);
    std::cerr << "unknown mode: " << mode.toStdString() << "\n";
    return 2;
}
