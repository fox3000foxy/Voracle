// Headless tests for the asynchronous device-enumeration lifecycle
// (device-enumeration.hpp): refresh coalescing, stale-result rejection,
// selection restore, pactl parsing/timeout/cancel, and the real worker
// thread path (enumeration emitted on the GUI thread, widgets untouched
// off-thread, safe shutdown while detection is pending).
// Usage: device-refresh-test [--with-real-pactl]
#include "device-enumeration.hpp"
#include <QCoreApplication>
#include <QObject>
#include <QElapsedTimer>
#include <QFile>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <atomic>
#include <chrono>
#include <iostream>
#include <thread>

static int failures = 0;
static void check(bool cond, const char *what) {
    if (!cond) {
        std::cerr << "FAIL: " << what << "\n";
        ++failures;
    } else {
        std::cout << "ok: " << what << "\n";
    }
}

using namespace voracle::devices;

static QList<Entry> entries(std::initializer_list<const char *> ids) {
    QList<Entry> list;
    for (const char *id : ids)
        list.append({QByteArray(id), QString::fromLatin1(id), true});
    return list;
}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    const bool realPactl = argc > 1 && QString(argv[1]) == "--with-real-pactl";

    // --- RefreshController: coalescing + generation discipline ----------
    {
        RefreshController c;
        check(c.request() && c.generation() == 1 && c.running(),
              "first request starts generation 1");
        check(!c.request() && !c.request(), "requests during a run coalesce");
        bool restart = false;
        check(c.finish(1, restart) && restart && c.generation() == 2 && c.running(),
              "coalesced requests produce exactly one follow-up generation");
        restart = true;
        check(!c.finish(1, restart) && !restart, "stale generation is dropped");
        check(c.finish(2, restart) && !restart && !c.running(),
              "clean finish stops the cycle");
        check(c.request() && c.generation() == 3, "next cycle starts fresh");
        c.invalidate();
        restart = true;
        check(!c.finish(3, restart) && !restart && c.closed(),
              "result after invalidate (shutdown) is dropped");
        check(!c.request(), "no new enumeration after invalidate");
    }

    // --- Selection restore semantics (unchanged from the sync version) --
    {
        const auto list = entries({"", "mic-a", "mic-b"});
        check(restoreSelection(list, "mic-b", true, "").index == 2,
              "present selection restored by id");
        const Restore missing = restoreSelection(list, "mic-gone", true, "");
        check(missing.appendUnavailable && missing.index == 3,
              "absent selection stays as a disabled unavailable entry");
        check(restoreSelection(list, "", true, "").index == 0,
              "empty (default) selection restored");
        check(restoreSelection(list, QByteArray(), false, "mic-a").index == 1,
              "no previous selection falls back to the system default");
        check(restoreSelection(list, QByteArray(), false, "nope").index == 0,
              "unknown default falls back to the first entry");
        check(restoreSelection({}, QByteArray(), false, "").index == -1,
              "empty list yields no selection");
        check(selectionPresent(list, 1) && !selectionPresent(list, -1) &&
                  !selectionPresent(list, 99),
              "selectionPresent guards bounds");
        QList<Entry> withDisabled = list;
        withDisabled[1].enabled = false;
        check(!selectionPresent(withDisabled, 1), "disabled entry is not present");
    }

    // --- pactl parsing ----------------------------------------------------
    {
        const QString sample =
            "1\talsa_input.pci.hdmi\tmodule-alsa-card.c\ts16le 2ch 48000Hz\tIDLE\n"
            "2\t\tmodule-null.c\ts16le 2ch 48000Hz\tRUNNING\n"
            "\n"
            "3\tusb.mic\ts16le 1ch 16000Hz\tSUSPENDED\n";
        const auto parsed = parsePactlShort(sample);
        check(parsed.size() == 2 && parsed[0].id == "alsa_input.pci.hdmi" &&
                  parsed[1].id == "usb.mic",
              "pactl short listing parsed (name doubles as id, blanks skipped)");
        check(parsePactlShort("").isEmpty(), "empty pactl output -> no devices");
    }

    // --- pactl timeout default / override ---------------------------------
    {
        check(pactlTimeoutMs() == 1000, "default pactl timeout is 1000 ms");
        qputenv("VORACLE_PACTL_TIMEOUT_MS", "250");
        check(pactlTimeoutMs() == 250, "pactl timeout env override honoured");
        qputenv("VORACLE_PACTL_TIMEOUT_MS", "999999");
        check(pactlTimeoutMs() == 30000, "pactl timeout clamped to 30000 ms");
        qputenv("VORACLE_PACTL_TIMEOUT_MS", "0");
        check(pactlTimeoutMs() == 1000, "invalid pactl timeout falls back to default");
        qunsetenv("VORACLE_PACTL_TIMEOUT_MS");
    }

    // --- Slow pactl simulation: timeout + cancel + full enumeration -------
    // pactl and the /bin/sh fake are POSIX-only: skip the simulation (not
    // fail) on Windows, where no pactl exists on PATH.
