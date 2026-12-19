// Headless tests for the close-to-tray lifecycle policy (tray.hpp).
// The real QSystemTrayIcon availability depends on the desktop host
// (absent under the offscreen/headless platform, where the window must
// close normally), so this covers the decision the window acts on:
// hide to tray only with a tray present and no explicit quit underway.
// Usage: tray-test
#include "tray.hpp"
#include <QCoreApplication>
#include <iostream>

static int failures = 0;
static void check(bool cond, const char *what) {
    if (!cond) {
        std::cerr << "FAIL: " << what << "\n";
        ++failures;
    } else {
        std::cout << "ok: " << what << "\n";
    }
}

using voracle::tray::CloseAction;
using voracle::tray::closeAction;

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    check(closeAction(true, false) == CloseAction::HideToTray,
          "close with tray and no quit -> hide to tray (audio keeps running)");
    check(closeAction(true, true) == CloseAction::Close,
          "explicit quit with tray -> close for real");
    check(closeAction(false, false) == CloseAction::Close,
          "close without tray -> close normally, never trap invisible");
    check(closeAction(false, true) == CloseAction::Close,
          "quit without tray -> close normally");
    std::cout << (failures ? "FAILURES: " : "ALL OK, failures: ") << failures << "\n";
    return failures ? 1 : 0;
}
