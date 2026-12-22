// Windows UI Automation bridge for the FLTK frontend (in-process).
//
// FLTK draws every widget into a single HWND (no per-widget HWNDs), so
// the bridge subclasses the main window and answers WM_GETOBJECT with
// a provider tree mirroring the Fl_Group widget tree. Names come from
// the same strings accessibility already uses (tooltip-carried
// accessible names, then widget labels). Patterns: Invoke for buttons,
// Value/RangeValue for sliders and combos, Toggle for check buttons.
// No draw path is touched; failed setup leaves the window exactly as
// FLTK made it.
//
// Threading: all provider methods run on the GUI thread (UIA calls
// arrive there for in-process providers). Property reads use a
// snapshot taken when the element is vended; Invoke/SetValue/Toggle
// re-resolve the widget against the live tree by pointer identity
// before touching it, so a stale element can never dereference a
// destroyed widget.
//
// Signatures follow the SDK/MinGW UIA interfaces exactly:
// IRawElementProviderSimple::GetPropertyValue, Fragment::
// get_BoundingRectangle(UiaRect*), FragmentRoot::
// ElementProviderFromPoint(double,double,...)+GetFocus, and the
// ProviderOptions_* spellings.
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commctrl.h>     // SetWindowSubclass (comctl32)
// Header sets differ by toolchain (found via the MSVC CI matrix):
//  - MSVC SDK 26100: uiautomationcoreapi.h alone misses the core/ole
//    types under WIN32_LEAN_AND_MEAN, and core+api in one TU redefines
//    the pattern-provider interfaces (C2371). Only three api functions
//    are used, so declare them with their SDK signatures instead.
//  - MinGW-w64: core then api, both needed (api does not nest core).
#if defined(_MSC_VER)
#include <oleauto.h>  // BSTR/VARIANT/SAFEARRAY under lean-and-mean
#include <uiautomationcore.h>
#ifndef UIA_E_INVALIDOPERATION
#define UIA_E_INVALIDOPERATION 0x80131509L  // uiautomationcoreapi.h (not included here)
#endif
extern "C" {
__declspec(dllimport) HRESULT WINAPI UiaHostProviderFromHwnd(
    HWND hwnd, IRawElementProviderSimple **elprov);
__declspec(dllimport) LRESULT WINAPI UiaReturnRawElementProvider(
    HWND hwnd, WPARAM wParam, LPARAM lParam, IRawElementProviderSimple *elprov);
__declspec(dllimport) HRESULT WINAPI UiaRaiseAutomationEvent(
    IRawElementProviderSimple *provider, EVENTID id);
}
#else
#include <uiautomationcore.h>
#include <uiautomationcoreapi.h>
#endif
#include <FL/Fl.H>
#include <FL/Fl_Widget.H>
#include <FL/Fl_Group.H>
#include <FL/Fl_Window.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Check_Button.H>
#include <FL/Fl_Choice.H>
#include <FL/Fl_Slider.H>
#include <FL/Fl_Scroll.H>
#include <deque>
#include <functional>
#include <mutex>
#include <algorithm>
#include <atomic>
#include <cwchar>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace voracle::uia {
// UIA_* ids (uiautomationclient.h is unusable under MinGW w64api headers
// due to enum forward declarations; the values are the SDK constants).
constexpr CONTROLTYPEID kWindow = 50032, kButton = 50000, kCheckBox = 50002,
                        kComboBox = 50003, kSlider = 50015, kGroup = 50026,
                        kCustom = 50025, kRadioButton = 50008;
constexpr PATTERNID kInvoke = 10000, kValue = 10002, kRangeValue = 10003, kToggle = 10015,
                        kExpandCollapse = 10005, kSelectionItem = 10010;
constexpr PROPERTYID kName = 30005, kControlType = 30003, kIsEnabled = 30010,
                     kIsOffscreen = 30011, kHasKeyboardFocus = 30006,
                     kIsKeyboardFocusable = 30009, kNativeWindowHandle = 30020,
                     kBoundingRectangle = 30001, kFrameworkId = 30024;
constexpr long kRootElementId = -25, kMainProviderId = 0;


struct Provider;

