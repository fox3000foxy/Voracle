#pragma once
// Windows UI Automation bridge entry points (implementation:
// uia-win.cpp, compiled only on WIN32). No-ops elsewhere by not being
// linked; callers guard with #if defined(_WIN32).
#if defined(_WIN32)
class Fl_Window;
struct HWND__;

namespace voracle::uia {

// Subclasses the main window and answers WM_GETOBJECT with the UIA
// provider tree. Returns false (window untouched) on any setup failure.
bool install(Fl_Window *window, HWND__ *hwnd);

// Raises AutomationFocusChanged when the FLTK focus widget changed.
// Call from the UI poll tick.
void pollFocus();

// Removes the subclass and releases the provider cache. Safe to call
// when not installed. Call before Fl::run() returns / window teardown.
void uninstall();

}  // namespace voracle::uia
#endif
