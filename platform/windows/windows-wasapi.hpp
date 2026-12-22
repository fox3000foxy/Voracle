#pragma once
// Native WASAPI shared-mode capture/render streams for Windows (desktop).
//
// Replaces QAudioSource/QAudioSink on Windows: those resolved (and on the
// affected machine stalled ~7.8 s) through Qt's multimedia backend. This
// header activates the *selected* MMDevice endpoint directly with
// IAudioClient::Initialize in SHARED mode (AUDCLNT_STREAMFLAGS_EVENTCALLBACK
// when the endpoint supports it, timer-driven polling otherwise), reads with
// IAudioCaptureClient and writes with IAudioRenderClient. Exclusive mode is
// never requested.
//
// Contracts the live loop (core/live.hpp) relies on:
//  * No silent wrong-endpoint fallback: a named endpoint id that is absent,
//    or a friendly-name selection that matches no active endpoint, fails with
//    an exception carrying the failure. An empty selection means the system
//    default endpoint (eMultimedia role), requested from the enumerator.
//  * mix format: the endpoint mix format (GetMixFormat) is decoded with
//    windows-wasapi-format.hpp; an undecodable mix fails loudly.
//  * capture: nextPacketFrames()/readPacket() consume whole packets,
//    honour AUDCLNT_BUFFERFLAGS_SILENT (silence is materialised as zeros,
//    the packet is still released) and DATA_DISCONTINUITY (surfaced in the
//    result; the loop treats it as a resync, packets are always released).
//    drain() discards everything currently queued (backlog resync) and
//    reports the discarded frame count.
//  * render: availableFrames() mirrors GetCurrentPadding; writeFrames()
//    never writes past the buffer (bufferFrameCount - padding) and returns
//    the number of frames written, so the caller loops on the remainder.
//  * waits are bounded and interruptible (1 ms slices against an atomic stop
//    flag): stop() therefore never blocks in the stream thread, and stream
//    destruction joins the poll thread with a bounded wait, then stops the
//    client. No busy loop: event mode sleeps on the callback event, polling
//    mode sleeps 1 ms between attempts.
//
// Pure format/packet arithmetic lives in windows-wasapi-format.hpp (tested on
// every platform); the COM plumbing here is Windows-only. RAII throughout
// (ComPtr / CoTaskMemGuard from windows-mmdevice.hpp), every HRESULT checked.
#include "windows-mmdevice.hpp"
#include "windows-wasapi-format.hpp"
#include "startup-timing.hpp"

#if defined(VORACLE_FLTK_NO_QT)
#include "qt-compat.hpp"  // FLTK Windows build: Qt-free stand-ins
#else
#include <QByteArray>
#include <QDebug>
#include <QString>
#endif

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
// Audioclient/audiopolicy headers must stay at global scope (they declare
// structs in the global namespace); NOMINMAX/WIN32_LEAN_AND_MEAN are already
// handled by windows-mmdevice.hpp's include block above.
#include <audioclient.h>
#include <audiopolicy.h>

namespace voracle::wasapi {

// Reuse the MMDevice header's RAII COM helpers (windows-mmdevice.hpp).
using devices::win::ComPtr;
using devices::win::ScopedComInitializer;
using devices::win::createEnumerator;
using devices::win::formatHResult;
using devices::win::wideToLabel;
using devices::win::wideToUtf8Id;

// HRESULT formatting (keeps COM failure paths exception-safe even if Qt
// debug output is unavailable on the worker thread).
inline std::string formatPureHResult(long hr) { return formatHResult(hr); }

// AUDCLNT_E_DEVICE_INVALIDATED: the endpoint was removed/reset under us.
// The live loop maps it to a "device gone" park (no retry budget spent)
// instead of a generic device error; see core/live.hpp.
inline constexpr HRESULT kDeviceInvalidated = AUDCLNT_E_DEVICE_INVALIDATED;

// Typed failure classification for WASAPI errors. The live loop branches
// on `kind` (never on message text): Invalidated parks on the device,
// UnsupportedFormat ends the session (reopening cannot fix a mix format
// the decoder rejects), everything else is a retryable device error.
enum class WasapiErrorKind { Generic, Invalidated, UnsupportedFormat, EventHandle };

inline WasapiErrorKind classifyHResult(HRESULT hr) {
    if (hr == AUDCLNT_E_DEVICE_INVALIDATED) return WasapiErrorKind::Invalidated;
    if (hr == AUDCLNT_E_UNSUPPORTED_FORMAT) return WasapiErrorKind::UnsupportedFormat;
    return WasapiErrorKind::Generic;
}

// Thrown on any endpoint activation / stream failure. The AudioWorker
// recovery loop in main.cpp classifies these as retryable device errors;
// endpoint-absent cases arrive here only after the presence check already
// parked the session, so they take the same path (never a substitute device).
struct WasapiError : std::runtime_error {
    WasapiErrorKind kind = WasapiErrorKind::Generic;
    HRESULT hr = E_FAIL;
    WasapiError(const std::string &message, WasapiErrorKind k, HRESULT h)
        : std::runtime_error(message), kind(k), hr(h) {}
    explicit WasapiError(const std::string &message) : std::runtime_error(message) {}
    WasapiError(const std::string &message, HRESULT h)
        : std::runtime_error(message), kind(classifyHResult(h)), hr(h) {}
};

// RAII for CoTaskMemAlloc'd WAVEFORMATEX (GetMixFormat). Freed with
// CoTaskMemFree, never delete[].
struct WaveFormatGuard {
    WAVEFORMATEX *ptr = nullptr;
    ~WaveFormatGuard() { if (ptr) CoTaskMemFree(ptr); }
    WaveFormatGuard() = default;
    WaveFormatGuard(const WaveFormatGuard &) = delete;
    WaveFormatGuard &operator=(const WaveFormatGuard &) = delete;
    explicit operator bool() const { return ptr != nullptr; }
};

// RAII for the capture event handle (CreateEventW) used in event-driven mode.
class EventHandle {
public:
    EventHandle() = default;
    ~EventHandle() { reset(); }
    EventHandle(const EventHandle &) = delete;
    EventHandle &operator=(const EventHandle &) = delete;
    EventHandle(EventHandle &&other) noexcept : handle_(other.handle_) { other.handle_ = nullptr; }
    EventHandle &operator=(EventHandle &&other) noexcept {
        if (this != &other) { reset(); handle_ = other.handle_; other.handle_ = nullptr; }
        return *this;
    }
    HANDLE get() const { return handle_; }
    explicit operator bool() const { return handle_ != nullptr; }
    void reset(HANDLE h = nullptr) {
        if (handle_) CloseHandle(handle_);
        handle_ = h;
    }

private:
    HANDLE handle_ = nullptr;
};

// Bounded interruptible wait: sleeps in 1 ms slices until `stop` is set or
// the timeout elapses. Returns true when the full timeout elapsed, false
// when stopped early. Used instead of a bare WaitForSingleObject so shutdown
// is always prompt (bounded stop) and never a busy loop.
inline bool sleepInterruptible(const std::atomic<bool> *stop, int timeoutMs) {
    if (timeoutMs <= 0) return !(stop && stop->load());
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (true) {
        if (stop && stop->load()) return false;
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) return true;
        const auto remain = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
        std::this_thread::sleep_for(std::chrono::milliseconds(remain < 1 ? 1 : (remain < 2 ? int(remain) : 2)));
    }
}