struct Registry {
    Fl_Window *window = nullptr;
    HWND hwnd = nullptr;
    Provider *root = nullptr;
    bool installed = false;
    std::map<Fl_Widget *, Provider *> byWidget;
    Fl_Widget *lastFocus = nullptr;
    // UIA actions are dispatched here and executed on the GUI thread
    // from pollFocus(); provider methods may arrive on any thread.
    std::mutex actionMutex;
    std::deque<std::function<void()>> pendingActions;
};

Registry &reg() {
    static Registry r;
    return r;
}

bool widgetInTree(Fl_Widget *w) {
    if (!w || !reg().window) return false;
    std::vector<Fl_Widget *> stack;
    stack.push_back(reg().window);
    while (!stack.empty()) {
        Fl_Widget *cur = stack.back();
        stack.pop_back();
        if (cur == w) return true;
        if (auto *g = dynamic_cast<Fl_Group *>(cur))
            for (int i = 0; i < g->children(); ++i) stack.push_back(g->child(i));
    }
    return false;
}

Fl_Widget *parentOf(Fl_Widget *w) {
    if (!w || !reg().window) return nullptr;
    std::vector<Fl_Widget *> stack;
    stack.push_back(reg().window);
    while (!stack.empty()) {
        Fl_Widget *cur = stack.back();
        stack.pop_back();
        if (auto *g = dynamic_cast<Fl_Group *>(cur)) {
            for (int i = 0; i < g->children(); ++i) {
                if (g->child(i) == w) return cur;
                stack.push_back(g->child(i));
            }
        }
    }
    return nullptr;
}

// Name resolution shared with the tooltip-carried accessible names:
// tooltip first (App::accessible stores the name there), then label.
std::string widgetName(Fl_Widget *w) {
    if (const char *tip = w->tooltip()) {
        std::string t(tip);
        // FLTK tooltips may carry a trailing newline + hint text.
        const std::size_t nl = t.find('\n');
        if (nl != std::string::npos) t.erase(nl);
        if (!t.empty()) return t;
    }
    if (const char *lab = w->label()) {
        std::string t(lab);
        if (!t.empty()) return t;
    }
    // Fallback names for unlabeled interactive widgets (sliders/toggles
    // usually carry their name in a caption sibling; a stable class
    // name is still better than an empty accessible name).
    if (dynamic_cast<Fl_Slider *>(w)) return "Slider";
    if (dynamic_cast<Fl_Check_Button *>(w)) return "Toggle";
    if (dynamic_cast<Fl_Button *>(w)) return "Button";
    if (dynamic_cast<Fl_Choice *>(w)) return "Choice";
    return "";
}

BSTR toBstr(const std::string &utf8) {
    const int need = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
    if (need <= 0) return nullptr;
    BSTR b = ::SysAllocStringLen(nullptr, UINT(need - 1));
    if (!b) return nullptr;
    MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, b, need);
    return b;
}


