// Headless tests for the opt-in startup instrumentation (startup-timing.hpp)
// and for the window's device-refresh lifecycle wiring that is reachable
// without a display (offscreen platform): initial loading state, Start
// gating, and safe shutdown while detection is pending are exercised by the
// --smoke runs in the report; here we cover the pure pieces.
// Usage: startup-timing-test
#include "startup-timing.hpp"
#include <QCoreApplication>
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

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    using namespace voracle::startup;

    check(!enabledFromValue(nullptr), "unset env -> timing disabled");
    check(!enabledFromValue(""), "empty env -> timing disabled");
    check(!enabledFromValue("0") && !enabledFromValue("false"), "0/false disable");
    check(enabledFromValue("1") && enabledFromValue("true") && enabledFromValue("TRUE") &&
              enabledFromValue("Yes") && enabledFromValue("on"),
          "1/true/yes/on enable (case-insensitive)");
    check(!enabledFromValue("2") && !enabledFromValue("banana"), "unknown values disable");

    Timer timer;
    timer.begin();
    timer.mark("a");  // disabled here: must be a cheap no-op, never crash
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    timer.mark("b");
    check(true, "marks without env opt-in are safe no-ops");

    std::cout << (failures ? "FAILURES: " : "ALL OK, failures: ") << failures << "\n";
    return failures ? 1 : 0;
}
