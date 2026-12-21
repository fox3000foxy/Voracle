#pragma once
// Windows native audio-endpoint enumeration via MMDevice (IMMDeviceEnumerator)
// plus IMMNotificationClient hotplug delivery.
//
// Why native: enumerating through QMediaDevices loads Qt's multimedia backend
// and, on the affected machine, costs seconds (mostly in audioInputs(): Qt
// activates an IAudioClient and probes formats for every device). The raw
// MMDevice calls take milliseconds. Capture/playback are native WASAPI too
// now (platform/windows/windows-wasapi.hpp); this header provides *enumeration*,
// *presence checks* and the RAII COM helpers they share, whose results are
// byte-compatible with what Qt reports (the optional Qt cross-check licence
// below):
//
//   - Qt's Windows backend is QWindowsAudioDevices (Qt 6.8,
//     src/multimedia/windows/qwindowsaudiodevices.cpp). For each ACTIVE
//     endpoint it stores id = QString::fromWCharArray(IMMDevice::GetId())
//     converted with .toUtf8(), label = PKEY_Device_FriendlyName, and marks
//     the endpoint returned by GetDefaultAudioEndpoint(flow, eMultimedia) as
//     default. QMediaDevices::defaultAudioInput() returns the isDefault
//     entry, otherwise the first entry. wideToUtf8Id()/wideToLabel()/
//     effectiveDefaultId() below reproduce exactly that. The ids are the
//     MMDevice endpoint ids the WASAPI streams activate directly; the
//     windows-mmdevice-test --qt-crosscheck mode (optional, not linked into
//     production) verifies they still byte-match QAudioDevice::id() under
//     Qt's default ("windows") backend.
//
// Everything COM-related is under #ifdef _WIN32; the pure helpers above it
// compile and are unit-tested on every platform. All COM objects are RAII
// (ComPtr / CoTaskMemGuard / PropVariantGuard / ScopedComInitializer) and
// every HRESULT is checked: a failed call drops that endpoint (or call) with
// a qWarning, never a guessed substitute -- callers must not silently fall
// back to a different device.
#if defined(VORACLE_FLTK_NO_QT)
// FLTK Windows build (no Qt): minimal stand-ins, see qt-compat.hpp. The Qt
// desktop build never defines this and keeps the real Qt types above.
#include "qt-compat.hpp"
#else
#include <QByteArray>
#include <QDebug>
#include <QList>
#include <QMetaObject>
#include <QPointer>
#include <QString>
#endif

#include <atomic>
#include <functional>
#include <string>
#include <thread>
#include <utility>

namespace voracle::devices::win {

// --- Pure helpers (no COM; tested on all platforms) --------------------------

// Endpoint id exactly as Qt stores it (see header comment): the wide
// MMDevice id string converted to UTF-8 bytes.
inline QByteArray wideToUtf8Id(const wchar_t *text) {
    return text ? QString::fromWCharArray(text).toUtf8() : QByteArray{};
}

inline QString wideToLabel(const wchar_t *text) {
    return text ? QString::fromWCharArray(text) : QString{};
}

// "0x80070005"-style rendering for HRESULT diagnostics in qWarning().
inline std::string formatHResult(long hr) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "0x%08lX",
                  static_cast<unsigned long>(static_cast<unsigned int>(hr)));
    return buf;
}

struct NativeEndpoint {
    QByteArray id;   // MMDevice endpoint id, UTF-8 (== QAudioDevice::id())
    QString label;   // PKEY_Device_FriendlyName (== QAudioDevice::description())
};

// Effective default id with Qt semantics: the system default (eMultimedia
// role) when it is among the enumerated endpoints, otherwise the first
// endpoint, otherwise empty.
inline QByteArray effectiveDefaultId(const QList<NativeEndpoint> &endpoints,
                                     const QByteArray &systemDefaultId) {
    if (!systemDefaultId.isEmpty())
        for (const auto &endpoint : endpoints)
            if (endpoint.id == systemDefaultId) return systemDefaultId;
    return endpoints.isEmpty() ? QByteArray{} : endpoints.first().id;
}

