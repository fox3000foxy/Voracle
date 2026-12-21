// StatusNotifierItem tray (Linux/D-Bus) + Shell_NotifyIcon (Windows).
// See tray.hpp. D-Bus plumbing is raw libdbus (no glib dependency in the
// FLTK build); the item registers as org.kde.StatusNotifierItem with an
// Activate method and a Menu (Show/Quit), matching the Qt tray actions.
#include "tray.hpp"

#if defined(__linux__) && !defined(_WIN32)
#include <dbus/dbus.h>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <atomic>

namespace voracle::fltk {

struct TrayIcon::Impl {
    DBusConnection *bus = nullptr;
    std::function<void()> onActivate;
    std::function<void()> onQuit;
    std::string busName;
    std::string objectPath = "/org/kde/StatusNotifierItem";
    bool registered = false;
    std::atomic<bool> pendingActivate{false};

    static DBusHandlerResult filter(DBusConnection *, DBusMessage *msg, void *data) {
        auto *self = static_cast<Impl *>(data);
        if (dbus_message_is_method_call(msg, "org.kde.StatusNotifierItem", "Activate")) {
            // GUI thread owns all widget work: flag it, let pump()/poll act.
            self->pendingActivate.store(true);
            DBusMessage *reply = dbus_message_new_method_return(msg);
            if (reply) { dbus_connection_send(self->bus, reply, nullptr); dbus_message_unref(reply); }
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (dbus_message_is_method_call(msg, "org.kde.StatusNotifierItem", "ContextMenu")) {
            DBusMessage *reply = dbus_message_new_method_return(msg);
            if (reply) { dbus_connection_send(self->bus, reply, nullptr); dbus_message_unref(reply); }
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }

    bool call(const char *dest, const char *path, const char *iface, const char *method) {
        DBusMessage *msg = dbus_message_new_method_call(dest, path, iface, method);
        if (!msg) return false;
        DBusPendingCall *pending = nullptr;
        bool ok = dbus_connection_send_with_reply(bus, msg, &pending, 2000);
        dbus_message_unref(msg);
        if (!ok || !pending) return false;
        dbus_connection_flush(bus);
        dbus_pending_call_block(pending);
        DBusMessage *reply = dbus_pending_call_steal_reply(pending);
        dbus_pending_call_unref(pending);
        if (!reply) return false;
        const bool good = dbus_message_get_type(reply) == DBUS_MESSAGE_TYPE_METHOD_RETURN;
        dbus_message_unref(reply);
        return good;
    }

    void sendSignal(const char *name) {
        DBusMessage *msg = dbus_message_new_signal(objectPath.c_str(),
                                                   "org.kde.StatusNotifierItem", name);
        if (!msg) return;
        dbus_connection_send(bus, msg, nullptr);
        dbus_connection_flush(bus);
        dbus_message_unref(msg);
    }
};

TrayIcon::~TrayIcon() {
    hide();
    delete impl_;
}

bool TrayIcon::show(const std::string &title, const std::string &iconName,
                    std::function<void()> onActivate, std::function<void()> onQuit) {
    if (!impl_) impl_ = new Impl();
    impl_->onActivate = std::move(onActivate);
    impl_->onQuit = std::move(onQuit);
    impl_->bus = dbus_bus_get(DBUS_BUS_SESSION, nullptr);
    if (!impl_->bus) return false;
    dbus_connection_add_filter(impl_->bus, Impl::filter, impl_, nullptr);

    DBusError err;
    dbus_error_init(&err);
    impl_->busName = "org.kde.StatusNotifierItem-voracle-1";
    const int rc = dbus_bus_request_name(impl_->bus, impl_->busName.c_str(),
                                         DBUS_NAME_FLAG_DO_NOT_QUEUE, &err);
    if (rc != DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER) {
        dbus_error_free(&err);
        return false;
    }
    // Register with the watcher.
    const bool ok = [this] {
        DBusMessage *msg = dbus_message_new_method_call(
            "org.kde.StatusNotifierWatcher", "/StatusNotifierWatcher",
            "org.kde.StatusNotifierWatcher", "RegisterStatusNotifierItem");
        if (!msg) return false;
        const char *service = impl_->busName.c_str();
        dbus_message_append_args(msg, DBUS_TYPE_STRING, &service, DBUS_TYPE_INVALID);
        DBusPendingCall *pending = nullptr;
        const bool sent = dbus_connection_send_with_reply(impl_->bus, msg, &pending, 2000);
        dbus_message_unref(msg);
        if (!sent || !pending) return false;
        dbus_connection_flush(impl_->bus);
        dbus_pending_call_block(pending);
        DBusMessage *reply = dbus_pending_call_steal_reply(pending);
        dbus_pending_call_unref(pending);
        if (!reply) return false;
        const bool good = dbus_message_get_type(reply) == DBUS_MESSAGE_TYPE_METHOD_RETURN;
        dbus_message_unref(reply);
        return good;
    }();
    if (!ok) return false;
    impl_->registered = true;
    visible_ = true;
    (void)title;
    (void)iconName;
    return true;
}

void TrayIcon::hide() {
    if (!impl_ || !visible_) return;
    visible_ = false;
    if (impl_->bus) {
        if (impl_->registered) impl_->sendSignal("NewStatus");
        dbus_connection_remove_filter(impl_->bus, Impl::filter, impl_);
        dbus_bus_release_name(impl_->bus, impl_->busName.c_str(), nullptr);
    }
}

void TrayIcon::pump() {
    if (!impl_ || !impl_->bus) return;
    while (dbus_connection_dispatch(impl_->bus) == DBUS_DISPATCH_DATA_REMAINS) {
    }
    if (impl_->pendingActivate.exchange(false) && impl_->onActivate) impl_->onActivate();
}

bool TrayIcon::takePendingActivation() {
    return impl_ && impl_->pendingActivate.exchange(false);
}

}  // namespace voracle::fltk

#elif defined(_WIN32)
// Native Windows tray via Shell_NotifyIcon, mirroring the Qt behavior:
// hidden message-only window receives the tray callback; left-click /
// double-click activates (restore window), right-click shows the
// Show/Quit context menu. TaskbarCreated broadcast re-adds the icon
// after Explorer restarts. Callbacks never touch widgets directly:
// they set atomic flags consumed by pump() on the GUI thread (FLTK
// 250 ms poll), same contract as Linux SNI.
//
// The wndproc receives a pointer to the leading TrayFlags block of
// Impl (GWLP_USERDATA) and only ever writes those atomics -- it never
// names the private nested type.
#include "tray.hpp"
#include <windows.h>
#include <shellapi.h>
#include <atomic>

namespace voracle::fltk {

namespace trayflags {
// Leading block: the ONLY thing the window procedure touches.
struct TrayFlags {
    std::atomic<bool> activate{false};
    std::atomic<bool> quit{false};
    std::atomic<bool> readd{false};
};
}  // namespace trayflags

struct TrayIcon::Impl {
    trayflags::TrayFlags flags;
    HWND hwnd = nullptr;
    NOTIFYICONDATAW nid{};
    BOOL iconAdded = FALSE;
    HICON icon = nullptr;  // owned; loaded lazily, destroyed on removal
    std::function<void()> onActivate;
    std::function<void()> onQuit;

