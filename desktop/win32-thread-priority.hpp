#pragma once
// Scoped Windows scheduling help for the desktop audio worker thread.
//
// When a window-owning process is occluded/minimized, Windows 11 may
// (a) throttle execution speed (EcoQoS) and (b) ignore the process timer
// resolution request, which makes the worker's 1 ms capture/playback polls
// wake late and lets capture backlog (and latency) grow in the background.
//
// This guard is constructed on the actual audio worker thread for the
// duration of a liveAudio() session and reverts everything on destruction
// (including error exits):
//  * MMCSS: the calling thread is registered with AvSetMmThreadCharacteristicsW
//    for "Pro Audio" (lowest-latency class), falling back to "Audio", and
//    reverted with AvRevertMmThreadCharacteristics. The process priority
//    class is never touched — in particular never realtime.
//  * Execution-speed throttling opt-out for this thread
//    (SetThreadInformation/ThreadPowerThrottling: EXECUTION_SPEED controlled,
//    state off = HighQoS), restored by handing control back to the OS.
//  * Timer-resolution throttling opt-out for the process
//    (SetProcessInformation/ProcessPowerThrottling: IGNORE_TIMER_RESOLUTION
//    controlled and off, alongside EXECUTION_SPEED off), so a 1 ms
//    timeBeginPeriod request keeps being honored while occluded; the
//    period request itself is scoped (balanced timeEndPeriod on exit).
//
// Everything is best-effort and resolved dynamically: on Windows versions
// without these APIs (or missing avrt/winmm) the guard silently does
// nothing and streaming behaviour is unchanged. No-op on non-Windows, so
// live.hpp can instantiate it unconditionally.
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX  // keep std::min/std::max usable after <windows.h>
#endif
#include <windows.h>

namespace voracle::win32 {

class ScopedAudioThreadPriority {
    using MmSetFn = HANDLE(WINAPI *)(LPCWSTR, LPDWORD);
    using MmRevertFn = BOOL(WINAPI *)(HANDLE);
    using SetThreadInfoFn = BOOL(WINAPI *)(HANDLE, int, LPVOID, DWORD);
    using SetProcessInfoFn = BOOL(WINAPI *)(HANDLE, int, LPVOID, DWORD);
    using BeginPeriodFn = UINT(WINAPI *)(UINT);
    using EndPeriodFn = UINT(WINAPI *)(UINT);
    // THREAD_/PROCESS_POWER_THROTTLING_STATE: three ULONGs (Version,
    // ControlMask, StateMask). Declared locally so older SDK headers that
    // lack the structs still compile; values are the documented constants.
    struct PowerThrottlingState {
        unsigned long version, controlMask, stateMask;
    };
    template <class T>
    static T resolve(HMODULE mod, const char *name) {
        return mod ? reinterpret_cast<T>(GetProcAddress(mod, name)) : nullptr;
    }
    // ThreadPowerThrottling = 3, ProcessPowerThrottling = 4 (PROCESS_INFORMATION_CLASS).
    // THREAD_/PROCESS_POWER_THROTTLING_EXECUTION_SPEED = 0x1;
    // PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION = 0x4.
    // StateMask 0 with a bit set in ControlMask means "controlled, off".
    static void applyThreadOptOut(bool controlled) {
        auto fn = resolve<SetThreadInfoFn>(GetModuleHandleW(L"kernel32.dll"), "SetThreadInformation");
        if (!fn) return;
        PowerThrottlingState s{1, controlled ? 1UL : 0UL, 0};
        fn(GetCurrentThread(), 3, &s, sizeof(s));
    }
    static void applyProcessOptOut(bool controlled) {
        auto fn = resolve<SetProcessInfoFn>(GetModuleHandleW(L"kernel32.dll"), "SetProcessInformation");
        if (!fn) return;
        PowerThrottlingState s{1, controlled ? 5UL : 0UL, 0};  // EXECUTION_SPEED | IGNORE_TIMER_RESOLUTION
        fn(GetCurrentProcess(), 4, &s, sizeof(s));
    }

    HANDLE mmcss_ = nullptr;
    bool threadOptOut_ = false, processOptOut_ = false, timerPeriod_ = false;

public:
    ScopedAudioThreadPriority() {
        if (auto *avrt = LoadLibraryW(L"avrt.dll")) {
            if (auto set = resolve<MmSetFn>(avrt, "AvSetMmThreadCharacteristicsW")) {
                DWORD task = 0;
                mmcss_ = set(L"Pro Audio", &task);        // lowest-latency MMCSS class
                if (!mmcss_) mmcss_ = set(L"Audio", &task);  // standard audio class fallback
            }
        }
        if (auto fn = resolve<SetThreadInfoFn>(GetModuleHandleW(L"kernel32.dll"), "SetThreadInformation")) {
            PowerThrottlingState s{1, 1, 0};
            threadOptOut_ = fn(GetCurrentThread(), 3, &s, sizeof(s)) != FALSE;
        }
        if (auto fn = resolve<SetProcessInfoFn>(GetModuleHandleW(L"kernel32.dll"), "SetProcessInformation")) {
            PowerThrottlingState s{1, 5, 0};
            processOptOut_ = fn(GetCurrentProcess(), 4, &s, sizeof(s)) != FALSE;
        }
        if (auto *winmm = LoadLibraryW(L"winmm.dll")) {
            if (auto begin = resolve<BeginPeriodFn>(winmm, "timeBeginPeriod"))
                timerPeriod_ = begin(1) == 0;  // TIMERR_NOERROR
        }
    }
    ~ScopedAudioThreadPriority() {
        if (timerPeriod_) {
            if (auto end = resolve<EndPeriodFn>(GetModuleHandleW(L"winmm.dll"), "timeEndPeriod")) end(1);
            timerPeriod_ = false;
        }
        if (processOptOut_) applyProcessOptOut(false);  // hand control back to the OS
        if (threadOptOut_) applyThreadOptOut(false);
        if (mmcss_) {
            if (auto revert = resolve<MmRevertFn>(GetModuleHandleW(L"avrt.dll"),
                                                  "AvRevertMmThreadCharacteristics"))
                revert(mmcss_);
            mmcss_ = nullptr;
        }
    }
    ScopedAudioThreadPriority(const ScopedAudioThreadPriority &) = delete;
    ScopedAudioThreadPriority &operator=(const ScopedAudioThreadPriority &) = delete;
};

}  // namespace voracle::win32

#else

namespace voracle::win32 {
class ScopedAudioThreadPriority {
public:
    ScopedAudioThreadPriority() = default;
    ~ScopedAudioThreadPriority() = default;
    ScopedAudioThreadPriority(const ScopedAudioThreadPriority &) = delete;
    ScopedAudioThreadPriority &operator=(const ScopedAudioThreadPriority &) = delete;
};
}  // namespace voracle::win32

#endif