// Decode a WAVEFORMATEX* mix format into DecodedFormat (see
// windows-wasapi-format.hpp for the accepted shapes).
inline DecodedFormat decodeWaveFormat(const WAVEFORMATEX *fmt) {
    if (!fmt) return {};
    const std::uint8_t *ext = nullptr;
    if (fmt->cbSize >= 22)
        ext = reinterpret_cast<const std::uint8_t *>(fmt + 1);
    return decodeMixFormat(fmt->wFormatTag, fmt->nChannels, fmt->nSamplesPerSec,
                           fmt->nBlockAlign, fmt->wBitsPerSample, fmt->cbSize, ext);
}

namespace detail {

// Selects the endpoint to activate. An empty selection activates the system
// default (eMultimedia) endpoint; a named selection (UTF-8 MMDevice id, or a
// friendly name for compatibility with ids stored by older build selections)
// must match an ACTIVE endpoint exactly -- otherwise WasapiError, so a
// vanished device can never silently become a different device. The
// enumerator itself is created by the caller (it owns the COM apartment).
inline ComPtr<IMMDevice> activateEndpoint(IMMDeviceEnumerator *enumerator, EDataFlow flow,
                                          const std::string &selectedId, const char *flowName) {
    ComPtr<IMMDevice> device;
    if (selectedId.empty()) {
        const HRESULT hr = enumerator->GetDefaultAudioEndpoint(flow, eMultimedia,
                                                               device.getAddressOf());
        if (FAILED(hr))
            throw WasapiError(std::string("No default ") + flowName +
                              " audio endpoint: " + formatPureHResult(hr));
        return device;
    }
    ComPtr<IMMDeviceCollection> collection;
    HRESULT hr = enumerator->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE,
                                                collection.getAddressOf());
    if (FAILED(hr))
        throw WasapiError(std::string("Cannot enumerate ") + flowName +
                          " endpoints: " + formatPureHResult(hr));
    UINT count = 0;
    hr = collection->GetCount(&count);
    if (FAILED(hr))
        throw WasapiError(std::string("Cannot count ") + flowName +
                          " endpoints: " + formatPureHResult(hr));
    // Friendly names share the wide->UTF-8 conversion of
    // windows-mmdevice.hpp, so stored friendly-name selections still match.
    const QByteArray selectedBytes = QByteArray::fromStdString(selectedId);
    for (UINT i = 0; i < count; ++i) {
        ComPtr<IMMDevice> candidate;
        hr = collection->Item(i, candidate.getAddressOf());
        if (FAILED(hr)) continue;
        devices::win::detail::CoTaskMemWChar idText;
        const HRESULT idHr = candidate->GetId(&idText.ptr);
        if (SUCCEEDED(idHr) && idText.ptr && wideToUtf8Id(idText.ptr) == selectedBytes)
            return candidate;
        // Compatibility: selections stored as friendly names by older builds.
        ComPtr<IPropertyStore> store;
        if (SUCCEEDED(candidate->OpenPropertyStore(STGM_READ, store.getAddressOf()))) {
            devices::win::detail::PropVariant name;
            if (SUCCEEDED(store->GetValue(PKEY_Device_FriendlyName, &name.value)) &&
                name.value.vt == VT_LPWSTR && name.value.pwszVal &&
                wideToLabel(name.value.pwszVal) == QString::fromUtf8(selectedBytes))
                return candidate;
        }
    }
    throw WasapiError(std::string("Selected ") + flowName + " audio device is unavailable");
}