// Presence by id, with the friendly-name-as-id fallback live.hpp has always
// accepted on Windows. An empty query never matches here: callers treat an
// empty selection as "system default", which is always present.
inline bool endpointPresent(const QList<NativeEndpoint> &endpoints, const QString &idOrLabel) {
    if (idOrLabel.isEmpty()) return false;
    const QByteArray idBytes = idOrLabel.toUtf8();
    for (const auto &endpoint : endpoints)
        if (endpoint.id == idBytes || endpoint.label == idOrLabel) return true;
    return false;
}

struct NativeEnumeration {
    QList<NativeEndpoint> inputs;
    QList<NativeEndpoint> outputs;
    QByteArray defaultInput;   // effective default (see effectiveDefaultId)
    QByteArray defaultOutput;
};

}  // namespace voracle::devices::win

// The Win32 headers must be included at global scope (never inside a
// namespace); the COM helpers below reopen this namespace.
#ifdef _WIN32
#ifndef NOMINMAX
#define VORACLE_WIN_DEFINE_NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define VORACLE_WIN_DEFINE_LEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <wtypes.h>
#include <propkeydef.h>
#include <propkey.h>
#include <functiondiscoverykeys_devpkey.h>
#include <mmdeviceapi.h>
#include <objbase.h>
#include <propvarutil.h>
#ifdef VORACLE_WIN_DEFINE_NOMINMAX
#undef NOMINMAX
#undef VORACLE_WIN_DEFINE_NOMINMAX
#endif
#ifdef VORACLE_WIN_DEFINE_LEAN
#undef WIN32_LEAN_AND_MEAN
#undef VORACLE_WIN_DEFINE_LEAN
#endif

namespace voracle::devices::win {

// Minimal owning COM pointer (Release on reset/destruction). No AddRef-ing
// copy semantics: ownership moves explicitly, which keeps the notification
// client's lifetime easy to reason about.
template <class T>
class ComPtr {
public:
    ComPtr() = default;
    ~ComPtr() { reset(); }
    ComPtr(const ComPtr &) = delete;
    ComPtr &operator=(const ComPtr &) = delete;
    ComPtr(ComPtr &&other) noexcept : ptr_(other.ptr_) { other.ptr_ = nullptr; }
    ComPtr &operator=(ComPtr &&other) noexcept {
        if (this != &other) {
            reset();
            ptr_ = other.ptr_;
            other.ptr_ = nullptr;
        }
        return *this;
    }
    T *get() const { return ptr_; }
    T *operator->() const { return ptr_; }
    explicit operator bool() const { return ptr_ != nullptr; }
    // For CoCreateInstance-style out-params; the pointer must be empty.
    T **getAddressOf() {
        reset();
        return &ptr_;
    }
    // Adopts a reference the caller already owns (no AddRef).
    void reset(T *ptr = nullptr) {
        if (ptr_) ptr_->Release();
        ptr_ = ptr;
    }

private:
    T *ptr_ = nullptr;
};

namespace detail {
// CoTaskMemFree release for GetId() strings (CoTaskMemFree, never delete[]).
struct CoTaskMemWChar {
    wchar_t *ptr = nullptr;
    ~CoTaskMemWChar() { if (ptr) CoTaskMemFree(ptr); }
    CoTaskMemWChar(const CoTaskMemWChar &) = delete;
    CoTaskMemWChar &operator=(const CoTaskMemWChar &) = delete;
    CoTaskMemWChar() = default;
};
// PropVariantClear for GetValue() results.
struct PropVariant {
    PROPVARIANT value;
    PropVariant() { PropVariantInit(&value); }
    ~PropVariant() { PropVariantClear(&value); }
    PropVariant(const PropVariant &) = delete;
    PropVariant &operator=(const PropVariant &) = delete;
};
}  // namespace detail

// Balanced CoInitializeEx(COINIT_MULTITHREADED) for the calling thread.
// S_OK/S_FALSE both own one CoUninitialize; RPC_E_CHANGED_MODE means the
// thread already runs another apartment, which is equally usable for MTA
// objects (usable() reports that). shutdown() only uninitializes on the
// thread that initialized, so a late destructor running on a different
// thread cannot corrupt that thread's apartment count.
class ScopedComInitializer {
public:
    bool initialize() {
        if (initialized_) return ok_;
        hr_ = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        ok_ = SUCCEEDED(hr_);
        uninitPending_ = ok_;
        initThread_ = std::this_thread::get_id();
        initialized_ = true;
        return ok_;
    }
    bool usable() const { return ok_ || hr_ == RPC_E_CHANGED_MODE; }
    void shutdown() {
        if (!uninitPending_) return;
        if (std::this_thread::get_id() != initThread_) return;
        CoUninitialize();
        uninitPending_ = false;
    }
    ~ScopedComInitializer() { shutdown(); }
    ScopedComInitializer(const ScopedComInitializer &) = delete;
    ScopedComInitializer &operator=(const ScopedComInitializer &) = delete;
    ScopedComInitializer() = default;
    long result() const { return static_cast<long>(hr_); }

private:
    HRESULT hr_ = S_OK;
    bool ok_ = false;
    bool initialized_ = false;
    bool uninitPending_ = false;
    std::thread::id initThread_{};
};

// IMMNotificationClient -> queued GUI-thread delivery.
//
// COM invokes these callbacks on RPC threads. The callback must not touch
// widgets or the RefreshController (GUI-thread state), so deliver() posts
// the change functor to the target QObject (the window, whose affinity is
// the GUI thread) with Qt::QueuedConnection and a QPointer guard: if the
// window is gone by delivery time the functor is dropped. The callback
// object itself is never captured by the posted functor (the change functor
// is copied in), and COM holds a strong reference while any callback is in
// flight, so the object can only be destroyed (setEnabled(false) in the
// destructor) when no callback is running. Teardown order is: setEnabled
// (false), UnregisterEndpointNotificationCallback, release references,
// CoUninitialize -- unregister strictly before CoUninitialize (QTBUG-120198).
class MMDeviceNotificationClient final : public IMMNotificationClient {
public:
    MMDeviceNotificationClient(QPointer<QObject> target, std::function<void()> onChanged)
        : target_(std::move(target)), onChanged_(std::move(onChanged)) {}

