#pragma once
// Native system tray for the FLTK frontend (2.6.0 phase 2).
//
// Linux: StatusNotifierItem (SNI) over D-Bus — the modern tray protocol
// used by GNOME (via AppIndicator), KDE and XFCE — with the legacy
// XEmbed fallback unavailable (FLTK 1.4 ships no tray support at all, so
// SNI is the implementation, not an option). Windows: Shell_NotifyIcon
// (documented in tray.cpp; the POSIX build here is Linux-first and the
// Windows path is implemented behind the same interface).
//
// The close-to-tray policy itself is the GUI-independent logic in
// apps/desktop/tray.hpp (voracle::tray::closeAction), reused verbatim.
#include <functional>
#include <string>

namespace voracle::fltk {

class TrayIcon {
public:
    TrayIcon() = default;
    ~TrayIcon();
    TrayIcon(const TrayIcon &) = delete;
    TrayIcon &operator=(const TrayIcon &) = delete;

    // Acquire the tray bus name and register the item. Returns false when
    // no StatusNotifierWatcher is available (caller then treats the tray
    // as unavailable and closing quits normally — never traps).
    bool show(const std::string &title, const std::string &iconPath,
              std::function<void()> onActivate, std::function<void()> onQuit);
    void hide();
    bool visible() const { return visible_; }
    // Pump pending D-Bus tray messages (called from an FLTK timeout;
    // non-blocking, no wakeups when idle beyond the 250 ms poll).
    void pump();
    // True exactly once after the tray was activated (click). Consumed
    // on the GUI thread by the poll timer; the D-Bus filter itself never
    // touches widgets. Always false on platforms without a tray.
    bool takePendingActivation();

private:
    struct Impl;
    Impl *impl_ = nullptr;
    bool visible_ = false;
};

}  // namespace voracle::fltk