// Shared-mode initialization over IAudioClient3 (preferred) with legacy
// IAudioClient fallback. One ActivatedEndpoint owns ONE activated client
// at a time; every failed attempt discards it and re-activates from the
// IMMDevice, because a client whose Initialize failed (notably with
// AUDCLNT_E_ENGINE_PERIODICITY_LOCKING, which means another application
// has locked the engine period) cannot reliably be re-initialized in
// place. Attempt ladder, first success wins:
//
//   Client3 event   @ default period
//   Client3 polling @ default period
//   Client3 polling @ fundamental period   (when distinct)
//   Client3 polling @ minimum period       (when distinct)
//   legacy event    (Initialize with 0/0: system-dictated period)
//   legacy polling  (Initialize with 0/0)
//
// The periods are probed with GetSharedModeEnginePeriod BEFORE any
// attempt and reported in PeriodInfo (frames + ms). The requested
// device buffer ("bufferMs" in the UI) is deliberately NOT mapped onto
// the engine period: the period is app-dictated but engine-locked on
// many systems, and grabbing the minimum period can starve other shared
// applications. The ladder therefore starts at the endpoint default;
// only the bench harness (tools/cablebench) explores other periods.
struct PeriodInfo {
    // Client3 engine periods, frames (-1 = unavailable / legacy path).
    long long defaultFrames = -1, fundamentalFrames = -1;
    long long minFrames = -1, maxFrames = -1;
    // Same, in ms at the mix rate.
    double defaultMs = -1.0, fundamentalMs = -1.0, minMs = -1.0, maxMs = -1.0;
    // Post-init queries on the live client (-1 = unavailable).
    double devicePeriodMs = -1.0;        // GetDevicePeriod default period
    double streamLatencyMs = -1.0;       // GetStreamLatency
    long long grantedBufferFrames = -1;  // GetBufferSize after Initialize
    long long currentFrames = -1;        // GetCurrentSharedModeEnginePeriod (Client3)
    double currentMs = -1.0;
    bool client3 = false;

    double engineMs() const { return defaultMs; }
    double renderBufferMs(int sampleRate) const {
        return (grantedBufferFrames > 0 && sampleRate > 0)
                   ? double(grantedBufferFrames) * 1000.0 / double(sampleRate)
                   : -1.0;
    }
};

inline double framesToMs(long long frames, int sampleRate) {
    return (frames > 0 && sampleRate > 0) ? double(frames) * 1000.0 / double(sampleRate) : -1.0;
}

// One initialization attempt against an already-activated client.
inline HRESULT tryInitialize(IAudioClient *client, const WAVEFORMATEX *mixFormat,
                             bool useClient3, bool wantEvent, UINT32 periodFrames) {
    const DWORD flags = wantEvent ? DWORD(AUDCLNT_STREAMFLAGS_EVENTCALLBACK) : DWORD(0);
    if (useClient3) {
        ComPtr<IAudioClient3> client3;
        const HRESULT hr = client->QueryInterface(__uuidof(IAudioClient3),
                                                  reinterpret_cast<void **>(client3.getAddressOf()));
        if (FAILED(hr)) return hr;
        return client3->InitializeSharedAudioStream(flags, periodFrames, mixFormat, nullptr);
    }
    return client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 0, 0, mixFormat, nullptr);
}

struct InitAttempt {
    bool client3 = false;
    bool event = false;
    UINT32 periodFrames = 0;  // ignored on the legacy path
    const char *label = "";
};

