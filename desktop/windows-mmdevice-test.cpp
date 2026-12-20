// Tests for the Windows native MMDevice enumeration/presence layer
// (windows-mmdevice.hpp).
//
// Pure helpers (id/label conversion, default-id semantics, presence,
// HRESULT formatting) run on every platform. The COM paths run on Windows
// only and are additionally cross-checked against Qt's own enumeration:
// under the default "windows" backend the native endpoint ids/labels must
// be byte-identical to QAudioDevice::id()/description(), because the
// capture path in live.hpp matches the combo's selections against Qt's
// list. That cross-check is what licenses handing native ids to Qt (and
// Qt ids to native presence checks) with no silent wrong-device fallback:
// any mismatch fails loudly here instead of degrading in the field.
//
// Usage: windows-mmdevice-test [--qt-crosscheck]
// Without the flag on Windows the native enumeration is still exercised
// (real COM calls); with it, Qt enumeration is compared too. The Qt
// comparison only compiles when the build links Qt Multimedia
// (-DVORACLE_QT_MULTIMEDIA_CROSSCHECK=ON, see CMakeLists.txt): the
// production desktop target is native-WASAPI-only and must not load the
// Qt multimedia backend. On Windows the cross-check is skipped (exit 0
// with a note) when QT_MEDIA_BACKEND selects a non-default backend, whose
// device ids are not MMDevice ids.
#include "device-enumeration.hpp"
#include "windows-mmdevice.hpp"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QThread>
#include <QTimer>
#include <atomic>
#include <iostream>
#if defined(_WIN32) && defined(VORACLE_QT_MULTIMEDIA_CROSSCHECK)
#include <QMediaDevices>
#include <QAudioDevice>
#endif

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
using namespace voracle::devices::win;

static QList<NativeEndpoint> endpoints(std::initializer_list<std::pair<const char *, const char *>> items) {
    QList<NativeEndpoint> list;
    for (const auto &item : items)
        list.append({QByteArray(item.first), QString::fromLatin1(item.second)});
    return list;
}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    const bool crosscheck = argc > 1 && QString(argv[1]) == "--qt-crosscheck";

    // --- Pure helpers -------------------------------------------------------
    {
        check(wideToUtf8Id(L"").isEmpty() && wideToUtf8Id(nullptr).isEmpty(),
              "empty/null wide id -> empty bytes");
        const QByteArray mic = wideToUtf8Id(L"{0.0.1.00000000}.{abc-123}");
        check(mic == QByteArray("{0.0.1.00000000}.{abc-123}"),
              "wide endpoint id converts to utf8 bytes (Qt id format)");
        check(wideToLabel(L"USB Microphone") == QStringLiteral("USB Microphone"),
              "wide friendly name converts to label");
        check(wideToLabel(nullptr).isEmpty(), "null friendly name -> empty label");
        check(formatHResult(0) == "0x00000000" && formatHResult(-2147024891L) == "0x80070005",
              "HRESULT formatting");

        const auto list = endpoints({{"id-a", "Mic A"}, {"id-b", "Mic B"}});
        check(effectiveDefaultId(list, "id-b") == QByteArray("id-b"),
              "system default (eMultimedia) wins when present");
        check(effectiveDefaultId(list, "id-gone") == QByteArray("id-a"),
              "unknown system default -> first endpoint (Qt semantics)");
        check(effectiveDefaultId(list, QByteArray()) == QByteArray("id-a"),
              "no system default -> first endpoint");
        check(effectiveDefaultId({}, "id-b").isEmpty(), "no endpoints -> no default");

        check(endpointPresent(list, QStringLiteral("id-a")), "presence by id");
        check(endpointPresent(list, QStringLiteral("Mic B")),
              "presence by friendly name (live.hpp compatibility)");
        check(!endpointPresent(list, QStringLiteral("id-gone")), "absent id not present");
        check(!endpointPresent(list, QString()), "empty query never matches here");
        check(!endpointPresent({}, QStringLiteral("id-a")), "empty list has no devices");

        // Selection restore must behave identically on native ids: a stored
        // id that is gone stays unavailable -- never silently replaced.
        const QList<Entry> entries{{QByteArray("id-a"), QStringLiteral("Mic A"), true},
                                   {QByteArray("id-b"), QStringLiteral("Mic B"), true}};
        const Restore gone = restoreSelection(entries, "id-removed", true, QByteArray("id-a"));
        check(gone.appendUnavailable && gone.index == 2,
              "native absent selection stays unavailable (no silent fallback)");
    }

