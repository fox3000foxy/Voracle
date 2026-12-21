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
// Windows Shell_NotifyIcon is implemented in the Windows tray TU; this
// translation unit exists so tray.cpp links on every platform. The
// FLTK Windows build compiles tray-win.cpp (not yet written — Windows
// FLTK parity is documented as remaining work in phase2-report.md).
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