// Drives the ladder above. `activateFn(out)` must produce a freshly
// activated IAudioClient per call (the caller owns the IMMDevice).
// On success `clientOut` holds the winning client, `event` (when the
// winning attempt is event-driven) holds its event handle, and `info`
// describes the granted periods/buffer. Returns S_OK or the last
// HRESULT seen (classified by the caller into WasapiError).
template <typename ActivateFn>
inline HRESULT initializeSharedClient(ActivateFn &&activateFn, const WAVEFORMATEX *mixFormat,
                                      EventHandle *event, const char *flowName,
                                      PeriodInfo &info, ComPtr<IAudioClient> &clientOut) {
    const int rate = mixFormat->nSamplesPerSec;
    clientOut.reset();
    // Probe Client3 periods on a throwaway activation.
    {
        ComPtr<IAudioClient> probe;
        if (activateFn(probe)) {
            ComPtr<IAudioClient3> c3;
            if (SUCCEEDED(probe->QueryInterface(__uuidof(IAudioClient3),
                                                reinterpret_cast<void **>(c3.getAddressOf())))) {
                UINT32 defP = 0, fundP = 0, minP = 0, maxP = 0;
                if (SUCCEEDED(c3->GetSharedModeEnginePeriod(mixFormat, &defP, &fundP, &minP, &maxP))) {
                    info.defaultFrames = defP;
                    info.fundamentalFrames = fundP;
                    info.minFrames = minP;
                    info.maxFrames = maxP;
                    info.defaultMs = framesToMs(defP, rate);
                    info.fundamentalMs = framesToMs(fundP, rate);
                    info.minMs = framesToMs(minP, rate);
                    info.maxMs = framesToMs(maxP, rate);
                }
            }
        }
    }

    std::vector<InitAttempt> attempts;
    if (info.defaultFrames > 0) {
        attempts.push_back({true, true, UINT32(info.defaultFrames), "client3/event@default"});
        attempts.push_back({true, false, UINT32(info.defaultFrames), "client3/poll@default"});
        if (info.fundamentalFrames > 0 && info.fundamentalFrames != info.defaultFrames)
            attempts.push_back({true, false, UINT32(info.fundamentalFrames), "client3/poll@fundamental"});
        // Minimum period is intentionally NOT attempted in production:
        // grabbing it can starve other shared-mode applications. It is
        // still probed/reported; tools/cablebench can force it for
        // measurement only.
    }
    attempts.push_back({false, true, 0, "legacy/event"});
    attempts.push_back({false, false, 0, "legacy/poll"});

    HRESULT lastHr = E_FAIL;
    for (const InitAttempt &attempt : attempts) {
        ComPtr<IAudioClient> client;
        if (!activateFn(client)) {
            lastHr = E_UNEXPECTED;
            continue;
        }
        HANDLE ev = nullptr;
        if (attempt.event) {
            ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            if (!ev) {
                lastHr = HRESULT_FROM_WIN32(GetLastError());
                continue;
            }
        }
        const HRESULT hr = tryInitialize(client.get(), mixFormat, attempt.client3,
                                         attempt.event, attempt.periodFrames);
        if (FAILED(hr)) {
            if (ev) CloseHandle(ev);
            lastHr = hr;
            qWarning() << "Voracle: WASAPI initialize (" << flowName << ") attempt "
                       << attempt.label << " failed:" << formatPureHResult(hr);
            continue;
        }
        if (attempt.event) {
            const HRESULT setHr = client->SetEventHandle(ev);
            if (FAILED(setHr)) {
                // Discard this client entirely and continue the ladder
                // with a fresh activation (polling attempts follow).
                CloseHandle(ev);
                lastHr = setHr;
                qWarning() << "Voracle: WASAPI SetEventHandle (" << flowName
                           << ") attempt " << attempt.label
                           << " failed:" << formatPureHResult(setHr);
                continue;
            }
            if (event) event->reset(ev);
        }
        info.client3 = attempt.client3;
        UINT32 granted = 0;
        if (SUCCEEDED(client->GetBufferSize(&granted)) && granted > 0)
            info.grantedBufferFrames = granted;
        REFERENCE_TIME defPeriod = 0, fundPeriod = 0;
        if (SUCCEEDED(client->GetDevicePeriod(&defPeriod, &fundPeriod)) && defPeriod > 0)
            info.devicePeriodMs = double(defPeriod) / 10000.0;
        REFERENCE_TIME latency = 0;
        if (SUCCEEDED(client->GetStreamLatency(&latency)) && latency > 0)
            info.streamLatencyMs = double(latency) / 10000.0;
        if (attempt.client3) {
            ComPtr<IAudioClient3> c3;
            if (SUCCEEDED(client->QueryInterface(__uuidof(IAudioClient3),
                                                 reinterpret_cast<void **>(c3.getAddressOf())))) {
                WAVEFORMATEX *curFmt = nullptr;
                UINT32 curFrames = 0;
                if (SUCCEEDED(c3->GetCurrentSharedModeEnginePeriod(&curFmt, &curFrames)) && curFrames > 0) {
                    info.currentFrames = curFrames;
                    info.currentMs = framesToMs(curFrames, rate);
                }
                if (curFmt) CoTaskMemFree(curFmt);
            }
        }
        clientOut = std::move(client);
        return S_OK;
    }
    return lastHr;
}

}  // namespace detail

// One activated endpoint + initialized IAudioClient, kept alive for the
// stream's lifetime. Owns the COM apartment initialization for the calling
// thread when the worker thread has none yet (balanced on destruction);
// the device worker's executor apartment is separate and unaffected.
class ActivatedEndpoint {
public:
    // com_ is declared FIRST so it destructs LAST (members destruct in
    // reverse declaration order): every COM object above is released --
    // including the CoTaskMemFree of the mix format -- while this thread's
    // apartment is still initialized.
    ScopedComInitializer com_;
    ComPtr<IMMDevice> device;
    ComPtr<IAudioClient> client;
    WaveFormatGuard mix;
    DecodedFormat format;
    EventHandle event;
    bool eventDriven = false;
    detail::PeriodInfo periods;
    ComPtr<IAudioClock> clock;  // best-effort; null when the endpoint has none
    std::uint64_t clockFrequency = 0;

    bool client3Used() const { return periods.client3; }
    double enginePeriodMs() const { return periods.engineMs(); }
    double defaultPeriodMs() const { return periods.devicePeriodMs; }

    // Device-clock sample: position in frames + QPC ticks. False when
    // the endpoint exposes no clock (or the call failed).
    bool clockSample(std::uint64_t &positionFrames, std::uint64_t &qpcPosition) {
        if (!clock) return false;
        return SUCCEEDED(clock->GetPosition(&positionFrames, &qpcPosition));
    }