    void setEnabled(bool enabled) { enabled_.store(enabled); }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override {
        if (!out) return E_POINTER;
        if (iid == IID_IUnknown || iid == __uuidof(IMMNotificationClient)) {
            *out = static_cast<IMMNotificationClient *>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(refCount_.fetch_add(1) + 1);
    }
    ULONG STDMETHODCALLTYPE Release() override {
        const long remaining = refCount_.fetch_sub(1) - 1;
        if (remaining == 0) delete this;
        return static_cast<ULONG>(remaining);
    }

    // Default-device changes matter only for the eMultimedia role, matching
    // both the defaults we expose and Qt's own client.
    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role,
                                                     LPCWSTR) override {
        if (role == eMultimedia && (flow == eCapture || flow == eRender)) deliver();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override {
        deliver();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override {
        deliver();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override {
        deliver();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override {
        return S_OK;
    }

private:
    ~MMDeviceNotificationClient() { enabled_.store(false); }

    void deliver() {
        if (!enabled_.load()) return;
        QObject *target = target_.data();
        if (!target || !onChanged_) return;
        const QPointer<QObject> guard = target_;
        std::function<void()> changed = onChanged_;
        QMetaObject::invokeMethod(
            target, [guard, changed] { if (guard) changed(); }, Qt::QueuedConnection);
    }

    std::atomic<long> refCount_{1};
    std::atomic<bool> enabled_{true};
    QPointer<QObject> target_;
    std::function<void()> onChanged_;
};

inline HRESULT createEnumerator(ComPtr<IMMDeviceEnumerator> &out) {
    out.reset();
    return CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                            __uuidof(IMMDeviceEnumerator),
                            reinterpret_cast<void **>(out.getAddressOf()));
}

namespace detail {
inline QList<NativeEndpoint> enumerateFlow(IMMDeviceEnumerator *enumerator, EDataFlow flow,
                                           const std::atomic<bool> *cancel, const char *flowName) {
    QList<NativeEndpoint> endpoints;
    ComPtr<IMMDeviceCollection> collection;
    HRESULT hr = enumerator->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE,
                                                collection.getAddressOf());
    if (FAILED(hr)) {
        qWarning() << "Voracle: EnumAudioEndpoints(" << flowName
                   << ") failed:" << formatHResult(hr);
        return endpoints;
    }
    UINT count = 0;
    hr = collection->GetCount(&count);
    if (FAILED(hr)) {
        qWarning() << "Voracle: IMMDeviceCollection::GetCount(" << flowName
                   << ") failed:" << formatHResult(hr);
        return endpoints;
    }
    for (UINT i = 0; i < count; ++i) {
        if (cancel && cancel->load()) break;
        ComPtr<IMMDevice> device;
        hr = collection->Item(i, device.getAddressOf());
        if (FAILED(hr)) {
            qWarning() << "Voracle: IMMDeviceCollection::Item(" << flowName << i
                       << ") failed:" << formatHResult(hr);
            continue;
        }
        detail::CoTaskMemWChar idText;
        hr = device->GetId(&idText.ptr);
        if (FAILED(hr) || !idText.ptr) {
            qWarning() << "Voracle: IMMDevice::GetId(" << flowName << i
                       << ") failed:" << formatHResult(hr);
            continue;  // an endpoint without an id cannot be opened by Qt either
        }
        ComPtr<IPropertyStore> store;
        hr = device->OpenPropertyStore(STGM_READ, store.getAddressOf());
        if (FAILED(hr)) {
            qWarning() << "Voracle: OpenPropertyStore(" << flowName << i
                       << ") failed:" << formatHResult(hr);
            continue;  // Qt skips endpoints whose friendly name is unreadable too
        }
        detail::PropVariant name;
        hr = store->GetValue(PKEY_Device_FriendlyName, &name.value);
        if (FAILED(hr) || name.value.vt != VT_LPWSTR || !name.value.pwszVal) {
            qWarning() << "Voracle: PKEY_Device_FriendlyName(" << flowName << i
                       << ") failed:" << formatHResult(hr);
            continue;
        }
        endpoints.append({wideToUtf8Id(idText.ptr), wideToLabel(name.value.pwszVal)});
    }
    return endpoints;
}

inline QByteArray defaultEndpointId(IMMDeviceEnumerator *enumerator, EDataFlow flow,
                                    const char *flowName) {
    ComPtr<IMMDevice> device;
    const HRESULT hr = enumerator->GetDefaultAudioEndpoint(flow, eMultimedia,
                                                           device.getAddressOf());
    if (FAILED(hr)) {
        qWarning() << "Voracle: GetDefaultAudioEndpoint(" << flowName
                   << ") failed:" << formatHResult(hr);
        return {};
    }
    detail::CoTaskMemWChar idText;
    const HRESULT idHr = device->GetId(&idText.ptr);
    if (FAILED(idHr) || !idText.ptr) {
        qWarning() << "Voracle: default IMMDevice::GetId(" << flowName
                   << ") failed:" << formatHResult(idHr);
        return {};
    }
    return wideToUtf8Id(idText.ptr);
}
}  // namespace detail

// Full native enumeration. Blocking (but fast: pure MMDevice calls, no
// format probing); call on a worker thread. Initializes COM for the calling
// thread if needed (balanced by the local ScopedComInitializer), so it is
// safe both from the device worker (already initialized by the executor)
// and from the audio worker's presence checks. Any failed call yields an
// empty list/default for that flow -- never a substituted device.
inline NativeEnumeration enumerateEndpoints(const std::atomic<bool> *cancel = nullptr) {
    NativeEnumeration result;
    ScopedComInitializer com;
    com.initialize();
    if (!com.usable()) {
        qWarning() << "Voracle: CoInitializeEx failed for MMDevice enumeration:"
                   << formatHResult(com.result());
        return result;
    }
    ComPtr<IMMDeviceEnumerator> enumerator;
    const HRESULT hr = createEnumerator(enumerator);
    if (FAILED(hr)) {
        qWarning() << "Voracle: CoCreateInstance(MMDeviceEnumerator) failed:"
                   << formatHResult(hr);
        return result;
    }
    result.inputs = detail::enumerateFlow(enumerator.get(), eCapture, cancel, "capture");
    if (!cancel || !cancel->load())
        result.defaultInput =
            effectiveDefaultId(result.inputs,
                               detail::defaultEndpointId(enumerator.get(), eCapture, "capture"));
    if (!cancel || !cancel->load()) {
        result.outputs = detail::enumerateFlow(enumerator.get(), eRender, cancel, "render");
        result.defaultOutput =
            effectiveDefaultId(result.outputs,
                               detail::defaultEndpointId(enumerator.get(), eRender, "render"));
    }
    return result;
}

}  // namespace voracle::devices::win

#endif  // _WIN32