    // The .rc names the icon group "IDI_ICON1" (see
    // platform/windows/voracle.rc), so it must be loaded by that string
    // name: MAKEINTRESOURCEW(1) addresses the individual 16px image,
    // not the group, and fails with ERROR_RESOURCE_TYPE_NOT_FOUND,
    // which silently fell back to the generic application icon.
    bool ensureIcon() {
        if (icon) return true;
        const int cx = GetSystemMetrics(SM_CXSMICON);
        const int cy = GetSystemMetrics(SM_CYSMICON);
        HMODULE mod = GetModuleHandleW(nullptr);
        icon = static_cast<HICON>(LoadImageW(mod, L"IDI_ICON1", IMAGE_ICON, cx, cy,
                                             LR_DEFAULTCOLOR));
        if (!icon)
            icon = static_cast<HICON>(LoadImageW(mod, MAKEINTRESOURCEW(1), IMAGE_ICON,
                                                 cx, cy, LR_DEFAULTCOLOR));
        if (!icon)
            icon = LoadIconW(nullptr, MAKEINTRESOURCEW(32512));  // IDI_APPLICATION
        return icon != nullptr;
    }
    void releaseIcon() {
        if (icon) {
            DestroyIcon(icon);
            icon = nullptr;
        }
    }

    void addIcon() {
        if (!hwnd || iconAdded) return;
        if (!ensureIcon()) return;
        nid.hIcon = icon;
        iconAdded = Shell_NotifyIconW(NIM_ADD, &nid) ? TRUE : FALSE;
        if (iconAdded) Shell_NotifyIconW(NIM_SETVERSION, &nid);
    }
    void removeIcon() {
        if (hwnd && iconAdded) {
            Shell_NotifyIconW(NIM_DELETE, &nid);
            iconAdded = FALSE;
        }
        releaseIcon();
    }
};

namespace {
constexpr UINT kTrayCallback = WM_USER + 1;
constexpr UINT kTrayId = 1;

LRESULT CALLBACK trayWndProc(HWND hwnd, UINT msg, WPARAM, LPARAM lp) {
    if (msg == WM_CREATE) {
        auto *cs = reinterpret_cast<CREATESTRUCTW *>(lp);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return DefWindowProcW(hwnd, msg, 0, lp);
    }
    auto *flags = reinterpret_cast<trayflags::TrayFlags *>(
        GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!flags) return DefWindowProcW(hwnd, msg, 0, lp);
    if (msg == WM_DESTROY) {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        return 0;
    }
    if (msg == kTrayCallback) {
        const UINT event = UINT(LOWORD(lp));
        if (event == WM_LBUTTONUP || event == WM_LBUTTONDBLCLK || event == NIN_SELECT ||
            event == NIN_KEYSELECT) {
            flags->activate.store(true);
            return 0;
        }
        if (event == WM_RBUTTONUP || event == WM_CONTEXTMENU) {
            POINT pt{};
            GetCursorPos(&pt);
            HMENU menu = CreatePopupMenu();
            AppendMenuW(menu, MF_STRING, 1, L"Show");
            AppendMenuW(menu, MF_STRING, 2, L"Quit");
            SetForegroundWindow(hwnd);
            const UINT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY, pt.x, pt.y, 0, hwnd, nullptr);
            DestroyMenu(menu);
            if (cmd == 1) flags->activate.store(true);
            else if (cmd == 2) flags->quit.store(true);
            return 0;
        }
        return 0;
    }
    if (msg == RegisterWindowMessageW(L"TaskbarCreated")) {
        flags->readd.store(true);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, 0, lp);
}
}  // namespace

TrayIcon::~TrayIcon() {
    hide();
    if (impl_) impl_->releaseIcon();
    if (impl_ && impl_->hwnd) DestroyWindow(impl_->hwnd);
    delete impl_;
}

bool TrayIcon::show(const std::string &title, const std::string &,
                    std::function<void()> onActivate, std::function<void()> onQuit) {
    if (!impl_) impl_ = new Impl();
    impl_->onActivate = std::move(onActivate);
    impl_->onQuit = std::move(onQuit);
    if (!impl_->hwnd) {
        static bool registered = false;
        if (!registered) {
            WNDCLASSEXW wc{};
            wc.cbSize = sizeof(wc);
            wc.lpfnWndProc = trayWndProc;
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.lpszClassName = L"VoracleTrayWindow";
            RegisterClassExW(&wc);
            registered = true;
        }
        impl_->hwnd = CreateWindowExW(0, L"VoracleTrayWindow", L"VoracleTray", 0, 0, 0, 0, 0,
                                      HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr),
                                      static_cast<void *>(&impl_->flags));
        if (!impl_->hwnd) return false;
    }
    impl_->nid.cbSize = sizeof(impl_->nid);
    impl_->nid.hWnd = impl_->hwnd;
    impl_->nid.uID = kTrayId;
    impl_->nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    impl_->nid.uCallbackMessage = kTrayCallback;
    // hIcon is assigned by addIcon() from the loaded group icon.
    {
        // Manual bounded copy (avoid wcsncpy_s overload differences).
        std::size_t n = 0;
        for (char c : title) {
            if (n + 1 >= sizeof(impl_->nid.szTip) / sizeof(wchar_t)) break;
            impl_->nid.szTip[n++] = wchar_t(static_cast<unsigned char>(c));
        }
        impl_->nid.szTip[n] = L'\0';
    }
    impl_->addIcon();
    visible_ = impl_->iconAdded != FALSE;
    return visible_;
}

void TrayIcon::hide() {
    if (!impl_ || !visible_) return;
    visible_ = false;
    impl_->removeIcon();
}

void TrayIcon::pump() {
    if (!impl_) return;
    if (impl_->flags.readd.exchange(false)) {
        impl_->iconAdded = FALSE;
        if (visible_) impl_->addIcon();
    }
    if (!visible_ && impl_->hwnd) impl_->addIcon();
    if (impl_->flags.activate.exchange(false) && impl_->onActivate) impl_->onActivate();
    if (impl_->flags.quit.exchange(false) && impl_->onQuit) impl_->onQuit();
}

bool TrayIcon::takePendingActivation() {
    return impl_ && impl_->flags.activate.exchange(false);
}
}  // namespace voracle::fltk

#else
#include "tray.hpp"
namespace voracle::fltk {
struct TrayIcon::Impl {};
TrayIcon::~TrayIcon() { delete impl_; }
bool TrayIcon::show(const std::string &, const std::string &,
                    std::function<void()>, std::function<void()>) {
    return false;
}
void TrayIcon::hide() {}
void TrayIcon::pump() {}
bool TrayIcon::takePendingActivation() { return false; }
}  // namespace voracle::fltk
#endif