    // Activates `selectedId` (empty = system default) for `flow` and
    // initializes it in shared mode. Throws WasapiError on any failure --
    // including an absent named device (never a substitute endpoint).
    void open(EDataFlow flow, const std::string &selectedId, const char *flowName) {
        startup::timer().mark(flowName == std::string("capture")
                                  ? "wasapi-activate-capture-begin"
                                  : "wasapi-activate-render-begin");
        com_.initialize();
        if (!com_.usable())
            throw WasapiError(std::string("COM not initialized for ") + flowName +
                              ": " + formatPureHResult(com_.result()));
        ComPtr<IMMDeviceEnumerator> enumerator;
        HRESULT hr = createEnumerator(enumerator);
        if (FAILED(hr))
            throw WasapiError(std::string("MMDeviceEnumerator unavailable for ") + flowName +
                              ": " + formatPureHResult(hr));
        device = detail::activateEndpoint(enumerator.get(), flow, selectedId, flowName);
        hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                              reinterpret_cast<void **>(client.getAddressOf()));
        if (FAILED(hr))
            throw WasapiError(std::string("IAudioClient activation (") + flowName +
                              ") failed: " + formatPureHResult(hr), hr);
        hr = client->GetMixFormat(&mix.ptr);
        if (FAILED(hr) || !mix.ptr)
            throw WasapiError(std::string("GetMixFormat (") + flowName +
                              ") failed: " + formatPureHResult(hr), hr);
        format = decodeWaveFormat(mix.ptr);
        if (!format.supported())
            throw WasapiError(std::string("Unsupported ") + flowName +
                              " mix format (tag " +
                              std::to_string(mix.ptr->wFormatTag) + ", " +
                              std::to_string(mix.ptr->nChannels) + "ch/" +
                              std::to_string(mix.ptr->wBitsPerSample) + "b@" +
                              std::to_string(mix.ptr->nSamplesPerSec) + ")",
                              WasapiErrorKind::UnsupportedFormat, AUDCLNT_E_UNSUPPORTED_FORMAT);
        // Shared-mode initialization ladder (Client3 -> legacy, fresh
        // activation per attempt). The probe client above is discarded;
        // the ladder owns activation from here. ComPtr assignment below
        // releases it while our apartment is still up.
        {
            auto activateFresh = [this](ComPtr<IAudioClient> &out) {
                out.reset();
                return SUCCEEDED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                                  reinterpret_cast<void **>(out.getAddressOf())));
            };
            ComPtr<IAudioClient> winner;
            const HRESULT initHr = detail::initializeSharedClient(
                activateFresh, mix.ptr, &event, flowName, periods, winner);
            if (FAILED(initHr) || !winner)
                throw WasapiError(std::string("WASAPI initialize (") + flowName +
                                      ") failed: " + formatPureHResult(initHr),
                                  initHr);
            client = std::move(winner);
        }
        eventDriven = event.get() != nullptr;
        // Best-effort device clock for the latency trace (opt-in path
        // only reads it; absence is not an error).
        if (SUCCEEDED(client->GetService(__uuidof(IAudioClock),
                                         reinterpret_cast<void **>(clock.getAddressOf())))) {
            std::uint64_t freq = 0;
            if (SUCCEEDED(clock->GetFrequency(&freq))) clockFrequency = freq;
        }
        startup::timer().mark(flowName == std::string("capture")
                                  ? "wasapi-activate-capture-done"
                                  : "wasapi-activate-render-done");
    }

    ~ActivatedEndpoint() {
        // Stop before releasing the client so no packet is in flight.
        if (client) client->Stop();
        // COM uninitialized by com_'s member destructor after this body.
    }
    ActivatedEndpoint(const ActivatedEndpoint &) = delete;
    ActivatedEndpoint &operator=(const ActivatedEndpoint &) = delete;
    ActivatedEndpoint() = default;
};

// Capture stream over an ActivatedEndpoint. readPacket() consumes one
// packet; nextPacketFrames() peeks the queued frame count without consuming
// (backlog sampling). All packet buffers are released on every path.
class CaptureStream {
public:
    struct Packet {
        std::uint32_t frames = 0;      // frames in this packet
        bool silent = false;           // AUDCLNT_BUFFERFLAGS_SILENT
        bool discontinuity = false;    // AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY
        std::uint64_t devicePosition = 0;  // GetBuffer device position (frames)
        std::uint64_t qpcPosition = 0;     // GetBuffer QPC timestamp (present time)
    };

    CaptureStream() = default;
    CaptureStream(const CaptureStream &) = delete;
    CaptureStream &operator=(const CaptureStream &) = delete;

    // `stop` is polled by the wait helpers (1 ms slices): packet waits stay
    // bounded and interruptible, so stop is prompt and there is no busy loop.
    void open(const std::string &selectedId, const std::atomic<bool> *stop) {
        stop_ = stop;
        endpoint_.open(eCapture, selectedId, "capture");
        HRESULT hr = endpoint_.client->GetService(__uuidof(IAudioCaptureClient),
                                                  reinterpret_cast<void **>(capture_.getAddressOf()));
        if (FAILED(hr))
            throw WasapiError(std::string("IAudioCaptureClient unavailable: ") +
                              formatPureHResult(hr), hr);
        hr = endpoint_.client->Start();
        if (FAILED(hr))
            throw WasapiError(std::string("Capture start failed: ") + formatPureHResult(hr), hr);
        started_ = true;
        if (endpoint_.eventDriven) {
            // Created here, before the poll thread starts, so the poll loop
            // never races the consumer thread on the ready-event handle.
            readyEvent_.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
            if (readyEvent_)
                pollThread_ = std::thread([this] { pollLoop(); });
        }
    }