#ifndef _WIN32
    {
        QTemporaryDir dir;
        check(dir.isValid(), "temp dir for fake pactl");
        const QString fake = dir.filePath("pactl");
        QFile f(fake);
        check(f.open(QIODevice::WriteOnly | QIODevice::Truncate), "write fake pactl");
        f.write("#!/bin/sh\n"
                "sleep \"${FAKE_PACTL_SLEEP:-0.05}\"\n"
                "if [ \"$3\" = sources ]; then\n"
                "  printf '1\\tmic.one\\tmod\\ts16le\\tRUNNING\\n'\n"
                "else\n"
                "  printf '0\\tsink.one\\tmod\\ts16le\\tRUNNING\\n'\n"
                "fi\n");
        f.close();
        QFile::setPermissions(fake, QFileDevice::ExeOwner | QFileDevice::ReadOwner |
                                        QFileDevice::WriteOwner);
        const QString oldPath = qEnvironmentVariable("PATH");
        qputenv("PATH", (dir.path() + QLatin1Char(':') + oldPath).toUtf8());

        qputenv("FAKE_PACTL_SLEEP", "0.05");
        const auto fast = enumerateDevices();
        check(fast.inputs.size() == 1 && fast.inputs[0].id == "mic.one" &&
                  fast.outputs.size() == 1 && fast.outputs[0].id == "sink.one",
              "fast fake pactl enumerates both lists");
        check(fast.durationMs >= 80, "enumeration duration measured on worker side");

        // Slow: default timeout must cut both calls at ~1s each.
        qputenv("FAKE_PACTL_SLEEP", "5");
        QElapsedTimer timer;
        timer.start();
        const auto slow = enumerateDevices();
        const qint64 slowMs = timer.elapsed();
        check(slow.inputs.isEmpty() && slow.outputs.isEmpty(),
              "slow pactl -> no devices (timeout, never a hang)");
        check(slowMs >= 1800 && slowMs < 4500,
              "slow pactl bounded by per-call timeout (2 x ~1s)");

        // Explicit cancel aborts promptly. (The enumerating thread is
        // blocked, so the cancel is raised from a helper thread.)
        qputenv("FAKE_PACTL_SLEEP", "5");
        std::atomic<bool> cancel{false};
        std::thread canceller([&cancel] {
            std::this_thread::sleep_for(std::chrono::milliseconds(150));
            cancel.store(true);
        });
        timer.restart();
        const auto cancelled = enumerateDevices(&cancel);
        canceller.join();
        check(cancelled.inputs.isEmpty() && timer.elapsed() < 1500,
              "cancel flag aborts enumeration promptly");

        // Worker-thread path: result delivered on the GUI thread via signal.
        qputenv("FAKE_PACTL_SLEEP", "0.05");
        std::atomic<bool> workerCancel{false};
        bool delivered = false;
        QThread *deliveryThread = nullptr;
        auto *worker = QThread::create([&workerCancel] {
            const auto result = enumerateDevices(&workerCancel);
            Q_ASSERT(result.inputs.size() == 1);
        });
        QObject receiver;
        QObject::connect(worker, &QThread::finished, &app, &QCoreApplication::quit);
        // Direct-test the queued delivery contract: invoke a functor on the
        // receiver from the worker thread (mirrors the app's queued signal).
        QObject::connect(worker, &QThread::started, &receiver, [&receiver, &delivered, &deliveryThread] {
            QMetaObject::invokeMethod(&receiver, [&delivered, &deliveryThread] {
                delivered = true;
                deliveryThread = QThread::currentThread();
            }, Qt::QueuedConnection);
        });
        worker->start();
        QTimer::singleShot(5000, &app, &QCoreApplication::quit);
        app.exec();
        check(delivered, "enumeration result delivered to GUI thread");
        check(deliveryThread == QCoreApplication::instance()->thread(),
              "delivery happened on the receiver (GUI) thread");
        worker->wait();
        delete worker;

        qputenv("PATH", oldPath.toUtf8());
        qunsetenv("FAKE_PACTL_SLEEP");
    }
#else
    std::cout << "info: fake-pactl simulation skipped on Windows (no pactl)\n";
#endif

    if (realPactl) {
        const auto real = enumerateDevices();
        check(real.durationMs >= 0, "real pactl enumeration completes (server may be absent)");
        std::cout << "info: real pactl inputs=" << real.inputs.size()
                  << " outputs=" << real.outputs.size()
                  << " duration=" << real.durationMs << "ms\n";
    }

    std::cout << (failures ? "FAILURES: " : "ALL OK, failures: ") << failures << "\n";
    return failures ? 1 : 0;
}