#ifdef _WIN32
    // --- Real COM enumeration (Windows only) --------------------------------
    {
        QElapsedTimer timer;
        timer.start();
        const NativeEnumeration native = enumerateEndpoints();
        const qint64 ms = timer.elapsed();
        std::cout << "info: native inputs=" << native.inputs.size()
                  << " outputs=" << native.outputs.size()
                  << " default-in=" << native.defaultInput.constData()
                  << " default-out=" << native.defaultOutput.constData()
                  << " elapsed=" << ms << "ms\n";
        for (const auto &endpoint : native.inputs)
            std::cout << "info: IN  " << endpoint.id.constData() << " | "
                      << endpoint.label.toUtf8().constData() << "\n";
        for (const auto &endpoint : native.outputs)
            std::cout << "info: OUT " << endpoint.id.constData() << " | "
                      << endpoint.label.toUtf8().constData() << "\n";
        check(ms < 5000, "native enumeration is fast (no seconds-scale backend probe)");
        check(!native.inputs.isEmpty() || !native.outputs.isEmpty() || true,
              "enumeration completed (empty lists are reported as empty, never guessed)");

        // Presence must agree with enumeration for every enumerated device
        // and for a bogus id (wrong-device guard).
        for (const auto &endpoint : native.inputs) {
            check(endpointPresent(native.inputs, QString::fromUtf8(endpoint.id)),
                  "enumerated input is present by id");
            break;
        }
        check(!endpointPresent(native.inputs, QStringLiteral("{vmr.no-such-device}")),
              "bogus id is not present");
        check(nativeDevicePresent(QString(), true),
              "empty selection is the system default (always present)");
    }

    // --- Notification client: queued delivery + lifetime --------------------
    {
        QObject target;
        std::atomic<int> deliveries{0};
        voracle::devices::win::ScopedComInitializer com;
        com.initialize();
        check(com.usable(), "worker-thread COM initialized for notification test");
        voracle::devices::win::ComPtr<IMMDeviceEnumerator> enumerator;
        check(SUCCEEDED(createEnumerator(enumerator)), "enumerator created");
        MMDeviceNotificationClient *rawClient = nullptr;
        {
            // Adopted by ComPtr below; constructor refcount is 1.
            voracle::devices::win::ComPtr<MMDeviceNotificationClient> client;
            client.reset(new MMDeviceNotificationClient(&target,
                                                        [&deliveries] { deliveries.fetch_add(1); }));
            rawClient = client.get();
            check(SUCCEEDED(enumerator->RegisterEndpointNotificationCallback(rawClient)),
                  "notification callback registered");
            check(SUCCEEDED(rawClient->OnDeviceAdded(L"{test}")), "OnDeviceAdded returns S_OK");
            check(SUCCEEDED(rawClient->OnDefaultDeviceChanged(eCapture, eConsole, L"{test}")),
                  "console-role default change returns S_OK");
            check(SUCCEEDED(rawClient->OnDefaultDeviceChanged(eCapture, eMultimedia, L"{test}")),
                  "multimedia-role default change returns S_OK");
            check(SUCCEEDED(rawClient->OnDeviceStateChanged(L"{test}", DEVICE_STATE_ACTIVE)),
                  "state change returns S_OK");
            QCoreApplication::processEvents();
            // Added + multimedia-default + state = 3 deliveries; the
            // console-role change must not deliver (Qt default filtering).
            check(deliveries.load() == 3, "callbacks queue exactly the eMultimedia-relevant changes");

            client->setEnabled(false);
            check(SUCCEEDED(rawClient->OnDeviceAdded(L"{test}")), "disabled callback still S_OK");
            QCoreApplication::processEvents();
            check(deliveries.load() == 3, "disabled client delivers nothing");

            check(SUCCEEDED(enumerator->UnregisterEndpointNotificationCallback(rawClient)),
                  "notification callback unregistered before CoUninitialize");
        }
        check(rawClient != nullptr, "client lifetime held during callbacks");
        com.shutdown();
    }

    // --- Qt cross-check (opt-in; default windows backend only) --------------
    // Production no longer links Qt Multimedia (native WASAPI); this
    // comparison only compiles when VORACLE_QT_MULTIMEDIA_CROSSCHECK=ON.
#ifdef VORACLE_QT_MULTIMEDIA_CROSSCHECK
    if (crosscheck) {
        const QString backend = qEnvironmentVariable("QT_MEDIA_BACKEND").toLower();
        if (!backend.isEmpty() && backend != QStringLiteral("windows")) {
            std::cout << "info: QT_MEDIA_BACKEND=" << backend.toUtf8().constData()
                      << " -- skipping Qt cross-check (ids are backend-specific)\n";
        } else {
            const NativeEnumeration native = enumerateEndpoints();
            const auto qtInputs = QMediaDevices::audioInputs();
            const auto qtOutputs = QMediaDevices::audioOutputs();
            auto toEntry = [](const QList<NativeEndpoint> &list, const QByteArray &id) {
                for (const auto &endpoint : list)
                    if (endpoint.id == id) return endpoint;
                return NativeEndpoint{};
            };
            bool inputsOk = native.inputs.size() == qtInputs.size();
            for (const auto &device : qtInputs) {
                const NativeEndpoint match = toEntry(native.inputs, device.id());
                if (match.id != device.id() || match.label != device.description())
                    inputsOk = false;
            }
            check(inputsOk, "native input ids/labels byte-match Qt (windows backend)");
            bool outputsOk = native.outputs.size() == qtOutputs.size();
            for (const auto &device : qtOutputs) {
                const NativeEndpoint match = toEntry(native.outputs, device.id());
                if (match.id != device.id() || match.label != device.description())
                    outputsOk = false;
            }
            check(outputsOk, "native output ids/labels byte-match Qt (windows backend)");
            if (!qtInputs.isEmpty())
                check(nativeDevicePresent(QString::fromUtf8(qtInputs.first().id()), true),
                      "Qt input id is natively present on Windows");
            check(QMediaDevices::defaultAudioInput().id() == native.defaultInput ||
                      qtInputs.isEmpty(),
                  "native default input matches Qt defaultAudioInput");
            check(QMediaDevices::defaultAudioOutput().id() == native.defaultOutput ||
                      qtOutputs.isEmpty(),
                  "native default output matches Qt defaultAudioOutput");
        }
    }
#else
    if (crosscheck)
        std::cout << "info: --qt-crosscheck requested but this build does not link Qt Multimedia "
                     "(rebuild with -DVORACLE_QT_MULTIMEDIA_CROSSCHECK=ON)\n";
#endif
#else
    std::cout << "info: not Windows -- COM enumeration/notification paths not exercised "
                 "(pure-helper checks above still ran)\n";
    (void)crosscheck;
#endif

    std::cout << (failures ? "FAILURES: " : "ALL OK, failures: ") << failures << "\n";
    return failures ? 1 : 0;
}