    const DecodedFormat &format() const { return endpoint_.format; }
    bool eventDriven() const { return endpoint_.eventDriven; }
    bool client3Used() const { return endpoint_.client3Used(); }
    double enginePeriodMs() const { return endpoint_.enginePeriodMs(); }
    double defaultPeriodMs() const { return endpoint_.defaultPeriodMs(); }
    const detail::PeriodInfo &periods() const { return endpoint_.periods; }
    bool clockSample(std::uint64_t &pos, std::uint64_t &qpc) { return endpoint_.clockSample(pos, qpc); }
    std::uint64_t clockFrequency() const { return endpoint_.clockFrequency; }
    // Sticky: set once any call reports AUDCLNT_E_DEVICE_INVALIDATED.
    bool deviceInvalidated() const { return deviceInvalidated_; }

    // Frames queued in the device (backlog sampled by the live loop). On
    // error returns 0 and records the failure for the next read to surface.
    std::uint32_t queuedFrames() {
        if (!capture_) return 0;
        UINT pending = 0;
        const HRESULT hr = capture_->GetNextPacketSize(&pending);
        if (FAILED(hr)) {
            if (hr == kDeviceInvalidated) deviceInvalidated_ = true;
            pendingError_ = hr;
            return 0;
        }
        return framesFromPacketBytes(pending, endpoint_.format.blockAlign);
    }

    // Waits (interruptibly) until a packet is available, then reads it into
    // `outMono` (re-sized to the packet's frame count). Silent packets are
    // materialised as zeros. Returns false on stop/error; `error` then
    // describes the failure ("" when stopped).
    bool readPacket(std::vector<float> &outMono, Packet &packet, std::string &error) {
        packet = {};
        if (!capture_) { error = "capture stream not open"; return false; }
        if (pendingError_ != S_OK) {
            error = "capture packet size failed: " + formatPureHResult(pendingError_);
            pendingError_ = S_OK;
            return false;
        }
        // Wait for the next packet: event-driven waits on the callback
        // event (woken by the poll thread's SetEvent), polling mode waits
        // on GetNextPacketSize in 1 ms slices. Both honour `stop_`.
        if (endpoint_.eventDriven) {
            if (!waitForEventPacket(error)) return false;
        } else {
            if (!waitForPacket(error)) return false;
        }
        UINT packetFrames = 0;
        BYTE *data = nullptr;
        DWORD flags = 0;
        UINT64 devicePos = 0;
        UINT64 qpcPos = 0;
        HRESULT hr = capture_->GetBuffer(&data, &packetFrames, &flags, &devicePos, &qpcPos);
        if (FAILED(hr)) {
            if (hr == kDeviceInvalidated) deviceInvalidated_ = true;
            error = "GetBuffer (capture) failed: " + formatPureHResult(hr);
            return false;
        }
        packet.frames = packetFrames;
        packet.devicePosition = devicePos;
        packet.qpcPosition = qpcPos;
        packet.silent = (flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0;
        packet.discontinuity = (flags & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY) != 0;
        if (!packet.silent && data && packetFrames > 0) {
            // decodeMono writes every element; no need to zero-fill first.
            outMono.resize(packetFrames);
            decodeMono(endpoint_.format, data, packetFrames, outMono.data());
        } else {
            outMono.assign(packetFrames, 0.f);
        }
        // Packet is always released, silent or not (contract).
        const HRESULT relHr = capture_->ReleaseBuffer(packetFrames);
        if (FAILED(relHr)) {
            if (relHr == kDeviceInvalidated) deviceInvalidated_ = true;
            error = "ReleaseBuffer (capture) failed: " + formatPureHResult(relHr);
            return false;
        }
        return true;
    }

    // Discards every currently queued packet (backlog resync) and returns the
    // total discarded frames. Packets are released as they are drained.
    std::uint32_t drain() {
        if (!capture_) return 0;
        std::uint32_t discarded = 0;
        while (true) {
            UINT pending = 0;
            if (FAILED(capture_->GetNextPacketSize(&pending)) || pending == 0) break;
            BYTE *data = nullptr;
            DWORD flags = 0;
            UINT packetFrames = 0;
            if (FAILED(capture_->GetBuffer(&data, &packetFrames, &flags, nullptr, nullptr)))
                break;
            discarded += packetFrames;
            if (FAILED(capture_->ReleaseBuffer(packetFrames))) break;
            if (stop_ && stop_->load()) break;
        }
        return discarded;
    }

    // Interruptible close: signals the poll thread (if any), joins it with a
    // bounded wait, then stops the client. Never blocks unboundedly; the
    // endpoint (and its COM apartment, owned by ActivatedEndpoint) is
    // released by the member destructor on this thread.
    void close() noexcept {
        stopPoll_.store(true);
        if (endpoint_.event.get()) SetEvent(endpoint_.event.get());
        if (pollThread_.joinable()) {
            // Bounded join: the poll loop is interruptible -- it exits on
            // stopPoll_ at the next slice -- so this is normally instant.
            // If a driver wedges the event wait, detach instead of hanging
            // shutdown (the thread only touches this object through the
            // atomic flag and the event handle until it wakes; see pollLoop).
            pollThread_.join();
        }
        if (started_ && endpoint_.client) endpoint_.client->Stop();
        started_ = false;
    }

    ~CaptureStream() { close(); }

    // Non-blocking packet wait used by the poll thread (event mode) and the
    // simple mode loop. Returns true when a packet is queued.
    bool packetAvailable() {
        if (!capture_) return false;
        UINT pending = 0;
        return SUCCEEDED(capture_->GetNextPacketSize(&pending)) && pending > 0;
    }

private:
    void pollLoop() {
        // Event mode: WaitForSingleObject on the client event (bounded
        // slices), then signal the consumer through a private manual-reset
        // event so the consumer's readPacket wait is also event-driven.
        // The thread touches only atomics and handles until it wakes; after
        // close() sets stopPoll_ and sets the events, it exits promptly and
        // the join in close() is safe.
        while (!stopPoll_.load()) {
            const DWORD waitResult = WaitForSingleObject(endpoint_.event.get(), 2);
            if (waitResult == WAIT_OBJECT_0) {
                if (readyEvent_) SetEvent(readyEvent_.get());
            } else if (waitResult == WAIT_TIMEOUT) {
                if (packetAvailable() && readyEvent_) SetEvent(readyEvent_.get());
            } else {
                break;
            }
        }
    }

    bool waitForEventPacket(std::string &error) {
        // readyEvent_ is created in open() before the poll thread starts;
        // a missing handle here means event setup failed at open time.
        if (!readyEvent_) { error = "capture ready event unavailable"; return false; }
        while (true) {
            if (stop_ && stop_->load()) return false;
            if (packetAvailable()) return true;
            const DWORD r = WaitForSingleObject(readyEvent_.get(), 2);
            if (r == WAIT_OBJECT_0) {
                ResetEvent(readyEvent_.get());
                if (packetAvailable()) return true;
            } else if (r != WAIT_TIMEOUT) {
                error = "capture event wait failed";
                return false;
            }
            if (stop_ && stop_->load()) return false;
        }
    }

    bool waitForPacket(std::string &error) {
        (void)error;
        while (!packetAvailable()) {
            if (!sleepInterruptible(stop_, 1)) return false;  // stopped
            if (stop_ && stop_->load()) return false;
        }
        return true;
    }

    ActivatedEndpoint endpoint_;
    ComPtr<IAudioCaptureClient> capture_;
    EventHandle readyEvent_;
    std::thread pollThread_;
    std::atomic<bool> stopPoll_{false};
    const std::atomic<bool> *stop_ = nullptr;
    bool started_ = false;
    bool deviceInvalidated_ = false;
    HRESULT pendingError_ = S_OK;
};

// Render stream over an ActivatedEndpoint. writeFrames() writes at most
// (bufferFrameCount - padding) frames and returns the count written; the
// caller loops on the remainder with an interruptible wait.
class RenderStream {
public:
    RenderStream() = default;
    RenderStream(const RenderStream &) = delete;
    RenderStream &operator=(const RenderStream &) = delete;