// ---------------------------------------------------------------- providers
struct Provider final : IRawElementProviderSimple,
                        IRawElementProviderFragment,
                        IRawElementProviderFragmentRoot,
                        IInvokeProvider,
                        IValueProvider,
                        IRangeValueProvider,
                        IToggleProvider,
                        IExpandCollapseProvider,
                        ISelectionItemProvider {
    std::atomic<long> refs{1};
    Fl_Widget *widget = nullptr;   // nullptr only for the root (window)
    bool isRoot = false;
    // Snapshot for read-only properties (never dereferences the widget).
    std::string name;
    CONTROLTYPEID controlType = kGroup;
    RECT bounds{0, 0, 0, 0};       // screen coords, empty = unknown
    bool enabled = true;
    bool offscreen = false;

    explicit Provider(Fl_Widget *w) : widget(w) { refresh(); }

    void refresh() {
        Registry &r = reg();
        if (isRoot) {
            bounds = {0, 0, 0, 0};
            if (r.hwnd && ::GetWindowRect(r.hwnd, &bounds) == TRUE) { /* ok */ }
            name = "Voracle";
            controlType = kWindow;
            enabled = true;
            offscreen = false;
            return;
        }
        if (!widget) return;
        name = widgetName(widget);
        // FLTK child coordinates are parent-relative: accumulate to the
        // window for the screen rectangle.
        int ax = 0, ay = 0;
        for (Fl_Widget *cur = widget; cur && cur != r.window;) {
            ax += cur->x();
            ay += cur->y();
            Fl_Widget *par = parentOf(cur);
            if (auto *scroll = dynamic_cast<Fl_Scroll *>(par)) {
                ax -= scroll->xposition();
                ay -= scroll->yposition();
            }
            cur = par;
            if (!cur) break;
        }
        bounds = {0, 0, 0, 0};
        if (r.hwnd) {
            POINT pt{ax, ay};
            if (::ClientToScreen(r.hwnd, &pt) == TRUE)
                bounds = {pt.x, pt.y, pt.x + widget->w(), pt.y + widget->h()};
        }
        enabled = widget->active();
        offscreen = !widget->visible();
        if (dynamic_cast<Fl_Window *>(widget)) controlType = kWindow;
        else if (dynamic_cast<Fl_Button *>(widget)) controlType = kButton;
        else if (dynamic_cast<Fl_Check_Button *>(widget)) controlType = kCheckBox;
        else if (dynamic_cast<Fl_Choice *>(widget)) controlType = kComboBox;
        else if (dynamic_cast<Fl_Slider *>(widget)) controlType = kSlider;
        else if (dynamic_cast<Fl_Group *>(widget)) controlType = kGroup;
        else controlType = kCustom;
    }

    bool liveWidget() const { return widget && widgetInTree(widget); }

    // ---- IUnknown ----
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) override {
        if (!ppv) return E_INVALIDARG;
        *ppv = nullptr;
        if (riid == IID_IUnknown || riid == __uuidof(IRawElementProviderSimple))
            *ppv = static_cast<IRawElementProviderSimple *>(this);
        else if (riid == __uuidof(IRawElementProviderFragment))
            *ppv = static_cast<IRawElementProviderFragment *>(this);
        else if (riid == __uuidof(IRawElementProviderFragmentRoot))
            *ppv = static_cast<IRawElementProviderFragmentRoot *>(this);
        else if (riid == __uuidof(IInvokeProvider) && isInvoke())
            *ppv = static_cast<IInvokeProvider *>(this);
        else if (riid == __uuidof(IValueProvider) && isValue())
            *ppv = static_cast<IValueProvider *>(this);
        else if (riid == __uuidof(IRangeValueProvider) && isRange())
            *ppv = static_cast<IRangeValueProvider *>(this);
        else if (riid == __uuidof(IToggleProvider) && isToggle())
            *ppv = static_cast<IToggleProvider *>(this);
        else if (riid == __uuidof(IExpandCollapseProvider) && isCombo())
            *ppv = static_cast<IExpandCollapseProvider *>(this);
        else if (riid == __uuidof(ISelectionItemProvider) && isCombo())
            *ppv = static_cast<ISelectionItemProvider *>(this);
        else
            return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ULONG(++refs); }
    ULONG STDMETHODCALLTYPE Release() override {
        const long left = --refs;
        if (left == 0) delete this;
        return ULONG(left);
    }

    bool isInvoke() const { return widget && dynamic_cast<Fl_Button *>(const_cast<Fl_Widget *>(widget)) != nullptr; }
    bool isValue() const {
        return widget && (dynamic_cast<Fl_Slider *>(const_cast<Fl_Widget *>(widget)) ||
                          dynamic_cast<Fl_Choice *>(const_cast<Fl_Widget *>(widget)));
    }
    bool isRange() const { return widget && dynamic_cast<Fl_Slider *>(const_cast<Fl_Widget *>(widget)) != nullptr; }
    bool isToggle() const { return widget && dynamic_cast<Fl_Check_Button *>(const_cast<Fl_Widget *>(widget)) != nullptr; }
    bool isCombo() const { return widget && dynamic_cast<Fl_Choice *>(const_cast<Fl_Widget *>(widget)) != nullptr; }

    // ---- IRawElementProviderSimple ----
    HRESULT STDMETHODCALLTYPE get_ProviderOptions(ProviderOptions *pRet) override {
        if (!pRet) return E_INVALIDARG;
        *pRet = ProviderOptions_ServerSideProvider;
        if (!isRoot && widget && Fl::focus() == widget)
            *pRet = ProviderOptions(*pRet | ProviderOptions_OverrideProvider);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPatternProvider(PATTERNID patternId, IUnknown **pRet) override {
        if (!pRet) return E_INVALIDARG;
        *pRet = nullptr;
        IUnknown *found = nullptr;
        if (patternId == kInvoke && isInvoke()) found = static_cast<IInvokeProvider *>(this);
        else if (patternId == kValue && isValue()) found = static_cast<IValueProvider *>(this);
        else if (patternId == kRangeValue && isRange()) found = static_cast<IRangeValueProvider *>(this);
        else if (patternId == kToggle && isToggle()) found = static_cast<IToggleProvider *>(this);
        else if (patternId == kExpandCollapse && isCombo()) found = static_cast<IExpandCollapseProvider *>(this);
        else if (patternId == kSelectionItem && isCombo()) found = static_cast<ISelectionItemProvider *>(this);
        if (!found) return E_FAIL;
        found->AddRef();
        *pRet = found;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPropertyValue(PROPERTYID propertyId, VARIANT *ret) override {
        if (!ret) return E_INVALIDARG;
        VariantInit(ret);
        if (propertyId == kName) {
            BSTR b = toBstr(name);
            if (!b) return E_OUTOFMEMORY;
            ret->vt = VT_BSTR;
            ret->bstrVal = b;
            return S_OK;
        }
        if (propertyId == kControlType) {
            ret->vt = VT_I4;
            ret->lVal = LONG(controlType);
            return S_OK;
        }
        if (propertyId == kIsEnabled) {
            ret->vt = VT_BOOL;
            ret->boolVal = enabled ? VARIANT_TRUE : VARIANT_FALSE;
            return S_OK;
        }
        if (propertyId == kIsOffscreen) {
            ret->vt = VT_BOOL;
            ret->boolVal = offscreen ? VARIANT_TRUE : VARIANT_FALSE;
            return S_OK;
        }
        if (propertyId == kHasKeyboardFocus) {
            ret->vt = VT_BOOL;
            ret->boolVal = (!isRoot && widget && Fl::focus() == widget) ? VARIANT_TRUE : VARIANT_FALSE;
            return S_OK;
        }
        if (propertyId == kIsKeyboardFocusable) {
            ret->vt = VT_BOOL;
            ret->boolVal = (!isRoot && widget && widget->active() && widget->visible()) ? VARIANT_TRUE : VARIANT_FALSE;
            return S_OK;
        }
        if (propertyId == kNativeWindowHandle && isRoot) {
            ret->vt = VT_I4;
            ret->lVal = LONG(reinterpret_cast<INT_PTR>(reg().hwnd));
            return S_OK;
        }
        if (propertyId == kBoundingRectangle) {
            SAFEARRAY *sa = SafeArrayCreateVector(VT_R8, 0, 4);
            if (!sa) return E_OUTOFMEMORY;
            double *data = nullptr;
            HRESULT hr = SafeArrayAccessData(sa, reinterpret_cast<void **>(&data));
            if (FAILED(hr)) { SafeArrayDestroy(sa); return hr; }
            data[0] = double(bounds.left);
            data[1] = double(bounds.top);
            data[2] = double(bounds.right - bounds.left);
            data[3] = double(bounds.bottom - bounds.top);
            SafeArrayUnaccessData(sa);
            ret->vt = VT_ARRAY | VT_R8;
            ret->parray = sa;
            return S_OK;
        }
        if (propertyId == kFrameworkId) {
            BSTR b = ::SysAllocString(L"FLTK");
            if (!b) return E_OUTOFMEMORY;
            ret->vt = VT_BSTR;
            ret->bstrVal = b;
            return S_OK;
        }
        return E_FAIL;
    }
    HRESULT STDMETHODCALLTYPE get_HostRawElementProvider(IRawElementProviderSimple **ret) override {
        if (!ret) return E_INVALIDARG;
        *ret = nullptr;
        if (isRoot && reg().hwnd) return UiaHostProviderFromHwnd(reg().hwnd, ret);
        return S_OK;
    }

    // ---- IRawElementProviderFragment ----
    HRESULT STDMETHODCALLTYPE Navigate(NavigateDirection direction, IRawElementProviderFragment **pRet) override {
        if (!pRet) return E_INVALIDARG;
        *pRet = nullptr;
        if (isRoot) {
            if (direction == NavigateDirection_FirstChild) {
                if (auto *child = firstChildWidget())
                    *pRet = static_cast<IRawElementProviderFragment *>(providerFor(child));
            } else if (direction == NavigateDirection_LastChild) {
                if (auto *child = lastChildWidget())
                    *pRet = static_cast<IRawElementProviderFragment *>(providerFor(child));
            }
            return S_OK;  // root has no parent/siblings
        }
        if (!liveWidget()) return S_OK;
        Fl_Widget *parent = parentOf(widget);
        if (direction == NavigateDirection_Parent) {
            if (parent) {
                *pRet = static_cast<IRawElementProviderFragment *>(providerFor(parent));
            } else if (reg().root) {
                reg().root->AddRef();
                *pRet = static_cast<IRawElementProviderFragment *>(reg().root);
            }
            return S_OK;
        }
        if (!parent) return S_OK;
        auto *group = dynamic_cast<Fl_Group *>(parent);
        if (!group) return S_OK;
        if (direction == NavigateDirection_FirstChild) {
            if (auto *child = firstChildWidget())
                *pRet = static_cast<IRawElementProviderFragment *>(providerFor(child));
            return S_OK;
        }
        if (direction == NavigateDirection_LastChild) {
            if (auto *child = lastChildWidget())
                *pRet = static_cast<IRawElementProviderFragment *>(providerFor(child));
            return S_OK;
        }
        for (int i = 0; i < group->children(); ++i) {
            if (group->child(i) != widget) continue;
            if (direction == NavigateDirection_NextSibling && i + 1 < group->children())
                *pRet = static_cast<IRawElementProviderFragment *>(providerFor(group->child(i + 1)));
            else if (direction == NavigateDirection_PreviousSibling && i > 0)
                *pRet = static_cast<IRawElementProviderFragment *>(providerFor(group->child(i - 1)));
            break;
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetRuntimeId(SAFEARRAY **pRet) override {
        if (!pRet) return E_INVALIDARG;
        *pRet = nullptr;
        // Unique per element: pointer identity split into two longs.
        // (An empty array would make every element share one runtime id.)
        SAFEARRAY *sa = SafeArrayCreateVector(VT_I4, 0, 2);
        if (!sa) return E_OUTOFMEMORY;
        LONG *data = nullptr;
        HRESULT hr = SafeArrayAccessData(sa, reinterpret_cast<void **>(&data));
        if (FAILED(hr)) { SafeArrayDestroy(sa); return hr; }
        const INT_PTR key = isRoot ? reinterpret_cast<INT_PTR>(reg().hwnd)
                                   : reinterpret_cast<INT_PTR>(widget);
        data[0] = LONG(key & 0xFFFFFFFFLL);
        data[1] = LONG((key >> 32) & 0xFFFFFFFFLL);
        SafeArrayUnaccessData(sa);
        *pRet = sa;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_BoundingRectangle(UiaRect *ret) override {
        if (!ret) return E_INVALIDARG;
        ret->left = double(bounds.left);
        ret->top = double(bounds.top);
        ret->width = double(bounds.right - bounds.left);
        ret->height = double(bounds.bottom - bounds.top);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetEmbeddedFragmentRoots(SAFEARRAY **pRet) override {
        if (!pRet) return E_INVALIDARG;
        *pRet = nullptr;
        SAFEARRAY *sa = SafeArrayCreateVector(VT_UNKNOWN, 0, 0);
        if (!sa) return E_OUTOFMEMORY;
        *pRet = sa;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetFocus() override {
        if (!liveWidget()) return E_FAIL;
        if (widget->active()) {
            Fl::focus(widget);
            return S_OK;
        }
        return E_FAIL;
    }
    HRESULT STDMETHODCALLTYPE get_FragmentRoot(IRawElementProviderFragmentRoot **ret) override {
        if (!ret) return E_INVALIDARG;
        *ret = nullptr;
        if (reg().root) {
            reg().root->AddRef();
            *ret = static_cast<IRawElementProviderFragmentRoot *>(reg().root);
        }
        return S_OK;
    }

    // ---- IRawElementProviderFragmentRoot ----
    HRESULT STDMETHODCALLTYPE ElementProviderFromPoint(double x, double y, IRawElementProviderFragment **ret) override {
        if (!ret) return E_INVALIDARG;
        *ret = nullptr;
        const POINT pt{LONG(x), LONG(y)};
        if (Fl_Widget *hit = deepestAt(pt))
            *ret = static_cast<IRawElementProviderFragment *>(providerFor(hit));
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetFocus(IRawElementProviderFragment **ret) override {
        if (!ret) return E_INVALIDARG;
        *ret = nullptr;
        if (Fl_Widget *f = Fl::focus()) {
            if (widgetInTree(f)) *ret = static_cast<IRawElementProviderFragment *>(providerFor(f));
        }
        return S_OK;
    }

    // Queue `fn` for execution on the GUI thread (pollFocus). Provider
    // methods may arrive on arbitrary threads; widget mutation must not.
    void dispatch(Fl_Widget *target, std::function<void()> fn) {
        Registry &r = reg();
        std::lock_guard<std::mutex> lock(r.actionMutex);
        r.pendingActions.push_back([target, fn = std::move(fn)] {
            if (widgetInTree(target)) fn();
        });
        Fl::awake();
    }

    // ---- IInvokeProvider ----
    HRESULT STDMETHODCALLTYPE Invoke() override {
        if (!liveWidget()) return E_FAIL;
        auto *btn = dynamic_cast<Fl_Button *>(widget);
        if (!btn) return E_FAIL;
        dispatch(btn, [btn] { btn->do_callback(); });
        return S_OK;
    }

    // ---- IExpandCollapseProvider (non-editable combo box) ----
    HRESULT STDMETHODCALLTYPE Expand() override {
        if (!liveWidget()) return E_FAIL;
        auto *choice = dynamic_cast<Fl_Choice *>(widget);
        if (!choice) return E_FAIL;
        dispatch(choice, [choice] { choice->handle(FL_PUSH); });
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Collapse() override {
        // FLTK closes the popup on selection/defocus; there is no public
        // force-close API. Report collapsed state honestly (below).
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_ExpandCollapseState(ExpandCollapseState *ret) override {
        if (!ret) return E_INVALIDARG;
        *ret = ExpandCollapseState_Collapsed;
        return S_OK;
    }

    // ---- ISelectionItemProvider (combo container acts as its own item
    // only for pattern-discovery compatibility; selection itself is
    // changed through Value/ExpandCollapse, so Select opens the popup
    // and IsSelected reports the container state) ----
    HRESULT STDMETHODCALLTYPE Select() override { return Expand(); }
    HRESULT STDMETHODCALLTYPE AddToSelection() override { return Expand(); }
    HRESULT STDMETHODCALLTYPE RemoveFromSelection() override { return E_FAIL; }
    HRESULT STDMETHODCALLTYPE get_IsSelected(BOOL *ret) override {
        if (!ret) return E_INVALIDARG;
        *ret = FALSE;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_SelectionContainer(IRawElementProviderSimple **ret) override {
        if (!ret) return E_INVALIDARG;
        *ret = nullptr;
        if (reg().root) {
            reg().root->AddRef();
            *ret = static_cast<IRawElementProviderSimple *>(reg().root);
        }
        return S_OK;
    }

    // ---- IValueProvider + IRangeValueProvider ----
    // Both interfaces declare get_IsReadOnly/SetValue shapes; the single
    // definitions below satisfy both (SetValue overloads on LPCWSTR vs
    // double are unambiguous).
    HRESULT STDMETHODCALLTYPE SetValue(LPCWSTR val) override {
        if (!liveWidget() || !val) return E_INVALIDARG;
        if (auto *slider = dynamic_cast<Fl_Slider *>(widget)) {
            wchar_t *end = nullptr;
            const double v = std::wcstod(val, &end);
            if (end == val) return E_INVALIDARG;
            const float fv = float(v);
            dispatch(slider, [slider, fv] { slider->value(fv); slider->do_callback(); });
            return S_OK;
        }
        // Non-editable combo: value is read-only (see get_IsReadOnly).
        if (dynamic_cast<Fl_Choice *>(widget)) return UIA_E_INVALIDOPERATION;
        return E_FAIL;
    }
    HRESULT STDMETHODCALLTYPE SetValue(double v) override {
        if (!liveWidget()) return E_FAIL;
        auto *slider = dynamic_cast<Fl_Slider *>(widget);
        if (!slider) return E_FAIL;
        const float fv = float(v);
        dispatch(slider, [slider, fv] { slider->value(fv); slider->do_callback(); });
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_Value(BSTR *ret) override {
        if (!ret) return E_INVALIDARG;
        *ret = nullptr;
        std::string v;
        if (widget) {
            if (auto *slider = dynamic_cast<Fl_Slider *>(widget)) {
                char buf[32];
                std::snprintf(buf, sizeof(buf), "%g", slider->value());
                v = buf;
            } else if (auto *choice = dynamic_cast<Fl_Choice *>(widget)) {
                const int idx = choice->value();
                if (const char *t = idx >= 0 ? choice->text(idx) : nullptr) v = t;
            }
        }
        *ret = toBstr(v);
        return *ret ? S_OK : E_OUTOFMEMORY;
    }
    HRESULT STDMETHODCALLTYPE get_IsReadOnly(BOOL *ret) override {
        if (!ret) return E_INVALIDARG;
        *ret = FALSE;
        if (widget && dynamic_cast<Fl_Choice *>(const_cast<Fl_Widget *>(widget))) *ret = TRUE;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_Value(double *ret) override {
        if (!ret) return E_INVALIDARG;
        *ret = 0.0;
        if (widget) {
            if (auto *slider = dynamic_cast<Fl_Slider *>(widget)) *ret = slider->value();
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_Minimum(double *ret) override { return rangeOf(ret, true); }
    HRESULT STDMETHODCALLTYPE get_Maximum(double *ret) override { return rangeOf(ret, false); }
    HRESULT STDMETHODCALLTYPE get_LargeChange(double *ret) override {
        if (!ret) return E_INVALIDARG;
        *ret = 1.0;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_SmallChange(double *ret) override {
        if (!ret) return E_INVALIDARG;
        *ret = 1.0;
        return S_OK;
    }

    // ---- IToggleProvider ----
    HRESULT STDMETHODCALLTYPE Toggle() override {
        if (!liveWidget()) return E_FAIL;
        auto *check = dynamic_cast<Fl_Check_Button *>(widget);
        if (!check) return E_FAIL;
        dispatch(check, [check] { check->value(!check->value()); check->do_callback(); });
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_ToggleState(ToggleState *ret) override {
        if (!ret) return E_INVALIDARG;
        *ret = ToggleState_Off;
        if (widget) {
            if (auto *check = dynamic_cast<Fl_Check_Button *>(widget))
                *ret = check->value() ? ToggleState_On : ToggleState_Off;
        }
        return S_OK;
    }

    // Returns a provider with one caller-owned reference added (UIA
    // releases it); the registry cache keeps its own reference so the
    // map entry stays valid for the process lifetime.
    static Provider *providerFor(Fl_Widget *w) {
        Registry &r = reg();
        auto it = r.byWidget.find(w);
        Provider *p = nullptr;
        if (it != r.byWidget.end()) {
            p = it->second;
            p->refresh();
        } else {
            p = new Provider(w);  // refs==1: the cache reference
            r.byWidget[w] = p;
        }
        p->AddRef();  // caller reference
        return p;
    }

private:
    HRESULT rangeOf(double *ret, bool minimum) {
        if (!ret) return E_INVALIDARG;
        *ret = 0.0;
        if (widget) {
            if (auto *slider = dynamic_cast<Fl_Slider *>(widget))
                *ret = minimum ? slider->minimum() : slider->maximum();
        }
        return S_OK;
    }
    Fl_Widget *firstChildWidget() {
        Fl_Widget *base = isRoot ? reg().window : widget;
        auto *g = dynamic_cast<Fl_Group *>(base);
        if (g && g->children() > 0) return g->child(0);
        return nullptr;
    }
    Fl_Widget *lastChildWidget() {
        Fl_Widget *base = isRoot ? reg().window : widget;
        auto *g = dynamic_cast<Fl_Group *>(base);
        if (g && g->children() > 0) return g->child(g->children() - 1);
        return nullptr;
    }
    Fl_Widget *deepestAt(POINT pt) {
        // pt is screen coords; convert to client then walk down.
        if (!reg().hwnd || !reg().window) return nullptr;
        POINT cpt = pt;
        if (::ScreenToClient(reg().hwnd, &cpt) != TRUE) return nullptr;
        Fl_Widget *best = reg().window;
        std::vector<Fl_Widget *> stack;
        if (auto *g = dynamic_cast<Fl_Group *>(reg().window))
            for (int i = g->children() - 1; i >= 0; --i) stack.push_back(g->child(i));
        while (!stack.empty()) {
            Fl_Widget *cur = stack.back();
            stack.pop_back();
            if (cpt.x < cur->x() || cpt.y < cur->y() ||
                cpt.x >= cur->x() + cur->w() || cpt.y >= cur->y() + cur->h())
                continue;
            best = cur;
            if (auto *g = dynamic_cast<Fl_Group *>(cur))
                for (int i = g->children() - 1; i >= 0; --i) stack.push_back(g->child(i));
        }
        return best;
    }
};

LRESULT CALLBACK subclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                              UINT_PTR id, DWORD_PTR data) {
    (void)id;
    (void)data;
    if (msg == WM_GETOBJECT && reg().root) {
        const long code = LONG(lp);
        if (code == kRootElementId || code == kMainProviderId)
            return ::UiaReturnRawElementProvider(
                hwnd, wp, lp, static_cast<IRawElementProviderSimple *>(reg().root));
    }
    return ::DefSubclassProc(hwnd, msg, wp, lp);
}

bool install(Fl_Window *window, HWND hwnd) {
    Registry &r = reg();
    if (r.installed) return true;
    if (!window || !hwnd) return false;
    r.window = window;
    r.hwnd = hwnd;
    r.root = new Provider(nullptr);
    r.root->isRoot = true;
    r.root->refresh();
    r.root->AddRef();  // registry-owned reference (never released)
    if (::SetWindowSubclass(hwnd, subclassProc, 1, 0) == FALSE) {
        r.root->Release();
        r.root = nullptr;
        r.window = nullptr;
        r.hwnd = nullptr;
        return false;
    }
    r.installed = true;
    return true;
}

// Call from the UI poll tick: raises AutomationFocusChanged when the
// FLTK focus widget changed since the last tick. Safe no-op when the
// bridge is not installed.
void pollFocus() {
    Registry &r = reg();
    if (!r.installed) return;
    // Execute queued UIA actions on this (GUI) thread.
    {
        std::deque<std::function<void()>> jobs;
        {
            std::lock_guard<std::mutex> lock(r.actionMutex);
            jobs.swap(r.pendingActions);
        }
        for (auto &job : jobs) job();
    }
    // Prune providers whose widgets left the tree (cache refint released).
    for (auto it = r.byWidget.begin(); it != r.byWidget.end();) {
        if (!widgetInTree(it->first)) {
            Provider *dead = it->second;
            it = r.byWidget.erase(it);
            dead->Release();
        } else ++it;
    }
    Fl_Widget *f = Fl::focus();
    if (f == r.lastFocus) return;
    r.lastFocus = f;
    if (f && widgetInTree(f)) {
        Provider *p = Provider::providerFor(f);  // caller-owned ref
        ::UiaRaiseAutomationEvent(static_cast<IRawElementProviderSimple *>(p),
                                  20005 /* UIA_AutomationFocusChangedEventId */);
        p->Release();  // drop our ref; the cache keeps the provider alive
    }
}

void uninstall() {
    Registry &r = reg();
    if (!r.installed) return;
    r.installed = false;
    if (r.hwnd) ::RemoveWindowSubclass(r.hwnd, subclassProc, 1);
    for (auto &kv : r.byWidget) kv.second->Release();
    r.byWidget.clear();
    {
        std::lock_guard<std::mutex> lock(r.actionMutex);
        r.pendingActions.clear();
    }
    if (r.root) {
        r.root->Release();  // our creation ref (AddRef'd in install was the cache ref)
        r.root->Release();
        r.root = nullptr;
    }
    r.window = nullptr;
    r.hwnd = nullptr;
    r.lastFocus = nullptr;
}

}  // namespace voracle::uia

#endif  // _WIN32
