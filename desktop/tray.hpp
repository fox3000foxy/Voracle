#pragma once
// Close-to-tray lifecycle policy for the desktop window (see main.cpp).
//
// Closing the window hides it to the system tray (capture keeps running)
// only when a tray icon is actually available and the user is not
// quitting for real. In every other case the close is honoured normally,
// so the app can never trap itself as an invisible process with no way
// back when there is no tray host. Pure logic, covered by tray-test.cpp.
namespace voracle::tray {

enum class CloseAction { HideToTray, Close };

inline CloseAction closeAction(bool trayAvailable, bool quitting) {
    return trayAvailable && !quitting ? CloseAction::HideToTray
                                      : CloseAction::Close;
}

}  // namespace voracle::tray