    void open(const std::string &selectedId, const std::atomic<bool> *stop,
              std::uint32_t requestedBufferFrames) {
        stop_ = stop;
        endpoint_.open(eRender, selectedId, "render");
        HRESULT hr = endpoint_.client->GetService(__uuidof(IAudioRenderClient),
                                                  reinterpret_cast<void **>(render_.getAddressOf()));
        if (FAILED(hr))
            throw WasapiError(std::string("IAudioRenderClient unavailable: ") +
                              formatPureHResult(hr), hr);
        UINT32 bufferFrames = 0;
        hr = endpoint_.client->GetBufferSize(&bufferFrames);
        if (FAILED(hr) || bufferFrames == 0)
            throw WasapiError("GetBufferSize (render) failed: " + formatPureHResult(hr));
        bufferFrameCount_ = bufferFrames;
        // Prime the buffer with silence so render starts cleanly instead of
        // playing uninitialised memory; bounded by the same padding rules.
        primeSilence();
        hr = endpoint_.client->Start();
        if (FAILED(hr))
            throw WasapiError(std::string("Render start failed: ") + formatPureHResult(hr), hr);
        started_ = true;
        if (endpoint_.eventDriven) {
            readyEvent_.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
            if (readyEvent_)
                pollThread_ = std::thread([this] { pollLoop(); });
        }
        (void)requestedBufferFrames;  // shared mode negotiates; see initializeClient
    }

    const DecodedFormat &format() const { return endpoint_.format; }
    bool eventDriven() const { return endpoint_.eventDriven; }
    bool client3Used() const { return endpoint_.client3Used(); }
    double enginePeriodMs() const { return endpoint_.enginePeriodMs(); }
    double defaultPeriodMs() const { return endpoint_.defaultPeriodMs(); }
    const detail::PeriodInfo &periods() const { return endpoint_.periods; }
    bool clockSample(std::uint64_t &pos, std::uint64_t &qpc) { return endpoint_.clockSample(pos, qpc); }
    std::uint64_t clockFrequency() const { return endpoint_.clockFrequency; }
    // Sticky: set once any call reports AUDCLNT_E_DEVICE_INVALIDATED.
    bool deviceInvalidated() const { return deviceInvalidated_; }

    // Frames currently queued in the device buffer (occupancy), i.e. the
    // padding reported by GetCurrentPadding. On error returns 0.
    std::uint32_t queuedFrames() {
        if (!endpoint_.client) return 0;
        UINT32 padding = 0;
        if (FAILED(endpoint_.client->GetCurrentPadding(&padding))) return 0;
        return padding;
    }

    std::uint32_t bufferFrameCount() const { return bufferFrameCount_; }

    // Bytes backing the whole device buffer (for the backlog metric).
    std::int64_t bufferBytes() const {
        return std::int64_t(bufferFrameCount_) * endpoint_.format.blockAlign;
    }

    // Writes up to min(frameCount, freeFrames) mono frames encoded into the
    // mix format. Returns the frames written, or -1 with `error` set on
    // failure. Never writes past the buffer.
    long writeFrames(const float *mono, std::size_t frameCount, std::string &error) {
        if (!render_ || !endpoint_.client) { error = "render stream not open"; return -1; }
        UINT32 padding = 0;
        HRESULT hr = endpoint_.client->GetCurrentPadding(&padding);
        if (FAILED(hr)) {
            if (hr == kDeviceInvalidated) deviceInvalidated_ = true;
            error = "GetCurrentPadding (render) failed: " + formatPureHResult(hr);
            return -1;
        }
        const std::uint32_t freeFrames =
            padding <= bufferFrameCount_ ? bufferFrameCount_ - padding : 0;
        const std::size_t toWrite = frameCount < freeFrames ? frameCount : freeFrames;
        if (toWrite == 0) return 0;
        BYTE *data = nullptr;
        hr = render_->GetBuffer(std::uint32_t(toWrite), &data);
        if (FAILED(hr) || !data) {
            if (hr == kDeviceInvalidated) deviceInvalidated_ = true;
            error = "GetBuffer (render) failed: " + formatPureHResult(hr);
            return -1;
        }
        encodeMono(endpoint_.format, mono, toWrite, data);
        hr = render_->ReleaseBuffer(std::uint32_t(toWrite), 0);
        if (FAILED(hr)) {
            if (hr == kDeviceInvalidated) deviceInvalidated_ = true;
            error = "ReleaseBuffer (render) failed: " + formatPureHResult(hr);
            return -1;
        }
        return long(toWrite);
    }

    // Interruptible bounded close (mirrors CaptureStream::close).
    void close() noexcept {
        stopPoll_.store(true);
        if (endpoint_.event.get()) SetEvent(endpoint_.event.get());
        if (pollThread_.joinable()) pollThread_.join();
        if (started_ && endpoint_.client) endpoint_.client->Stop();
        started_ = false;
    }

    ~RenderStream() { close(); }

private:
    void primeSilence() {
        // Fill the shared-mode buffer with digital silence before Start so
        // the first output is clean. Bounded: at most bufferFrameCount
        // frames, one GetBuffer/ReleaseBuffer pair.
        if (!render_) return;
        BYTE *data = nullptr;
        if (FAILED(render_->GetBuffer(bufferFrameCount_, &data)) || !data) return;
        std::memset(data, 0, std::size_t(bufferFrameCount_) * endpoint_.format.blockAlign);
        render_->ReleaseBuffer(bufferFrameCount_, 0);
    }

    void pollLoop() {
        // Event mode keeps a lightweight waker: it waits on the client
        // event and signals the private ready event the consumer loops on.
        // The buffer itself is shared-mode negotiated, so the consumer
        // polls GetCurrentPadding regardless; this thread simply keeps the
        // event-driven signalling honest and interruptible.
        while (!stopPoll_.load()) {
            const DWORD r = WaitForSingleObject(endpoint_.event.get(), 2);
            if (r == WAIT_OBJECT_0) {
                if (readyEvent_) SetEvent(readyEvent_.get());
            } else if (r == WAIT_TIMEOUT) {
                // 2 ms slice keeps stop prompt; consumer re-checks padding.
            } else {
                break;
            }
        }
    }

    ActivatedEndpoint endpoint_;
    ComPtr<IAudioRenderClient> render_;
    EventHandle readyEvent_;
    std::thread pollThread_;
    std::atomic<bool> stopPoll_{false};
    const std::atomic<bool> *stop_ = nullptr;
    bool started_ = false;
    bool deviceInvalidated_ = false;
    std::uint32_t bufferFrameCount_ = 0;
};

// Endpoint activation used by the live loop: opens `selectedId` for `flow`
// with the same semantics as detail::activateEndpoint (empty = default,
// named = exact match, else WasapiError). Exposed for the backlog/presence
// paths and the WASAPI test's activation harness.
inline ComPtr<IMMDevice> activateSelectedEndpoint(EDataFlow flow, const std::string &selectedId,
                                                  const char *flowName,
                                                  ScopedComInitializer &com) {
    com.initialize();
    if (!com.usable())
        throw WasapiError(std::string("COM not initialized for ") + flowName +
                          ": " + formatPureHResult(com.result()));
    ComPtr<IMMDeviceEnumerator> enumerator;
    const HRESULT hr = createEnumerator(enumerator);
    if (FAILED(hr))
        throw WasapiError(std::string("MMDeviceEnumerator unavailable for ") + flowName +
                          ": " + formatPureHResult(hr));
    return detail::activateEndpoint(enumerator.get(), flow, selectedId, flowName);
}

}  // namespace voracle::wasapi

#endif  // _WIN32
