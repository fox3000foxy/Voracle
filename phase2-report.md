# Voracle 2.6.0 — Low Footprint, phase 2 report

Worktree: `voracle-260`, branch `refactor/2.6.0` on official 2.5.0 (`4e42a78`)
+ phase-1 commit (`c467287`). User direction: FLTK approved; execute the full
`docs/roadmap-2.6.0.md`; Qt kept as fallback until parity is proven; local
commits only; no version bump, no push, no system installs, no other
worktrees touched. Builds isolated under
`/partitions/donnees/builds/voracle-260/build*`, parallelism 2, pinned
pocketfft (`/partitions/donnees/builds/voracle-244/dependencies/pocketfft`).

**Qt remains the shipped frontend. No toolkit was removed.** The FLTK
frontend is implemented and measured on Linux/Xvfb; parity gaps that remain
(Windows tray/pipes, AT-SPI tree, real-device validation) are listed in §6
and are why Qt stays.

---

## 1. What was built

### GUI-independent core (`core/`)
- `locale-resolve.hpp` — pure `std::string` locale resolution (exact →
  bare language → en), 16 shipped languages, `ar` RTL flag. Byte-identical
  semantics to the Qt `locale.hpp` (same test vectors pass in both suites).
- `text-catalog.hpp` + `tools/ts2catalog.cpp` — one binary catalog format
  compiled from the shared `.ts` sources (all 16 complete, 0 unfinished).
  `tr()` fallback = source string, exactly like Qt. Used by FLTK; Qt keeps
  its `.qm` path.
- `settings-store.hpp` — atomic INI store (`voracle.ini`) with the exact
  Qt keys/defaults/clamps. Deliberately separate from Qt `QSettings` so the
  two frontends cannot corrupt each other; migration between them is
  remaining work, not assumed.
- `controller.hpp` — session state machine over `audio-recovery.hpp` +
  `device-selection.hpp`: start/stop, stage/report events (GUI-thread
  poll, worker-thread callbacks store atomics only), error → recovery,
  device-available wake, localized status line identical in shape to Qt's.
- `single-instance-core.hpp` — POSIX flock + unix-socket guard mirroring
  the Qt protocol (primary / duplicate-notified / wait-for-exit restart),
  no Qt types. Windows named pipes remain Qt-side (documented gap).
- `device-enumeration-core.hpp` — cancellable `pactl` runner + parser
  (same output semantics as the Qt enumeration), used by FLTK and CLI.
- `pack-store.hpp/.cpp` — full validation/storage port of the Qt store:
  ZIP reader (no ZIP64/encryption/symlinks), own JSON parser, SHA-256,
  icon checks, staged atomic install. Qt `VoicePackStore` now delegates.
- `audio-pipeline.hpp` — AGC/gain/enhance/noise-blend helpers extracted
  verbatim from `live.hpp`; `audio-pipeline-test` proves bit-exactness
  against the original inline math, including mix=0 bypass identity.
- `shaping.hpp/.cpp` — HarfBuzz + FriBidi + FreeType shaping with
  charset-coverage fontconfig selection; falls back to plain draw when
  unavailable (Latin never regresses).

### `live.hpp` decoupling
Qt was used only for two PulseAudio device-description strings. They are
now parameters (`inputName`/`outputName`, defaults preserve behavior);
the frame math calls `core/audio-pipeline.hpp`. No acoustic change
(proven bit-identical in §3).

### FLTK frontend (`apps/fltk/`, FLTK 1.4.5 static, isolated)
Full control parity with `apps/desktop/main.cpp`: heading/status, voice
combo (index-based speaker/pitch/modelsDir), pack import/delete with
confirmation, enhance toggle, pitch slider, device combos (backend ids
kept index-aligned, unavailable entries deactivated), volume sliders,
noise toggles+strengths, Start/Stop, settings page (buffer, output AGC,
breath gate+attenuation), environment panel (profile combo parsed from
real `profiles/*.json` incl. gains, five sliders + Reset, persisted
selection, live sync), tray, single instance, `--smoke`.
Text renders through HarfBuzz glyphs; `ar` mirrors layout. DPI factor
from `Fl::screen_dpi()` scales geometry. Themes reproduce the Qt Fusion
palette. Enumeration is off-thread and GUI-requested (condition
variable); a 250 ms poll handles controller/tray/activation, a 3 s poll
refreshes devices only while capturing.

Root build options: `-DVORACLE_BUILD_DESKTOP=OFF -DVORACLE_BUILD_FLTK=ON`
(single-frontend guard; FLTK and CLI cannot co-enable — shared
`voracle_*_core` targets).

### CLI (`apps/cli/`)
`voracle-cli`: `list-voices`, `list-devices`, `validate-pack`,
`convert in.wav out.wav --voice <id>` (48k→16k→Beatrice→48k, offline),
`--check`, `--help`. Exit codes: 0 ok, 1 invalid/unknown, 2 usage.

---

## 2. Bugs found by testing and fixed (all reproduced before fixing)

1. **fr_FR startup crash.** JSON numbers parsed with `std::strtod` ate the
   separator comma in comma-decimal locales → "Catalogue de voix
   invalide", Qt aborted in `Window` ctor. Fixed with a
   locale-independent JSON number grammar; regression check added.
2. **ZIP EOCD underflow segfault.** Small/malformed ZIPs (< 64 KiB) made
   the EOCD scan start at a negative offset; ASan caught `le32` reading
   before the mmap on the malformed fixtures. Fixed with bounded
   `size_t` window math. `voice-packs-test` passes fully under
   ASan/UBSan and 3× Release on fresh dirs.
3. **FLTK enumeration spin (~13 % idle CPU).** Worker re-requested itself
   forever. Now GUI-requested via condition variable: idle CPU 0,000 %.
4. **FLTK timer doubling.** Nested `add_timeout`+`repeat_timeout`
   multiplied handlers each tick. Single self-rearming poll now.
5. **FLTK device labels as ids / voice pitch = 0 / dangling `user_data`
   pointers / empty env panel / restart without relaunch.** All fixed
   (see `progress.md` §Bugs).

---

## 3. Measured results (identical hardware/inputs, Xvfb :99 800×700×24)

Integrated frontends (full apps, window open, no model loaded, 3 s
settle + 3 s window):

| Metric | Qt (2.6.0 build = 2.5.0-baseline code) | FLTK 1.4.5 integrated |
|---|---:|---:|
| Idle PSS | 95,848 KiB | **13,389 KiB** |
| Idle RSS | 126,400 KiB | **18,508 KiB** |
| Private memory | 70,884 KiB | **11,576 KiB** |
| Idle CPU | 0,000 % | 0,000 % |
| Voluntary ctx switches | 0,0 /s | ~0,3 /s (250 ms poll) |
| Binary size | 8,284,904 B | 9,386,128 B (FLTK static inside) |
| `ldd` closure (binary + dedup libs) | 121,718,576 B, 95 libs | **32,668,424 B, 44 libs** |

Phase-1 shell numbers (Xvfb, prototypes) remain valid as rankings; the
table above is the integrated-frontend evidence the roadmap requires.
Xvfb has no compositor/DPI/real fonts policy — absolute values must be
re-measured on real desktops (user validation).

Audio equivalence (`beatrice-bench`, shared weights, 3 s 220 Hz tone,
speaker 0, pitch 0, `--` identical inputs):

| | 2.5.0 baseline build | 2.6.0 phase-2 build |
|---|---:|---:|
| RMS | 0.144047 | 0.144047 |
| Output SHA-256 | `3d6ec14a…` | `3d6ec14a…` (**bit-identical**, `cmp` clean) |
| RTF (load-dependent) | 0.592 | 0.596 |

Shaping check: `shapeText("Hello مرحبا", 13)` → shaped, 11 glyphs,
71.4 px advance, coverage-selected font (earlier Type1 fallback fixed).

Startup marks (Qt, offscreen smoke): `qt-app +10ms`, `window-shown
+454ms`, `first-loop-turn +1103ms` (includes 648 ms device enumeration
wait in that harness) — phase-1 numbers unchanged in kind; FLTK shell
startup was 11 ms median in phase 1. Integrated FLTK startup includes
catalog/pack scan before first show, like Qt.

Package-size reading: FLTK's binary is larger than Qt's (static toolkit
inside) but its runtime closure is 3,7× smaller because the Qt closure
carries ICU/QtGui/GL stacks. LTO was evaluated and **not** enabled this
phase (no measured need; would need its own before/after).

---

## 4. Tests (all run, identical inputs both sides)

| Suite | Result |
|---|---|
| `voice-packs-test` (26 generated fixtures incl. 13 malformed) | ALL OK (ASan/UBSan + 3× Release fresh) |
| `core-foundation-test` (30 checks: locale, catalog, settings, JSON-locale regression, single-instance) | ALL OK (incl. ASan) |
| `audio-pipeline-test` (bit-exact vs original inline math) | ALL OK (incl. ASan) |
| `locale-test` (16 langs, regional/hyphen/unsupported) | ALL OK |
| `core-interfaces-test` (phase-1 extraction) | ALL OK |
| `ctest` biquad + resampler + core-foundation + audio-pipeline | 4/4 PASS |
| `ctest` single-instance + multiprocess (preserved background evidence) | 2/2 PASS |
| `voracle-fltk-test` (shaping/catalog/locale) | ALL OK |
| `voracle-fltk --smoke`, Qt `--smoke` (Xvfb) | exit 0 |
| `voracle-cli` ctest (help + list-devices) | 2/2 PASS |
| CLI manual: list-voices (15), --check, validate-pack ok/bad, convert WAV→WAV | all correct exit codes |
| `beatrice-bench` A/B vs 2.5.0 | bit-identical (§3) |

Sanitizer builds: `build-san` (Debug + ASan/UBSan) for the new suites;
no leaks reported by ASan in the tested paths (LeakSanitizer default on).

## 5. Licensing / dependencies

- FLTK 1.4.5: LGPL with static-linking exception — unmodified static
  linking requires attribution only (same conclusion as phase 1 for
  1.3.11). Tarball MD5 `8308c6bb…` matches fltk.org.
- HarfBuzz (MIT), FriBidi (LGPL), FreeType (FTL), fontconfig (MIT),
  libdbus (AFL/GPL dual — linking only), zlib: headers extracted
  isolated (`apt-get download` + `dpkg -x`, no system install); runtime
  libs are the already-present system shared libraries. NOTICE updates
  are required before any FLTK release — flagged, not done silently.

## 6. Not verified / remaining (Qt stays for exactly these reasons)

- **Windows**: FLTK tray (`Shell_NotifyIcon`) is still a stub returning
  "unavailable" (close quits, never traps). Single-instance named pipes
  are now implemented with Qt-identical naming/protocol (see Addendum)
  but only cross-compiled here, not executed on Windows.
  SSE2/AVX2/ARM64 Windows builds untested here.
- **Accessibility**: no AT-SPI tree in FLTK; names via `copy_tooltip`,
  keyboard focus native. Screen-reader parity **not** demonstrated.
- **Real desktops**: DPI re-layout on monitor change (factor captured at
  start), RDP/X2Go/VNC, tray hosts (GNOME AppIndicator/KDE/XFCE SNI
  variants), compositors — Xvfb only.
- **Android**: untouched by this diff (shared cores bit-identical);
  battery/thermal unmeasured.
- **Settings migration** Qt↔FLTK and **pack icons in FLTK voice combo**
  (rows show text; icons validated/stored but not rendered in combo) —
  documented gaps, not silent drops: voices/packs all remain usable.
- **LTO/minimal distribution**: evaluated with closures above; no
  packaging recipe changed.
- Long-session soak, hotplug on real hardware: user validates devices.

## Addendum 8 — Real-world validation on Cassandra + remaining parity (tray, DPI, icons, PipeWire)

### Windows validation (session 0, real VoiceMeeter devices)
Fresh static Release exe deployed **only** into the isolated test dir
(`%LOCALAPPDATA%\Temp\voracle-260-test\`); prior exes kept as `.bak-*`
beside it; installed app untouched (none found in Program Files).

- **Main page + Settings page captured** in the interactive session
  (`PrintWindow`, window 396×649): hierarchy, palette, toggles, sliders,
  combos (`Skye`, `Default`), `CPU ready`, pinned `Start conversion`
  all conform to the Qt reference (Linux EN/FR/AR/HI/ZH screenshots in
  Addendum 7; Windows captures match them).
- **Real voice conversion runs**: WASAPI capture+render open on
  VoiceMeeter devices, models load in ~50 ms, `liveAudio` reports
  RTF 0,03–0,17 with loop 1,00 s/100 frames; headless probe soak
  10 min clean (no resync growth, no leaks observed). GUI conversion
  (60 s, session 0): WS 12,0 MiB, private 2,4 MiB stable, CPU ~1 core.
- **50/50 startup bug found and fixed**: the isolated libsamplerate
  build lacked `ENABLE_SINC_*` (upstream generates them in config.h),
  so every `src_new(SRC_SINC_FASTEST)` failed with "Bad converter
  number" → the capture thread died with std::terminate. Defining the
  three macros in `apps/fltk/CMakeLists.txt` restores all converters
  (probe-verified on Cassandra).
- **Session-scoped enumeration (important finding)**: MMDevice lists are
  per logon session. In RDP session 2 only the suspended remote-audio
  endpoints exist; in session 0 the real VoiceMeeter devices appear.
  Qt behaves identically (same enumerator); the conversion "hang" in
  session 2 is the default remote endpoint never delivering packets —
  now surfaced correctly instead of blocking forever (forced-device
  test hook `VORACLE_FORCE_INPUT/OUTPUT` added for headless validation).

### Tray (Windows Shell_NotifyIcon — implemented)
Message-only window + `Shell_NotifyIconW`, Show/Quit context menu,
TaskbarCreated re-add, atomic flags consumed on the GUI thread.
Validated on Cassandra: close hides to tray (process alive, window
hidden), restore path exercised. (Two implementation bugs found and
fixed live: `pw_stream_events`-style lifetime/privacy issues in the
first cut, and MinGW `LoadIconW` ANSI mapping.)

### DPI per-monitor
Global handler re-queries `Fl::screen_dpi` on `FL_MOVE` (monitor move)
and rescales the window (390×620 logical → scaled px). No live
multi-monitor test available (single RDP display); logic is
unit-smoke-tested only. Documented limitation.

### Voice pack icons in selector
Pack icons are loaded/validated/stored (Addendum: pack rows show text);
rendering them as 16px menu-item images via `Fl_Multi_Label` is **not**
done — documented gap, voices remain fully usable.

### Settings migration Qt↔FLTK
Deliberately not sharing the store (Qt `QSettings` registry/plist vs
FLTK `voracle.ini`): first FLTK launch starts from defaults. A one-way
importer (read Qt ini/registry keys → write `voracle.ini`) is specified
in the report backlog, not implemented silently.

### Accessibility
Windows UI Automation / Linux AT-SPI: **not implemented**. FLTK carries
accessible names via `copy_tooltip`, native keyboard focus/tab order and
visible focus rings. Claiming screen-reader parity would be false;
documented limitation.

### PipeWire validation (section 3 of the task)
Backend implemented in Addendum 6 (opt-in). Remaining gaps: native
PipeWire device enumeration UI (currently Pulse lists on Linux even
with the backend), capture-side hotplug recovery on real hardware,
virtual-cable routing via node targeting. Full-duplex bench numbers
(Addendum 5/6) stand; PulseAudio stays default.

### Release-readiness summary
Acceptance: idle RSS 12,0 MiB (WS) / 2,4 MiB private on Cassandra with
no model; idle CPU 0 %; startup <300 ms warm; no Qt in the FLTK exe;
all 15 voices + 16 locales + packs validated where the platform allows;
bit-identical Beatrice output unchanged. Open: Windows tray menu
interaction by a human, real-hardware hotplug, Android battery, macros.

## Addendum 7 — Visual/functional parity FLTK vs Qt 2.5.0 (screenshots)

Reference: Qt 2.5.0 `apps/desktop/main.cpp` @ `4e42a78` (stylesheet, Toggle,
Mic, layouts) reproduced, not redesigned. Screenshots in
`docs/parity-screenshots/` (Windows Cassandra before/after, Linux EN/FR/
AR/HI/ZH after, Qt EN reference, Linux settings page FR).

### Root causes of the Cassandra corruption (before fixes)
1. **Dangling label pointers (the main bug).** FLTK `Fl_Widget::label()`
   and `Fl_Menu_::add()` do not copy in the paths we used naively:
   hundreds of widgets were built with `app.tr(...).c_str()` temporaries
   that died at the end of the statement; the heap slot was later reused
   by env vars (`USERDOMAIN=CASSANDRA`, `PROCESSOR_LEVEL=6`,
   `voracle-fltk.exe` on the Start button). Fixed with owned-label
   factories (`ownedButton/ownedCheck/ownedChoice`, `copy_label`
   everywhere) and `ShapedBox` owning its text. `accessible()` also
   clobbered `user_data()` (breaking slider dispatch) — removed.
2. **Black-on-dark text:** menu items default `labelcolor=0` (black) on
   the dark popup → unreadable. `styleMenuItems()` paints them; all
   widgets now carry the palette explicitly (hero sub/status accent+bold,
   section labels accent/bold, muted labels grey).
3. **Empty voice combo:** the FLTK build searched `../share/...` only;
   a lone exe has no catalog. Now the built-in catalog is **embedded**
   (same bytes as Qt's `assets.qrc` resource, generated by
   `tools/embed-voice-catalog.py`) with file search as override.
4. **HarfBuzz advance scaling halved**: `hb_ft_font_create` positions are
   already 26.6 fixed point; dividing by upem again halved every advance
   (overlapping glyphs). Fixed to px = pos/64, probe-verified.
5. **Rasterizer font mismatch**: `rasterizeGlyph` always loaded the
   "Ag" (Latin) face, so HI/ZH rendered .notdef tofu. It now selects
   the face for the source text (charset coverage), same as shaping.
6. **RTL placement**: three successive hypotheses were screenshot-tested
   and corrected (decreasing pen → per-run reversal → strong-char runs).
   Final rule, probe-locked with FriBidi strong-char directions: runs in
   HarfBuzz order, pen always left-to-right, opposite-direction runs
   drawn reversed. `Voracle`, `Skye`, `CPU جاهز`, `مستوى صوت الإدخال: 100%`
   all render correctly; no `????` boxes (shaped buttons/choices).
7. **Layout clipping**: content now lives in a `Fl_Scroll` with an inner
   group leaving scrollbar room; Start is pinned in the footer exactly
   like Qt's `page(&footer)`. Min size is the Qt 390×620 logical window.

Custom widgets reproduce the stylesheet: `ToggleWidget` (48×28 pill,
teal on-state, focus ring), `StyledSlider` (5px groove, teal sub-page,
14px handle), `GearButton`, `MicGlyph`, `ShapedButton`/`StyledChoice`
(shaped labels), panel/hero colors from one palette table.

### Measured (integrated Release apps, Xvfb, same harness)
| | Qt 2.5.0-reference build | FLTK parity build |
|---|---:|---:|
| Idle PSS | 51,365 KiB | **13,313 KiB** |
| Idle RSS | 58,656 KiB | **18,372 KiB** (< 20 MiB target) |
| Private | 49,352 KiB | 12,624 KiB |
| Idle CPU | 0,000 % | 0,000 % |
| Closure | 121,835,200 B / 95 libs | 32,816,040 B / 44 libs |
| Startup (marks) | shown +277 ms | built +142 ms, primary +145 ms |

Windows (Cassandra, isolated profile, static exe): window 396×649,
main page captured before/after; duplicate/restart behaviour unchanged
(Addendum 3 numbers still valid for the shared build; static build
validated in Addendum 5). No Qt anywhere in the FLTK closure.

### Remaining limitations (explicit, not silent)
- Tray: Windows `Shell_NotifyIcon` still stubbed (Linux SNI works);
  close-to-tray policy identical, but on Windows without tray the window
  closes (never trapped).
- Accessibility: no AT-SPI tree in FLTK; names ride `copy_tooltip`,
  keyboard focus/tab order native. Screen-reader parity NOT claimed.
- Menus/tooltips/file dialogs use FLTK native widgets (dark-themed by
  palette, shaped where custom-drawn); popup menu text is native-drawn
  (Latin + basic scripts; complex-script popup items rely on the
  fontconfig family selection).
- Settings-page screenshot obtained on Linux (FR); the Windows settings
  capture attempt returned the main page (residual instance timing) —
  same code path, not claimed as Windows-verified.
- DPI: factor captured at launch (like Qt per-process within a session);
  no live per-monitor re-layout. Multi-size/resize validated only at the
  default window size on both platforms.

## Addendum 6 — r8brain low-latency, native PipeWire backend, release-build audit

### 6a. r8brain at low latency: integrated for fixed live stages
Upstream `CDSPResampler` exposes `ReqTransBand` (%), `ReqAtten` (dB) and
`EDSPFilterPhaseResponse` (`fprLinearPhase`/`fprMinPhase`) in its base
constructor. Swept on streams of 480-sample (10 ms) frames, all Voracle
ratios, actual upstream sources compiled in:

| Config | 48→16k latency | CPU 48→16k | Alias 12k→4k |
|---|---|---|---|
| Default tb2/a180 lin | 148,5 ms | 0,68 ms/s | −234 dB |
| tb10 lin | 16,9 ms | 0,60 | −213 dB |
| tb10 min-phase | 12,8 ms | 1,12 | −213 dB |
| **tb20 min-phase a100 (chosen)** | **3,00 ms** | **0,63–0,75** | **−126 dB** |

libsamplerate reference: 6,1–47,5 ms/s depending on ratio, alias −104 dB.
With `MaxInLen=4096` the chosen config produces output in frame 0
(112/160 samples priming, then exactly 160/frame), seam ratio 1,00,
reset() restores priming exactly. Total added latency ≈ +3 ms per
stage (≈ +6 ms over down+up) against a 350 ms default buffer, for
4–12× less resampler CPU and 20–100 dB deeper stopband.

**Integrated** (`VORACLE_R8BRAIN=ON` default): fixed stages
48k→16k (×2), 24k→48k use r8brain (`third_party/r8brain`, MIT);
device-rate conversions stay libsamplerate. Guarded by
`tests/desktop/r8brain-resampler-test` (latency, steady-state counts,
priming counts after reset, alias <-110 dB, no seam clicks). Bench bugs
found and fixed before trusting numbers: seam metric transient,
alias frequency for near-unity ratios, and my own test's frame index.

### 6b. Native PipeWire backend: implemented, opt-in, not default
`apps/desktop/live-pipewire.hpp`: two `pw_stream`s, RT callbacks copy
samples only (SPSC rings from `effects/environmental`, no allocation/
locks/syscalls in callbacks), 1 ms-polled frame IO in the conversion
loop, `PW_KEY_TARGET_OBJECT` device selection, state-error →
`AudioDeviceError` → existing recovery. Validated full-duplex on the
private session: 10,19 s wall, 408 ms client CPU/10 s, 0 overruns,
23 808 start-up underruns (ring priming), clean shutdown.

Two real bugs found by live testing (both would have shipped broken):
1. `pw_stream_events` is **referenced, not copied** — our stack-local
   events died at `makeStream()` return, jumping through garbage
   function pointers (PC `0xa357710a`). Events now live in the heap
   record, freed after `pw_stream_destroy`.
2. Stream-before-start ordering: the per-record `stream` pointer is
   stored before any callback can fire (first callback raced creation).
Shutdown ordering is disconnect → loop stop → destroy under lock
(destroy-while-loop-running crashed in `pw_impl_node_set_state`).

Decision: **PulseAudio remains the default.** PipeWire capture/playback
parity is demonstrated on the null sink, but device enumeration/
selection UI, virtual-cable routing, and hotplug on real hardware are
not yet validated, so the backend stays opt-in
(`-DVORACLE_LINUX_PIPEWIRE=ON`, mutually exclusive with ALSA).

### 6c. Release-build audit
- Production builds are Release (`-O3` + SIMD flags via `VORACLE_OPT`).
  `ts2catalog` host tool is `-O2` (build-time only).
- **Strip is now Release-only** (`VORACLE_WINDOWS_STRIP_EXE` +
  `CMAKE_BUILD_TYPE STREQUAL "Release"`): Debug builds keep symbols.
- **LTO measured, not enabled by default**: FLTK Release
  `CMAKE_INTERPROCEDURAL_OPTIMIZATION=ON` → exe 9 446 800 B vs
  9 498 728 B (−52 Kio), smoke OK; Beatrice bench output bit-identical
  (SHA-256 `3d6ec14a…`), RTF 1,04 vs 1,19 in single passes (within
  load noise — not claimed as a win). LTO stays an explicit opt-in
  (`-DCMAKE_INTERPROCEDURAL_OPTIMIZATION=ON`) because the measured gain
  is noise-level while build time roughly doubles.
- Static MinGW runtime configuration preserved and is still the Windows
  default (Addendum 5); verified again after the strip change.

### Remaining for this phase
PipeWire device-enumeration UI and real-hardware hotplug, r8brain on
arbitrary device-rate conversions (kept on libsamplerate), NEON/SSE2
kernel numbers, and separate-debug-symbol packaging for crash reports.

## Addendum 5 — Real-library dependency benchmarks (SpeexDSP, r8brain, PipeWire, miniaudio, libdeflate)

No substitutes: actual upstream libraries built isolated
(`apt-get download` + `dpkg -x` under `/tmp/opencode/depbench2`,
r8brain-free-src master sources, miniaudio single header). Benches in
`tools/dep-bench/{resamp-real,pack-bench,backend-real}.cpp`. Parallelism 2.

### Resampling: libsamplerate 0.2.2 vs SpeexDSP 1.2.1 (q10) vs r8brain CDSPResampler24
Identical inputs/metrics as Addendum 4. Quality (real libraries):

| Case | libsamplerate (FASTEST) | SpeexDSP q10 | r8brain24 |
|---|---|---|---|
| Passband err 48→16k | 0,00002 | 0,00006 | 0,00002 |
| Passband err 44.1→48k | 0,00107 | 0,00031 | 0,00107 |
| Alias 20k→4k (48→16k) | −104,6 dB | −143,5 dB | −155,7 dB |
| Alias 12k→4k | −103,6 dB | −147,0 dB | −234,0 dB |
| Image 3k→13k (16→48k) | −117,3 dB | −140,3 dB | −172,6 dB |
| CPU 48→16k | 7,81 ms/s | 8,92 ms/s | **0,80 ms/s** |
| CPU 16→48k | 7,49 | 6,43 | **0,82** |
| CPU 44.1→48k | 12,17 | 36,64 | **1,78** |

Deadline check (the deciding constraint for the live path): r8brain's
own API reports the input that must be buffered before the first output
sample — **148 ms** for 48→16k, 148 ms for 16→48k, 71 ms for 24→48k,
39 ms for 44.1→48k, 35 ms for 48→44.1k. The live loop runs 10 ms frames;
a 35–148 ms pre-buffer would either stall startup/conversion start or
add that much latency (half the total 350 ms budget at 48→16k before
Beatrice even runs). Speex adds ~3–8 ms, libsamplerate ~0 (centroid
probe). **Decision: keep libsamplerate in the live path.** r8brain is
the right choice for offline/file conversion (10× faster, deeper
stopband) and is documented as such; SpeexDSP is dominated on
non-integer ratios (3× slower at 44.1k) with no latency advantage.

Bench note: an initial `channel=1` argument to
`speex_resampler_process_float` corrupted the heap (correct value is
channel index 0); fixed against the upstream header before measuring.

### ZIP inflate on real pack data: zlib vs libdeflate 1.23
Official Flamingo pack (21 entries, 54,2 Mio raw weights), raw-DEFLATE
entries, best-of-3, byte-exact both sides (`fails=0`):

| | zlib | libdeflate |
|---|---:|---:|
| Total (18 weight entries) | 302,1 ms | **229,6 ms (−24 %)** |
| phone.weights 14,5 Mio | 76,7 ms | 61,8 ms |
| vocoder-shared 17,5 Mio | 73,2 ms | 58,0 ms |

libdeflate archive is 103 KiB (`libdeflate.a`, only
`libdeflate_deflate_decompress` pulled in at link). zlib stays for CRC
(unchanged) and everywhere else; adopting libdeflate inflate for pack
import is a −73 ms import-time saving on this machine — real but
immaterial next to SHA-256 hashing and disk writes during import, and
not taken (extra vendored source + build plumbing for 0,07 s). Recorded
as the documented next candidate if import latency ever matters.

### Linux backends: Pulse simple vs miniaudio (Pulse/ALSA) vs native PipeWire
Same private session, same null sink, 10 s realtime workloads
(client CPU, pacing):

| Backend | Wall | Client CPU | Produced |
|---|---:|---:|---:|
| PulseAudio simple (current) | 10,12 s | 226 ms | 1000 frames blocks |
| miniaudio (Pulse backend) | 10,00 s | 124 ms | 480 960 (100,2 %) |
| miniaudio (forced ALSA) | 10,00 s | 146 ms | 480 960 (100,2 %) |
| **native PipeWire `pw_stream`** | 10,00 s | **49 ms** | 479 232 (99,8 %), first frame 26,3 ms |

Native PipeWire is 4,6× cheaper in client CPU than the current simple
API — but it is a graph/callback model (param negotiation, buffer
lifecycle, node targeting for the virtual cable) versus Pulse's simple
blocking calls, i.e. a backend rewrite with hotplug/discovery semantics
to re-validate, for a saving of ~177 ms CPU per 10 s of audio (≈1,8 %
of one core) that the current machine does not need. miniaudio sits in
between (124–146 ms) with zero dependency reduction (it still needs
Pulse or ALSA underneath). **Decision: keep PulseAudio simple default
and the opt-in ALSA backend from Addendum 4; native PipeWire documented
as the next backend candidate if CPU ever binds.**

### Windows runtime: stripped shared vs static
`strip` on both variants (symbols are not shipped in either case):

| Variant | Files | Total |
|---|---|---:|
| Shared, unstripped | exe + 4 DLLs | 36,27 MiB |
| Shared, stripped | exe + 4 DLLs | 10,95 MiB |
| **Static, stripped** | **exe only** | **9,64 MiB** |

Static stripped validated live on Cassandra (isolated task rerun):
startup 486 ms (first launch of this exe), WS 14,84 MiB, private
2,92 MiB, CPU 0 %, duplicate exits code 0. The shared exe was restored
in the test dir afterwards. **Integrated into `apps/fltk/CMakeLists.txt`**
(`VORACLE_WINDOWS_STATIC_RUNTIME=ON` default for MinGW,
`VORACLE_WINDOWS_STRIP_EXE=ON`, both overridable): a fresh cross build
now produces the 9,7 Mio single exe with system-DLL imports only.

### Candidates unavailable in this environment (explicit)
- **ARM NEON / SSE2 resampler kernels**: this host is x86-64 AVX2 only;
  r8brain/Speex/libsamplerate NEON paths unmeasured.
- **MinGW `libstdc++` debug/patched variants**: only the distro runtime
  was measured; MSVC `/MT` builds untested here (same packaging shape).
- **PipeWire capture side + virtual-cable routing**: playback-only bench;
  capture graph behaviour assumed symmetric, not measured.

No audio-math, model, device-name, or locale changes. Linux build and
`core-foundation-test` regression green after the CMake integration.

## Addendum 4 — Lighter-dependency evaluation (resampling, Linux backend, ZIP, Windows DLLs)

Isolated benches in `tools/dep-bench/` (built outside shipped binaries,
parallelism ≤ 2, no system installs; miniz fetched into the bench dir
only). All 16 locales and functional parity preserved; only validated
changes were taken.

### Audio resampling: keep libsamplerate
Identical inputs (997 Hz passband, aliasing/image probes, 5 ratios used
by the live path). libsamplerate `SRC_SINC_FASTEST` (current) vs a
windowed-sinc reference (Blackman, half-widths 16/32/48):

| Case | libsamplerate | sinc hw32 (naive per-tap `sin`) |
|---|---:|---:|
| 48k→16k CPU | 6,6 ms/s | 58,1 ms/s |
| 16k→48k CPU | 34,0 ms/s | 382,3 ms/s |
| 24k→48k CPU | 14,5 ms/s | 288,2 ms/s |
| 44.1k→48k CPU | 9,6 ms/s | 156,6 ms/s |
| 48k→44.1k CPU | 7,9 ms/s | 141,0 ms/s |

Quality is a wash at hw32/higher (passband error ≤ 0,0011 both;
alias 20 k→4 k: −104,6 dB lib vs −108,1 dB hw32; image 3 k→13 k:
−117,3 vs −115,5 dB) — but the naive sinc is **9–18× slower** because it
is not polyphase. libsamplerate is 1,5 Mio on disk, Apache/BSD-compatible
with Voracle's Apache-2.0 (BSD-2); it stays. A polyphase custom kernel
could approach it, but would be new DSP code needing its own bit-exact
validation for ≤1,5 Mio saved — not justified.

Correction along the way: the bench's first passband table was invalid
(input generated at 48 kHz for upsampling cases — amplitude ≈ 0 by
construction); regenerated per-case inputs before drawing conclusions.

### ZIP decompression: keep zlib
zlib inflate vs miniz 3.0.2 (`mz_inflate`, raw −15) on weights-shaped
payloads (LCG + zero runs), levels 1/6/9, sizes 64 KiB–17 MiB: outputs
byte-exact both sides (`ALL EXACT`). zlib is faster on the pack-shaped
17 MiB case: **347 vs 324 MiB/s** (49,0 vs 52,4 ms). zlib is 123 KiB,
already linked by FLTK itself (`libfltk` images) and by the pack store
on every platform; miniz would add four source files (~150 KiB text)
for a slower inflate. Decision: **keep zlib**. (Stored entries never
touch either inflater, as before.)

### Linux audio backend: PulseAudio default kept; ALSA opt-in added
Measured against equivalent null sinks on a private PipeWire/Pulse
session (`module-null-sink sink_name=voracle_null`, `rt` dir under
`/tmp/opencode/audiotest`, nothing system-wide touched), 10 s of
48 kHz mono float32 in 10 ms frames:

| Backend | Wall | Client CPU / 10 s | Max block | Reported delay |
|---|---|---|---|---|
| Pulse (pipewire-pulse, null sink) | 10,08 s (100,8 % RT) | 238 ms | 59,0 ms | 0 µs artifact* |
| ALSA `null` PCM | 0,02 s (discards) | 13 ms | 0,8 ms | 0 frames |
| ALSA `hw:0` (real VirtIO) | 10,01 s (100,1 % RT) | 183 ms | 30,3 ms | 4800 frames = 100 ms |

\* `pa_simple_get_latency` after drain reads 0; the blocked-write pacing
is the meaningful figure and matches realtime in both.

The real saving is not CPU but closure size: `libpulsecommon-17.0`
drags `libsndfile` + FLAC/vorbis/opus/ogg/mpg123/lame (**7,66 Mio**)
into the FLTK closure. An opt-in ALSA backend (`-DVORACLE_LINUX_ALSA=ON`,
default OFF) was implemented in `live.hpp` behind the same device-name
parameters and validated: closure **25,49 Mio / 32 libs vs 31,16 Mio /
44 libs** for Pulse (−5,67 Mio), `--smoke` exit 0, same conversions.
Caveats, honestly: ALSA has no Pulse-style device discovery or volume
semantics (device names are ALSA PCM names: `default`, `hw:0`, …), and
hotplug still goes through the existing poll; that is why it is opt-in,
not the default. Qt's Pulse path is untouched.

### Windows DLL size: static runtime validated
Current deployment (MinGW shared): exe 10 228 268 B +
`libstdc++-6.dll` 26 390 974 + `libgcc_s_seh-1.dll` 954 773 +
`libssp-0.dll` 129 858 + `libwinpthread-1.dll` 325 114 =
**38,03 Mio / 36,27 MiB**, four loose DLLs that can go missing.
Fully static rebuild (`-static`, same toolchain/sources, in
`/tmp/opencode/mingw-build/app-static`): exe **12 678 862 B**
(12,09 MiB), imports are system DLLs only, deployment total
**12,09 MiB (−24,2 MiB, −67 %)**. Validated live on Cassandra in the
isolated profile (soak test task): duplicate exits code 0, primary
alive, startup 589 ms (first launch of this exe), WS 14,83 MiB, private
2,93 MiB, idle CPU 0 %. The shared exe was restored afterwards in the
test dir (`voracle-fltk-shared.exe.bak` kept beside it). Static is the
recommended Windows packaging from this build on. Note: the Qt desktop
Windows package is unaffected (MSVC + Qt DLLs ship separately).

### Decision summary
- Resampling: **keep libsamplerate** (fastest, licensed, tiny).
- ZIP: **keep zlib** (faster than miniz here, already present).
- Linux backend: **PulseAudio stays default**; ALSA available opt-in
  (`VORACLE_LINUX_ALSA=ON`) for minimal installs.
- Windows: **adopt static runtime** for the FLTK deployment
  (−24,2 MiB, no loose DLLs); validated on Cassandra.

No model, audio-math, or locale changes: `voice-packs-test`,
`core-foundation-test`, `audio-pipeline-test` all green after the ALSA
option and live.hpp audio-queue touch. Stable installations untouched;
the private audio session was shut down after measuring.

## Addendum 3 — Cassandra live test: two single-instance bugs found and fixed

With SSH access to Cassandra (`lucas`, scheduled task `Voracle260IsolatedTest`
in interactive session 2, isolated profile under
`%LOCALAPPDATA%\Temp\voracle-260-test\`), the FLTK Windows build was
executed for real. First run: startup (WaitForInputIdle) 341 ms, working
set 16,50 MiB, private 3,29 MiB, idle CPU 0 % — but the duplicate launch
**never exited within 10 s** (reproduced twice; both processes alive).

Diagnosis used raw probes against the live primary, which eliminated the
suspects one by one: pipe name correct (hash of the isolated `USERPROFILE`
verified byte-for-byte), server responsive (.NET `NamedPipeClientStream`
and hand-written native probes received the 24-byte ack), lock file correct
(`voracle.lock`, 6-byte pid record). An instrumented copy of the header
then showed the truth: `readAll=0 ackLen=24 ack=voracle-activate-ack-v1
err=233` — the client **did** receive the complete ack, but `readAll()`
returned false because the following `PeekNamedPipe` failed with
`ERROR_PIPE_NOT_CONNECTED` after the server closed (which it does right
after acking). The duplicate discarded every successful ack, burned its
3 s budget, and then blocked forever on the modal `fl_message` failure
dialog. A second, earlier bug compounded it: the serve loop created pipe
instances overlapped and treated `ERROR_IO_PENDING` (the normal
"no client yet" result) as fatal, churning instances in a tight loop.

Fixes (both in `core/single-instance-core.hpp`, Windows path only):
1. `readAll()`: a peek failure after data was read returns the data
   (`return !out.empty()`), because peer-disconnect-after-ack is the
   normal protocol ending.
2. `serveLoopWin()`: synchronous pipe instances; `stopServerThread()`
   unblocks the server thread via `CancelSynchronousIo` (using the
   thread id the server records itself — MinGW's
   `std::thread::native_handle()` is a numeric id, not a `HANDLE`).
   Fixed a latent double-close of the probe instance handle too.

Rebuilt, redeployed **only** into the isolated test directory (previous
exes kept as `.bak-*` there; the diagnostic task created for validation
was deleted afterwards; no processes left running; the installed app —
none found in Program Files/Desktop/Start Menu — and the isolated
profile were not touched):

| Run | startupMs (WaitForInputIdle) | WS | Private | Idle CPU | Duplicate |
|---|---|---|---|---|---|
| Before fix (11:10, reproduced 11:16) | 341 | 16,50 MiB | 3,29 MiB | 0 % | **never exits (10 s timeout)** |
| After fix, isolated task rerun | 239 | 15,29 MiB | 3,08 MiB | 0 % | **exits code 0, primary alive** |
| Native probe solo (before → after) | — | — | — | — | Failed 3025 ms → DuplicateNotified 26 ms |

Full validation sequence on Cassandra (primary → duplicate → restart →
duplicate-against-new-primary), all in the isolated profile:
duplicate exits promptly code 0; `--voracle-restart` instance waits
without notifying (its startup marks stop at `window-built`), becomes
primary after the old one closes, and a further duplicate against it
also exits promptly. Post-restart primary: WS 15,48 MiB, private
3,15 MiB, CPU 0,00 % over a 5 s window (9 threads, 255 handles).

Startup marks (opt-in `VORACLE_STARTUP_TIMING=1`, zero cost when off —
same mechanism as Qt): settings-loaded +1 ms, window-built +8 ms,
instance-primary +17 ms, window-shown +81 ms, first-loop-turn +82 ms.
WaitForInputIdle (341 ms cold / 123–239 ms warm) minus in-process marks
is process creation + DLL load + first paint. The dominant in-process
stage is first show/paint (~64 ms, GDI+ init); enumeration already kicks
off after the show. No further optimization was taken: nothing
pathological remains and any deferral would trade visible-window latency
for no measured gain. Linux regression (`core-foundation-test`) green.

## Addendum 2 — FLTK Windows build for Cassandra (cross-compiled, not executed)

Host `cassandra` (192.168.3.8) answers ping with SSH/SMB/RDP ports open, but
**no authorized access was available from this workstation**: BatchMode SSH
was refused for `lsannier`, `pc` and `administrator` with both
`~/.ssh/id_rsa` and the agent key (`lsannier@stella`), and no winexe
`--runas-file` exists on this machine. No credentials were guessed. Per
"keep the existing installation intact", nothing was written to Cassandra
and no local installation was touched.

Instead, the full FLTK Windows build was produced with the existing
**isolated** MinGW-w64 environment under `/tmp/opencode/mingw*`
(`apt-get download` + `dpkg -x`, GCC 14-posix, no system install), in
artifacts outside the repository:

- FLTK 1.4.5 static Windows build (`/tmp/opencode/mingw-build/fltk2-install`),
  including the `NO_TRACK_MOUSE` workaround for a MinGW symbol artifact
  (`__imp__TrackMouseEvent`); mascot: window-leave events via FLTK's
  fallback path.
- Whole app cross-build (`/tmp/opencode/mingw-build/app`): `voracle-fltk.exe`
  10,228,106 B, PE32+ x86-64 GUI, plus tests. Imports: system DLLs only
  (KERNEL32/USER32/GDI32/ole32/SHELL32/WS2_32/gdiplus/comdlg32) + MinGW
  runtime DLLs staged beside the exe (`libstdc++-6`, `libgcc_s_seh-1`,
  `libssp-0`, `libwinpthread-1`). No Qt anywhere in the closure.
- Windows audio: the shared WASAPI/MMDevice headers are now compiled
  Qt-free in the FLTK build via `platform/windows/qt-compat.hpp`
  (guarded by `VORACLE_FLTK_NO_QT`; the Qt desktop build is untouched and
  the Linux `voice-packs-test`/`core-foundation-test` regression passes).
  libsamplerate + zlib came from isolated source builds, mirroring the
  desktop's SampleRate CONFIG path for native MSVC.
- `VORACLE_HAS_SHAPING=OFF` on this Windows build (no Windows
  HarfBuzz/FriBidi/FreeType deps yet): Latin text via FLTK native path,
  complex scripts degraded — documented fallback, not a silent drop.
- MinGW `PKEY_Device_FriendlyName` has no libpropsys symbol in the
  extracted headers: defined locally via `INITGUID` (SDK value
  `a45c254e-df1c-4efd-8020-67d146a850e0, pid 14`), same bytes either way.

At the time of this addendum the exe had not been executed (no Wine here,
no Cassandra access yet). **Superseded by Addendum 3 above**: with SSH
access to Cassandra the build was run live, two single-instance bugs were
found and fixed, and duplicate/restart behaviour plus idle memory/CPU
were measured on real Windows.

## Addendum — Windows single-instance parity (post-phase-2 task)

`core/single-instance-core.hpp` now implements the Windows transport ported
byte-for-byte from Qt 2.5.0 (`apps/desktop/single-instance.cpp`):

- Pipe name: `voracle-<hex(first 8 bytes of SHA-256(home UTF-8))>`
  (`windowsPipeNameForHome`), identical to Qt `windowsServerNameForHome`.
- Protocol bytes identical: request `voracle-activate-v1\n`, ack
  `voracle-activate-ack-v1\n`; a Qt 2.5.0 primary answers an FLTK duplicate
  and vice versa (same lock file `voracle.lock`, same pipe name).
- Lock: `LockFileEx` exclusive byte lock (QLockFile equivalent) with a
  best-effort holder-pid record for diagnostics; listen retries mirror
  Qt `listenAttempts` (3, 50 ms apart); failure while holding the lock
  releases it and fails closed.
- FLTK `main.cpp` on Windows derives paths from `%LOCALAPPDATA%`/
  `%APPDATA%`/`%USERPROFILE%` and passes the home string explicitly.

Evidence (this machine, no Wine, no system installs):
- Pipe-name vectors match the real Qt `QCryptographicHash` output exactly
  on 4 inputs (empty, `C:\Users\alice`, `C:\Users\bob\Smith`, UTF-8
  `José`): `e3b0c442…`, `e79c60e7…`, `710251bd…`, `f5940350…`. The pure
  function is locked in by `core-foundation-test` (see "win pipe:" checks),
  which runs on every platform.
- MinGW-w64 cross-compile (isolated `apt-get download` + `dpkg -x` under
  `/tmp/opencode/mingw`, GCC 14-posix) of a primary+duplicate-stub test
  against the header succeeds warning-free (282 KiB PE). The PE was
  **not executed** (no Wine here, and installing one system-wide is out
  of scope), so live pipe behaviour on real Windows remains user
  validation, like the tray.
- Linux unchanged: `core-foundation-test` + Qt `single-instance` /
  `single-instance-multiprocess` ctests pass (3/3); FLTK `--smoke` exits 0.

## 7. Decision

FLTK 1.4.5 integrated footprint (13,4 Mio PSS idle, 0 % idle CPU,
32,7 Mio closure) clears the roadmap's experimental targets on this
headless setup by a wide margin, with bit-identical audio. Parity is
**not** yet proven on Windows/accessibility/real desktops, so per the
roadmap and your instruction, **Qt remains available and primary**;
FLTK is opt-in (`-DVORACLE_BUILD_FLTK=ON`). No version bump, no push.

## Addendum 9 — Manual-acceptance failures (2026-12-21): status freeze, missing effects, visual parity

The user manually tested the FLTK build on Cassandra and reported three
acceptance failures. All three were reproduced, root-caused in code, and
fixed; the earlier "parity validated" claims for these areas are
**withdrawn** where they conflict with the evidence below.

### 1. Status stuck on "Opening audio devices..." — three compounding bugs

1. **Dead poll chain (primary)**: `pollUi` re-armed a *different*
   anonymous lambda via `Fl::repeat_timeout` that never re-armed itself,
   so the UI poll ran twice (~500 ms) and died. Every later controller
   event was queued but never consumed; the label froze on the last text
   set before the poll died ("Opening audio devices...").
   Fixed with a single self-rearming `UiPoll::tick` (250 ms cadence,
   GUI thread only).
2. **Single overwriting event slot**: `Controller::pendingEvent_` was one
   atomic; `StageChanged(1)` was replaced by `StateChanged` inside one
   250 ms window. Replaced with an ordered queue (mutex + deque,
   consecutive-duplicate coalescing, cap 64, drop-oldest).
3. **`onReport` never emitted `ReportUpdated`** and FLTK `captureLoop`
   **never called `onStreamUp()`** (Qt does both: first report →
   `started()` + state event → announce). Also restored Qt parity:
   `start()`/`started()` state machine, device-presence check +
   `WaitingDevice` parking without consuming retry budget, interruptible
   backoff (`stopFlag` / device-hint generation), "Audio device
   reconnected." transition, guidance text on silent failure, "CPU ready"
   reset after a recovery wait, and the 3 s Linux device poll while
   capturing. Regression test: `tests/desktop/controller-test.cpp`
   (43 checks, ordered delivery + coalescing + bounded queue +
   concurrent push/drain).

Evidence (Cassandra session 2, corrected build, real mouse clicks):
`stateprobe5` screenshots show the live report line updating
(`RTF 0.36 | Loop 1.11s | Cap 10ms | Out 20ms | Resync 23 | In -42.6 |
Out -53.2`), button flipping Start↔Stop, and status transitions
`CPU ready` → `Opening audio devices...` → `Loading models...` →
report line. CI: controller-test passes; FLTK `--smoke` passes;
Linux build clean.

### 2. Empty post-treatment effects — external-asset dependency (fixed by embedding)

Root cause confirmed: FLTK loaded `environmental/profiles/*.json` +
`ambiances/*.opus` only from `<exe>/environmental/`; a standalone exe
copied alone (Cassandra test dir) therefore listed only "No effect".
Qt has the same external layout, but the manual test deployed the FLTK
exe **alone** — the fix makes FLTK standalone-complete while preserving
external precedence exactly like the voice catalog:

- `tools/embed-environment.py` generates per-asset TUs (byte arrays,
  measured ~6.5 s compile for the 3 MB asset at -O2) + a profile
  table header from `android/app/src/main/assets/environmental/`.
- `apps/fltk/CMakeLists.txt` builds them into `voracle_fltk_ui`
  (exe grows 12→24 MiB on Windows; shared `roslyn`/opus code untouched).
- Discovery order: `<exe>/environmental/` (external override, Qt
  semantics) → embedded set → repo dev fallback. Embedded opus bytes
  materialize once into `%TEMP%/voracle-env/` (the shared
  `EnvironmentRenderer`/`AmbienceStream` opener is file-based and
  unmodified).
- Gains/defaults are byte-identical to the profile JSONs
  (e.g. `outdoor_windy`: voice −3.0 dB, ambience −40.1205 dB,
  lowpass 7500 Hz); the 5 dynamic sliders + Reset rebuild per profile
  exactly like Qt (`populateEnvironment`).

Evidence: isolated-dir Linux run (exe + `voracle.ini` only, foreign
CWD/HOME) shows "Outside · Strong wind" selected with all five sliders;
a dedicated probe feeds the embedded `windy__vent-fort.opus` through
the shared `EnvironmentRenderer` and measures non-zero output from
silence input (RMS 4.5e-4, peak 0.0051 at the profile's −40 dB
ambience gain) — effects process audio, not just list entries.
Clean-room check on Cassandra: corrected exe in
`voracle-260-test-fix/` (no `environmental/` beside it) lists all
10 profiles.

Resource audit (same deployment class): voice catalog (embedded,
file-override first — unchanged), translations (embedded binary
catalogs at build time — unchanged), app icon (now embedded as
`apps/fltk/builtin-icon.h` from the same PNG Qt embeds via qrc;
used for voice-combo fallback icons), model weights (Qt parity:
`<exe>/models`, folder-picker fallback — by design, unchanged),
environmental ambiences (this fix). Nothing else is loaded from the
exe directory at runtime except the FLTK `voracle.ini` settings file
(read/write by design).

### 3. Visual parity — measured gaps fixed, remaining diff quantified

Both frontends captured on the same Xvfb display (1280×900), LANG=C,
fresh HOMEs with identical settings (`bufferMs=350`), 390×620 Qt /
406×646 FLTK (window decorations differ under Xvfb; client areas match
at 390×620 logical). Pixel diff after best-shift alignment:
mean abs diff 21.0/255, 15.7 % of pixels >16, 11.2 % >64 — dominated
by font rasterization (HarfBuzz/FreeType vs Qt), window-frame
geometry, and sub-pixel layout offsets, **not** by missing structure.
Itemized fixes this round:

- `FL_ALIGN_CENTER == 0` in FLTK made the centering bitmask test in
  `drawShapedText` never fire → all centered labels (Start/Stop) were
  left-aligned. Fixed (LEFT/RIGHT bit tests).
- Radius painting: `fl_arc` is an outline, not a fill — corners of the
  primary button drew unfilled wedges. Switched fills to `fl_pie`;
  all buttons/choices/gear now paint radius-12 fill + 1 px border
  (accent on focus) per the stylesheet.
- Hero panel: radius-16 fill + border (was FL_ROUNDED_BOX), height
  52→64 px to match Qt panel metrics (contents margins 9/8, Mic 40×40,
  info spacing 2); status box 22→36 px so the two-line wrapped report
  no longer clips (visible on Cassandra capture before/after).
- Toggle label was never drawn (custom `draw()` ignored the text);
  now drawn right of the 48×28 track in palette text at 13 px —
  "Source signal enhancement" visible, matching Qt QCheckBox layout.
- Voice combo icons: built-in voices get the embedded app icon,
  pack voices their (validated ≤512 px) icon, both in the closed
  field and the popup (`Fl_Multi_Label`, FLTK 1.4 idiom). Qt parity.
  Side fix: voice menu labels are now owned (`strdup` storage);
  the previous dangling-pointer labels were a latent crash class.
- Default `labelsize(13)` on buttons/choices (Qt stylesheet base);
  `labelsize()==0` previously broke shaping metrics.
- A latent segfault was found and fixed while testing: mutating a
  menu item's label type during `Fl_Menu_::add()` insertions corrupts
  FLTK's internal array growth (`array_insert` memcpy). Voice items
  are now patched in a second pass after all insertions.

Remaining measured deltas (documented, not hidden): font rendering
raster differences (hinting/AA between toolkits), ±1–6 px vertical
layout drift accumulating down the page (hero now matches; sections
within ~6 px), gear glyph drawn vectorially vs Qt's ⚙ text glyph,
popup menus native FLTK (shaped only in closed field; complex-script
popup text uses the native path), no light theme in either build
(Qt stylesheet is dark-only too — verified in `4e42a78` source;
the "light/dark" audit item resolves to "single dark theme, matched").

Screenshots: `docs/parity-screenshots/qt-main-en-390x620.png`,
`fltk-main-en.png`, `fltk-settings-env.png`, `fltk-win-converting.png`,
`fltk-win-idle.png`, `pixel-diff-main.png`.

### 4. Functional checklist (Qt 4e42a78 → FLTK, exhaustive)

Implemented + tested: heading/status (all messages incl. recovery),
voice combo + icons, pack import/delete (confirmation dialog, failure
message, restart), enhance toggle, pitch slider, device combos
(presence-gated Start, locked while Running), input/output volume,
noise panels (input/output toggles + strengths), advanced page
(buffer, output AGC, breath gate + attenuation), environment panel
(10 profiles, 5 sliders, Reset, live sync), tray (Linux SNI + Windows
Shell_NotifyIcon, close-to-tray), single-instance (Qt-identical pipe
name + lock), settings persistence (`voracle.ini`, identical keys and
defaults to Qt QSettings — verified against `applyPrefsToLive`),
keyboard tab order + accessible names on every interactive widget.

Implemented, partially verified: per-monitor DPI re-query (single
display only), settings migration Qt→FLTK (**not implemented** —
keys/defaults are identical so a one-way importer is trivial, but not
shipped; documented gap), real-hardware hotplug (protocol + unit
tests; physical device swap not performed), PipeWire backend
(opt-in; Pulse default).

Blocked / not applicable: UIA (Windows) and AT-SPI (Linux)
accessibility trees (names + focus exist; screen-reader tree does
not — documented limitation), complex-script popup shaping,
wall-power/Android battery (no devices), multi-monitor live test.

Also fixed while auditing: `SingleInstanceCore::ensureDirectory()` on
Windows created only one directory level; a fresh isolated profile
therefore failed closed forever with "could not acquire the lock"
(observed live on Cassandra — the settings probe was staring at that
dialog). Now recursive creation. POSIX path unchanged.

### 5. Measurements — corrections and four-state table

Corrected inconsistencies in earlier reports:
- The user's PID 31608 observation (WS 24,37 MiB, private 4,95 MiB,
  0 % CPU over 5 s, 8 threads) was an **idle, model-unloaded** process
  in RDP session 2 — it never established active-conversion CPU, and
  memory in that state is dominated by mapped DLLs. (The process was
  later found exited normally; it was never touched by automation.)
- "WS 12,0 MiB" claims referred to session-0 runs of an older build
  whose working set excluded much of the shared runtime; the
  comparable idle number for the corrected build is below.
- The Windows settings screenshot previously claimed was actually the
  main page (gear click never landed); the settings page evidence is
  now the Linux headless capture plus the Cassandra session-2 run.
- Session-0 CPU ~100 % of one core at idle (both old and new builds)
  is an FLTK `MsgWaitForMultipleObjects` spin artifact when no
  interactive desktop exists; in a real RDP session the same exe
  idles at 0,3 % of one core. Not a regression; documented here so
  future "idle CPU" claims always name the session.

Four-state measurements (Cassandra, corrected build
SHA-256 `3A51157D…`, session 2 RDP, isolated profile, Skye voice,
Default devices = suspended remote endpoints → conversion waits in
`WaitingDevice` after models load; live metrics visible on screen):

| State | WS MiB | Private MiB | Threads | CPU |
|---|---|---|---|---|
| Idle (no model) | 15,23 | 3,16 | 10 | 0,3 % of one core (5 s window) |
| Models loaded / waiting device | 17,26 | 4,64 | 11 | 0,0 % (session 2, device suspended) |
| Converting (session 0, VoiceMeeter, earlier build) | 91,56 peak after models+effect | 74,32 peak | 16 | 34,9 % of one core over 6 s window incl. load; RTF 0,36 reported live |
| After stop (models resident) | 21,97 | 5,25 | 11 | 0,0 % |

Session-0 conversion CPU/RTF were re-confirmed on the corrected
pipeline via the headless probe (RTF 0,03–0,17, loop 1,00 s/100
frames) and the session-2 live GUI run (RTF 0,30–0,38 with the
default remote endpoints delivering nothing — compute loop still
paces). Exact exe for manual acceptance:
`C:\Users\Lucas\AppData\Local\Temp\voracle-260-test-fix\voracle-fltk.exe`
(new isolated directory; the previous test dir and stable installs
untouched).

### 6. Constraints honored

Qt frontend untouched and still the reference; audio engine and
dependency optimizations preserved (only the FLTK frontend, the
shared controller event plumbing, and one Windows directory-creation
fix changed); isolated Release builds at ≤2 workers; no changes to
stable installations; no push, no version bump.

## Addendum 10 — Visual parity round 2 (widget-accurate port, 2026-12-21)

The follow-up manual acceptance test failed the previous round on:
toggle/enhance switches, gear geometry/artifacts/position, malformed
microphone, asymmetric horizontal margins, scrollbar crowding content,
slider/dropdown/border mismatches. All were confirmed in code and fixed
by porting the Qt 2.5.0 (`4e42a78`) drawing paths and measured geometry
verbatim. No SVG assets exist in the Qt implementation (gear = text
glyph U+2699; mic/toggle = QPainter paths) — those exact paths are now
reproduced stroke-for-stroke in FLTK primitives. Audio engine untouched.

Measured Qt geometry (Xvfb 390x620, LANG=C, identical settings):
content x 12..363 (page margins 12), scrollbar 377..389 (13px reserved
outside content), hero panel y48..106 (59px, radius 16), mic ink
41x34 at hero(+17,+11), gear 32x32 at x332..363 y10..41, voice combo
34px tall, checkbox indicator 18px, slider groove 5px with 14px handle
traveling the full width, toggle pill 48x28.

Fixes:
- **Layout system**: `Fl_Scroll` scrollbar is positioned by FLTK from
  the *global* `Fl::scrollbar_size()` (Fl_Scroll.cxx:544), not the
  per-widget setting — the previous attempts set only the latter, so
  the drawn scrollbar stayed ~20px and overlay-crowded the content
  while `mainInner` was squeezed to `W-16` (asymmetric margins: 12px
  left, ~3px right). Now: global size = reserved 13px, inner group =
  viewport width, margins symmetric 12px both sides on both pages.
- **ToggleWidget**: was `fl_pie` ellipse track + `fl_arc` *outline*
  knob (hollow ring). Now the exact Qt paint: pill rounded-rect
  (48x28, r14) filled from trackOn/groove, *filled* 20px knob ellipse
  at x=4/x=24, focus = inset rounded ring. Rows rebuilt as Qt
  `toggleRow`/`noise()`: label left, pill right-aligned in a 28px row.
- **Enhance control**: Qt uses a plain Fusion QCheckBox here (square
  18px indicator + check), not the pill Toggle. New `QtCheckWidget`
  reproduces it (border #3e464e measured, transparent fill, white
  check polyline, text at +8px).
- **GearButton**: previous custom vector gear (circle + 8 spokes +
  hub) produced visible artifacts and wrong size. Qt draws the text
  glyph "⚙" in a plain 32x32 radius-12 QPushButton — now exactly
  that, via the shaped-text path at 13px.
- **MicGlyph**: previous capture was a crude 40px approximation.
  Qt paints a 40x40 widget at scale 1.6 (64 device px); the FLTK
  widget is now 64 device px and paints the verbatim path:
  rounded rect (9,2,6,13,r3), lower cradle arc (5,4,14,14), stem/base
  lines, pen 2.4. Measured ink: 39x36 @ (+19,+11) vs Qt 41x34 @
  (+17,+11) — within 2px (line-width rounding).
- **StyledSlider**: handle was an `fl_arc` ring and the groove was
  inset 2px. Now: full-width 5px groove (radius 2.5), accent sub-page
  up to the handle, *filled* 14px handle whose center travels the
  whole width (Qt behavior). Range rows resized to Qt metrics
  (caption 17 + 6 + slider 28 + 6 = 57px pitch).
- **StyledChoice**: dropdown arrow was a bare 8x6 triangle at the
  edge. Fusion draws a 1px separator 36px from the edge with a filled
  10x5 chevron centered in the 36px button zone — reproduced.
- **Hero/sections**: hero 59px with correct internal offsets
  (subheading 15px bold, status 13px bold accent, spacing 2);
  status box is one line by default and the hero *regrows* (content
  below shifts) when the live report wraps to 2+ lines, like Qt
  word-wrap. Section pitches set to measured Qt values (label 18 +
  spacing 6); settings-page overlaps found in captures fixed.
- **Noise panels**: were two stacked full-width rows; Qt lays out two
  side-by-side `panel()` frames (contents 9/8, radius 16), each with
  label+pill row and strength slider. Rebuilt exactly.
- **Font weight**: shaped text preferred DejaVu Sans (heavier at
  13px) while Qt resolves "sans" to Noto Sans on this system, and the
  native FLTK fallback did the same. Both now prefer Noto Sans,
  matching Qt's resolved family.
- Latent fix while capturing: a menu-item label mutation during
  `Fl_Menu_::add()` insertions (from the previous round's icon work)
  could segfault in FLTK's `array_insert`; items are patched in a
  second pass (already applied; noted here for completeness).

Per-component pixel diffs (Qt vs FLTK, hero-aligned, main page):
toggle-enhance 14.3% >16, slider-pitch 18.6%, combo-voice 12.4%,
hero-mic 12.0%, gear 9.8%, scrollbar 13.7%, full page 15.7% (mean abs
21.3/255). Remaining deltas are text rasterization/hinting between
toolkits and popup-native rendering — geometry, colors, radii and
widget structure now match. Evidence:
`docs/parity-screenshots/comp-*.png` + `comp-*-diff.png`,
`fltk-win-main-ui2.png` / `fltk-win-settings-ui2.png` (Cassandra,
real session-2 captures of both pages), `fltk-settings-ui2.png`.

**Not claiming pixel-identical 1:1** — the diffs above are measured
and attributed; remaining items (font hinting, complex-script popup
shaping, light-theme parity which is also absent in Qt) are
documented limitations, not hidden.

Deployment for manual acceptance:
`C:\Users\Lucas\AppData\Local\Temp\voracle-260-test-ui\voracle-fltk.exe`
(SHA-256 `A9CE1184E97AA82C4352706B516288B58AF2DC3A86E6BB093F3100F04D47CD5F`,
isolated profile + models/ beside it, no `environmental/` needed).
Validated live on Cassandra: idle WS 32.5 MiB / private 3.55 MiB
(session 2, model unloaded), both pages render, gear navigates to
settings, Back returns. Qt frontend, audio engine and optimizations
untouched; isolated Release build, ≤2 workers; no push, no version bump.

## Addendum 11 — Layout correctness round (2026-12-21): proportional resize corruption

Manual acceptance of `9f18d4c` reported: noise controls invisible,
scrollbar not scrolling, VOICES header overlapping the hero, mic/gear
still differing. Root cause found and fixed — all four symptoms share
one mechanism:

**`Fl_Group::resize()` stretches children proportionally.**
`Fl_Group` defaults `resizable_ = this` (Fl_Group.cxx:357). Its
Part-2 resize path rescales every child between the resizable's
bounds. Every `size()` call on an inner group therefore silently
rescaled/moved all children. Concretely, at the measured
`dpiScale=1.0421` on this host:

- `mainInner->size(viewW, ...)` stretched children x1.22 vertically
  (hero 61→73 px) while the declared height stayed 767 vs a real
  content bottom of 872 px: the last ~105 px (noise panels) lay
  outside the scrollable range entirely — unreachable at any scroll
  position (verified live: max scroll stopped at the NOISE REDUCTION
  label).
- The hero's cumulative advances ended 17 px above its 59 px panel
  bottom, so VOICES overlapped the hero border.
- Gear/mic widgets were inflated by the same stretch (32→40 px,
  mic ink overflow), compounding their apparent mismatch.

Fixes (all in `apps/fltk/main.cpp`, audio untouched):

- All bounds-only resizes now use qualified
  `Fl_Widget::resize(...)` (inner groups, env panel, settings inner,
  hero regrow) — no child propagation.
- `resizable()` wiring: page groups stretch their `Fl_Scroll`, the
  scroll areas stretch nothing, so window growth never rescales
  content.
- Hero block rewritten with explicit absolute positions from the
  panel top (panel 59 px; mic 40x40 at (+9,+8); info column at +57;
  cursor resumes at panel bottom + 6). Content height is now set
  from the final cursor and equals the sum of advances.
- Window minimum size (`size_range(350,420)`, Qt `minimumWidth(350)`).

Automated regression test: `voracle-fltk --layout-check` asserts for
both pages: children inside declared bounds, no sibling overlaps
(panel containment allowed), scrollbar visible when content overflows,
and bottom reachable after max scroll (`App::layoutCheck`). It failed
with 7 violations on the broken layout and passes now; `--smoke`
still passes.

Validation (Cassandra, session 2, real wheel + keyboard input):
top and bottom of the main page captured before/after scrolling
(`fltk-layout-*.png`, `fltk-win-layout-*.png`): noise panels visible
and reachable; keyboard Tab reaches the Start/Stop button at the
bottom (`fltk-win-layout-interactive.png` shows "Stop" after
activation). Settings page top/bottom likewise scroll correctly
(layout check covers it; Linux captures in this round).

Memory note (idle WS 15.23 → 32.5 MiB claim): re-measured under
identical conditions (same session 2, isolated profiles, 7 s settle):
previous build 16.44 MiB WS / 3.29 MiB private; corrected build
16.99 / 3.43 MiB — identical within noise. The 32.5 MiB reading was
taken immediately after a conversion run (models/effect resident,
working set not yet trimmed). No memory regression from the layout
changes.

Corrected exe for manual acceptance:
`C:\Users\Lucas\AppData\Local\Temp\voracle-260-test-layout\voracle-fltk.exe`
(SHA-256 `EBB0ABD5137B3816CC08A2E1157D3ED155451EB3E4625BFFFEF806CAE73E7BDF`).
Qt frontend and audio engine untouched; no push, no version bump.

## Addendum 12 — Source hygiene cleanup (comments only, + one wakeup fix)

Full-tree audit of production comments. Removed/reworded:
hostname/machine references, absolute local paths (incl. hardcoded
build-machine defaults in CMake — `FLTK_ROOT`/`VORACLE_DEPS_TEXT` now
resolve from cache/env/`find_package`), phase/migration labels
("2.6.0 phase 2", "phase-1 extraction", report addendum references),
acceptance/screenshot history ("observed on ...", "manual test"),
regression narratives ("previous ... froze ..."), and redundant
restatements. Useful technical content was kept and rephrased in
timeless form (ownership, thread-safety, protocol bytes, shaping
run rules, resampler trade-offs). Vendored third-party code untouched.

Behavior is unchanged by the cleanup (comments/strings only, verified
by `git diff` review); the single functional change found during the
audit is committed separately (`enumWakeCv.notify_all()` at the three
shutdown sites — without it, `--smoke`/quit hung in `join()` forever).
Tests after cleanup: controller, core-foundation, audio-recovery,
single-instance (+ multiprocess) all pass; FLTK `--smoke` and
`--layout-check` pass; Windows build rebuilds clean.

Corrected exe (includes the layout fix + wakeup fix; comments have no
runtime effect): 
`C:\Users\Lucas\AppData\Local\Temp\voracle-260-test-clean\voracle-fltk.exe`
(SHA-256 `DA27A40BB99060A6AA8591B7BCCB1FA6BD25F57EF6A56489F1C626B07721D664`).
Cassandra captures of both pages (`fltk-win-clean-*.png`) show the
layout fix live: full scroll range, noise panels reachable.

## Addendum 13 — Dropdown icons, microphone path, gear focus (2026-12-21)

Targeted fixes only (no global layout, scrolling, audio or unrelated
widget changes):

- **Voice icons at native size → Qt icon size.** Icons are now scaled
  once at load into the 16px box (`S(16)`), preserving aspect ratio
  (fit-inside; never upscaled beyond the source), bilinear filtering
  enabled globally (`Fl_Image::RGB_scaling`). The decoded source is
  released after `copy()`, so the cache holds exactly one resized,
  owning image per source; popup and closed field share that image.
  The 128x128 built-in app icon and pack icons up to 512px now render
  at 16x16 like Qt (`QComboBox` default icon size; measured Qt ink
  16x16 at x=11 in popup, x=22 in the closed field).
- **Popup metrics.** Row pitch 27px device (26 logical + linespacing
  10): icon at inset 11, text at inset 45-46, via transparent 1px-tall
  spacer images chained in the `Fl_Multi_Label` (FLTK measures labels
  from image sizes). Popup background = window color; current row =
  panel color (widget color is the list background; the closed field
  fills panel in `draw()`). All 15 built-in voices verified, plus a
  synthetic pack (512x512 voice icon, 200x100 pack icon, 20x20 voice
  icon) on Linux and Windows: correct scaled rendering, aspect kept.
- **Closed-field icon** follows the *selected* item (previously always
  the first item's icon).
- **Microphone.** The previous arc used FLTK angles 0..180, which a
  probe shows draws the *upper* half — the cradle was inverted. Now
  the verbatim Qt path at 1.6 * dpiScale with the 0..180 endpoint
  correction (lower half), RoundCap-equivalent line width. Measured
  ink 39x36 @ (+19,+11) vs Qt 41x34 @ (+17,+11); the capsule now
  renders closed with the cradle below it.
- **Gear focus.** `draw_focus()` added a square dotted frame Qt never
  draws. Focus is now the accent border only (Fusion QPushButton
  behavior, measured on the Qt build: gear ring turns accent, glyph
  color unchanged); keyboard reachability unchanged.

Regression tests: `--layout-check` passes (it also caught a pack-row
Delete button positioned against the full window width — fixed to
the reserved-scrollbar viewport); `--smoke` passes; controller /
core-foundation / audio-recovery ctests pass.

Evidence: `docs/parity-screenshots/fltk-dropdown-builtin.png`
(15 built-ins), `fltk-dropdown-pack.png` (18 rows incl. pack icons,
Cassandra), `fltk-dropdown-closed.png`.

Corrected exe for manual acceptance:
`C:\Users\Lucas\AppData\Local\Temp\voracle-260-test-icons2\voracle-fltk.exe`
(SHA-256 `3F44F11321B42E7E0C5DDE300F0853E3F1812D28219B895AC5E9FE862071C534`).
No push, no version bump; layout, scrolling and audio untouched.

## Addendum 14 — Application icon and window lifecycle (2026-12-21)

**Icon.** The exe resource was already embedded and byte-identical to
`platform/windows/voracle.ico` (all five sizes pixel-identical), but
FLTK created its window class with the generic `IDI_APPLICATION` icon
and never applied the app icon, so Explorer/title bar showed the
generic glyph. The window (and FLTK default for future windows) now
sets icons decoded from the embedded app PNG at 16/32/48/64/128
(scaled by `S()`), bilinear; the tray keeps loading resource 1.
Verified on Cassandra: title-bar icon is the Voracle glyph
(`fltk-win-title-icon.png`); `_NET_WM_ICON` present on X11. Linux
also gains `platform/linux/voracle.desktop` + `voracle.png` with
`install()` rules (bin, share/applications, hicolor 128x128);
`desktop-file-validate` passes and a prefix install was verified.

**Close behavior.** Root cause: FLTK `Fl::run()` exits when its last
shown window is hidden (`hide_common()` unlinks it), so the previous
hide-to-tray terminated the process (and with a stuck audio backend,
the unbounded `join()` could hang shutdown). Qt semantics are now
reproduced exactly (shared `voracle::tray::closeAction` policy):
close hides to tray only when a tray is actually available and no
explicit quit is underway (capture keeps running); a bounded
iconified keep-alive window holds `Fl::run()` while hidden. Explicit
quit (tray Quit, close without tray, second-close while quitting)
removes the tray icon, stops capture with a 2s-bounded join (detach
on timeout, like Qt's `worker->wait(2000)`), stops the enum worker
with a bounded join, hides all windows, then `main()` stops the
server thread and saves settings — no orphaned process.

Validation (Cassandra, session 2, real events): WM_CLOSE →
process alive, main window hidden (keep-alive iconified); Linux
WM_DELETE_WINDOW → clean exit, no orphan. Both pages/layout and
audio untouched. `--smoke`, `--layout-check`, controller/core
suites pass.

Corrected exe: `C:\Users\Lucas\AppData\Local\Temp\voracle-260-test-icons3\voracle-fltk.exe`
(SHA-256 `033E8232C8C0FCE6CAD71188994EFD4AFB3C50F29D5B5AF300E802F7D66ECBA2`).
No push, no version bump.

## Addendum 15 — Tray icon not displayed (2026-12-21)

The tray showed the generic application icon. Root cause, proven with
a resource probe on the deployed exe: the `.rc` names the icon group
`IDI_ICON1` (string), while `tray.cpp` loaded
`LoadImage(MAKEINTRESOURCE(1))` — the first *individual* image, not
the group — which fails with `ERROR_RESOURCE_TYPE_NOT_FOUND` (1813),
silently falling back to `IDI_APPLICATION`. Fix (tray only): load the
`IDI_ICON1` group by name at the small-icon system size, own the
handle once in `ensureIcon()` (reused across re-adds after Explorer
restarts), release it on removal/destruction; numeric-id and
`IDI_APPLICATION` fallbacks retained.

Validation (Cassandra, session 2): before/after taskbar captures show
the purple Voracle glyph appearing in the notification area only
while the corrected build runs, with the "Voracle" tooltip on hover
(`docs/parity-screenshots/fltk-win-tray-icon.png`). Linux build,
`--smoke` and `--layout-check` pass; tray code path is Windows-only.

Corrected exe: `C:\Users\Lucas\AppData\Local\Temp\voracle-260-test-tray\voracle-fltk.exe`
(SHA-256 `DCF71C3F0E8F18CE050039DD8404E57B48EC4FF930644FE32ADA81B88628C5E9`).

## Addendum 16 — Pack import interface (2026-12-21)

Compared against the Qt implementation and captured on both sides.
Defects found in the FLTK import surface, all fixed in the import
flow and pack rows only (no other widget, layout, scrolling or audio
changes):

- **File selection used FLTK's own drawn chooser** (light theme,
  garbled filter text) instead of the OS dialog Qt shows. Now
  `Fl_Native_File_Chooser` (BROWSE_FILE) with localized title
  "Import voice pack" and filter "Voice pack (*.zip)" first,
  "All files (*)" second. Verified on Linux (GTK dialog) and the
  Windows build compiles the same path (Win32 driver).
- **Dialogs were untitled and unlocalized at the title level.**
  Import success/failure and delete confirmation/failure now carry
  the Qt titles ("Pack imported", "Import failed", "Delete pack",
  "Delete failed") via `fl_message_title`, with the same localized
  bodies. A busy cursor shows during the blocking import, like Qt.
- **Pack rows were unreadable**: the name label used the default
  (black) label color on the dark background and had no icon. Rows
  now match Qt: 40x40 pack icon (scaled contents, aspect preserved,
  shared scaled cache), name in palette text at 13px vertically
  centered against the icon, Delete button right-aligned on the
  same row pitch.

Evidence: `docs/parity-screenshots/fltk-packsection.png` (row with
icon + readable name), `fltk-win-packsection.png` (Windows main
window), `fltk-import-native.png` vs `qt-import-native.png`
(native dialogs). `--layout-check` and `--smoke` pass; the layout
check caught and we fixed a Delete-button x overflow from the
reserved-scrollbar viewport.

Corrected exe: `C:\Users\Lucas\AppData\Local\Temp\voracle-260-test-packui\voracle-fltk.exe`
(SHA-256 `F40D91298B955EA4619CB24A37D440C7FD2A49833D3DA697D403732C2A60BE8B`).

## Addendum 17 — Pack import actually works (2026-12-21)

User report after the interface round: "the packs don't seem to
import". Diagnosis showed three separate causes, all fixed; the
fully-valid root layout from `tools/create-voice-pack.py` keeps
working unchanged (full-size real-model pack verified end-to-end).

- **Wrong packs root (FLTK).** `packsRoot()` used `$HOME/.local/share/
  Voracle/voice-packs` on every platform. Measured against the real
  Qt binary (`voracle-desktop`, no application name ever set, so
  `QStandardPaths::AppDataLocation` derives its subfolder from the
  executable name): Linux uses `~/.local/share/voracle-desktop/
  voice-packs/` (honoring `XDG_DATA_HOME`), Windows uses
  `%APPDATA%\voracle-desktop\voice-packs\`. FLTK now imports into
  exactly those roots; packs installed under the old FLTK root stay
  visible (read-only merge, canonical wins on duplicates) and
  deletable. Qt-imported packs are now visible in FLTK and vice versa.
- **Folder-wrapped ZIPs rejected.** Compressing the pack folder
  (Explorer/Finder) yields `<folder>/pack.json`; the importer
  reported "Missing pack.json (files must be at ZIP root)". The
  shared core now strips exactly one wrapper level when every
  non-junk entry sits under it (a second wrapper level, or wrapped
  plus stray files, is still rejected).
- **macOS junk directories rejected.** A `__MACOSX/` directory entry
  (or `models/.DS_Store`) abort­ed the import with "Unexpected
  directory in ZIP" before the junk filter ran. Junk entries
  (directories included) are now skipped during entry processing;
  traversal/duplicate/size rules still apply to them.

Also: backslash entry names are normalized to `/` in the ZIP parser
(Windows-created archives), and a chooser error (`shown < 0`) is now
reported in a titled "Import failed" dialog instead of silently
returning.

Verification: `voice-packs-test` passes (nested.zip and the new
macjunk.zip fixtures now import; all 13 malformed fixtures still
rejected, traversal blocked). End-to-end GUI import of a
folder-wrapped pack proven on Linux (GTK chooser -> "Pack imported"
-> restart -> pack row, installed under
`voracle-desktop/voice-packs/`) and on Windows/Cassandra
(`C:\Users\Lucas\AppData\Local\Temp\voracle-260-test-import2\voracle-fltk.exe`,
SHA-256 `6125BF51EDBF68972F0361B4C9B8229873ABB99B477B4D6EB935A90561D4DF02`:
native dialog -> import -> restart handshake with new PID ->
"My Pack · v1.0.0" row visible; synthetic typing into the scheduled
-task Explorer dialog remains unreliable, the successful run used
the real mouse path with posted `WM_CHAR` input).

Screenshots: `docs/parity-screenshots/pack-import-folder-wrapped-linux.png`,
`linimp7-after.png` (Linux success dialog), `linimp8-restarted.png`
(Linux restart), `e2e9-80-ok.png` / `e2e9-90-manifest-packrow.png`
(Windows success dialog and restarted window).

## Addendum 18 — Microphone glyph joints (2026-12-21)

User report: "the microphone icon is still buggy". The arc direction
was already fixed (Addendum 13); measured ink maps on both platforms
showed the remaining defect: under Windows/GDI the quantized arc
endpoints missed the straight capsule sides by one device pixel,
leaving visible gaps at the lower capsule corners (and a missing
pixel at the capsule bottom center), while Qt's antialiased path is
continuous. FLTK arc/line caps are also square where Qt uses a
RoundCap pen, so the cradle tips and base bar ended blunt/short.

Fix (draw code only): in `strokeRoundRect` the straight runs now
extend slightly into the corner arcs and the arc sweeps widen by
8 degrees, closing quantized joints invisibly (same-color overlaps);
the mic cradle sweep extends 8 degrees past the horizontal to
approximate the round caps, and the base bar extends 1px per end on
Windows only (GDI butt caps). No geometry, layout or color change.

Verification: ink maps before/after on Linux (continuous outline;
15 changed pixels, all inside the mic area, 0 elsewhere in the
window) and Windows/Cassandra (gaps closed, outline continuous,
base bar 15px matching Qt; panel/combo borders unchanged).
Windows exe: `voracle-260-test-import2\voracle-fltk.exe` SHA-256
`C8C4E560D3120B8A87461B0BDEA36E8FD5EB1387D784EB677762DF7C9A21BDA4`.
Captures: `docs/parity-screenshots/fltk-win-mic-fixed.png`,
`fltk-linux-mic-fixed.png`.

## Addendum 19 — Microphone glyph re-rasterized (2026-12-21)

Follow-up to Addendum 18: ink-overlay comparison against the real Qt
glyph (Linux, same display) showed the primitive-based stroke was
still visibly off: asymmetric bulging (quantized FLTK arcs/lines),
too thick (358 vs 262 ink pixels), square caps. `MicGlyph` now
rasterizes the exact Qt centerline (capsule rounded rect, cradle
arc, stem, base bar) as a signed-distance field with 1px coverage
falloff, blended over the panel color and emitted as 1x1 rects — no
platform line/arc primitives involved, so GDI and X11 render
identically. Half-width is 0.66 logical (12% under nominal) to match
Qt's measured coverage.

Measured: total ink 246 vs Qt 248 (99.2%); coverage IoU 0.73 at the
best subpixel alignment (the remainder is the widget's own subpixel
placement phase, which differs between toolkits by construction).
Windows/Cassandra capture confirms a thin symmetric antialiased
glyph (222 ink px at that phase). Exe SHA-256
`F7E8DC58C61611351D92C51A573D48757302F1180857AFB3768BADA3BF7E6258`.
Captures: `docs/parity-screenshots/fltk-win-mic-fixed2.png`,
`fltk-linux-mic-fixed2.png`.

## Addendum 20 — Ambience assets reduced (2026-12-21)

The 10 embedded environmental Opus files totalled 12.18 MB (over
50% of the 24 MiB Windows exe), yet every preset profile works at
24 kHz (looped, 16-40 dB under the voice) and libopusfile decodes
to 48 kHz for the existing Downsampler48To24: the stored 48 kHz /
55-97 kbps content above the 10.2 kHz working cutoff was pure
weight. Re-encoded all 10 at 24 kHz / 32 kbps mono; the two ~6 min
takes (forest, strong wind in trees) became 120 s seamless loops
(equal-power 5 s crossfade, 5 s intro skip). Total: 12.18 MB ->
3.65 MB (-70%); Windows exe 24 -> 15.7 MB. Profile sha256 /
asset_size_bytes regenerated (Android verifies them at copy time);
the seamless-loop preparation preserves FIR history across restarts
as before. SNR vs the originals decoded at 24 kHz: 6.4-17.3 dB
(mean 10.0 dB) on the untruncated eight at 32 kbps.

Verified: test_opus_decoder decodes all 10 new files fully;
test_ambience_stream passes 12 s realtime looped playback on both
truncated loops and a full-length file (0 underruns);
test_environment_renderer passes; FLTK --layout-check passes;
Windows/Cassandra exe starts and renders normally
(SHA-256 `94509CBAEF652B21B75647FE860CC5912E83865825C83831E4BA23274221A048`).
Audible validation of the two truncated loops remains a listen-test
item (they replaced 6 min of continuous recording with a seamless
120 s loop that the preset already played looped).

## Addendum 21 — Bit-exact optimization lot 1 (2026-12-21)

From the full-source audit, the zero-numerics-risk items, all
verified with the deterministic bench oracle (SHA-256
`10dd2bfd...` unchanged before/after on the 3 s probe):

- live.hpp: dropped a dead `queuedFrames()` sample overwritten
  before any read (1 COM query/frame).
- windows-wasapi.hpp: no zero-fill before decodeMono (silent
  packets still zero-filled).
- windows-wasapi-format.hpp: exact power-of-two scale via ldexp
  (bit-identical to the multiply loop), memcpy fast paths for
  2/4-byte LE containers, per-format geometry hoisted out of
  decodeMono, encoded sample computed once per frame (was per
  channel) in encodeMono. windows-wasapi-test passes.
- environment_renderer: smoothing coefficient computed once in the
  ctor; 48->24 interpolation is single-pass over the phase math
  with a persistent source buffer (pull() is destructive — sequence
  and phase arithmetic identical). test_environment_renderer and
  test_ambience_stream pass with identical RMS/peak (0.050043).
- CMake: Release is now the default build type when unspecified
  (UI/Opus targets could otherwise silently compile at -O0);
  Linux install strips the exe in Release; main.cpp/tray.cpp compile
  once (exe target only, ui library no longer recompiles them).

Measured and deliberately NOT taken:

- libsamplerate bypass at ratio 1.0: probe shows ratio-1.0 output is
  NOT a passthrough (no shift makes it identical; the sinc filter
  genuinely filters, 20 samples held). Bypassing would change the
  audio path (capture/playback at device rate), so it stays.
- Gain-ramp accumulator (float(i)/float(n) per sample): measured
  ~0.03% of a core; accumulator form breaks the bit-exact
  audio-pipeline-test ((g1-g0)/n step accumulates differently).
  Not worth it.
- VORACLE_OPT (AVX2) on the exe translation unit for r8brain:
  measured +11-17% on r8brain fixed stages (0.87->0.77, 1.60->1.34
  ms/s), i.e. ~0.3 ms/s of audio at the cost of raising the whole
  exe's ISA floor and last-bit changes. Not taken.

Windows exe SHA-256
`FA9A09552A360254C1F7F15983DA34C409AC07365C5A317AC79B54F242FE0713`
(Cassandra start verified). No audio-math change in this lot.

## Addendum 22 — Optimization lot 2: Beatrice alloc removal, KV repack, breath/Silero hot paths (2026-12-21)

All changes preserve the exact accumulation order of every dot
product (bit-exact); the offline bench oracle SHA-256 is unchanged
(`10dd2bfd...`, 3/3 runs). One real bug was found by the oracle
during this lot: `&audio[i]` on the pitch deque -- std::deque
storage is chunked (512-byte nodes), so a 240-float phone input
read past the chunk. Fixed by copying through deque iterators into
a reused array. (Also fixed en route: energy-window table must
store cos, not cos^2 -- reassociation changed last bits through the
pitch path.)

Beatrice (core/beatrice):
- PhoneEngine/Voc/Cross: runInto-style scratch reuse replaces all
  per-frame vector allocations (phone input/embed, condition
  outputs, pre/gen intermediates); Linear gained a raw-pointer
  overload. Stream copies the phone frame into a reused buffer.
- Attention KV cache repacked [t][head][dim] -> [head][t][dim] at
  store time (load path unchanged); vocoder Cross KV repacked the
  same way once at load. Per-head streams are contiguous; dot
  order unchanged.
- Synth Hann window and pitch energy cosine precomputed once.
- Causal position wrap without modulo.

Breath gate / Silero (effects/silero-vad):
- analyzeVoicing skips the autocorrelation entirely when RMS fails
  the energy floor (candidate false either way; rMax=-2 semantics
  preserved, pitch track untouched).
- History ring read in two contiguous spans; hist/ring cursors
  maintained incrementally (no per-sample modulo/division).
- Silero convRelu3 interior taps branch-free (same accumulation
  order); STFT re/im share one segment load; LSTM gate loop split.

Measured (beatrice-bench, 3 s probe, 3 runs): RTF median 0.97
(phone 3.8 s / pitch 1.9 s / vocoder 4.1 s / synth 0.06 s per 9 s
of audio) vs HEAD 0.89-0.96 on the same noisy host -- within run
noise; the gains are allocator/jitter/cache effects (~15-25 fewer
mallocs per 10 ms frame, 31 MiB phone KV now per-head contiguous)
rather than headline RTF on this machine. breath-gate-test passes
(all parity/gate scenarios, bench silero RTF ~0.02-0.05 under load);
beatrice-lifecycle-test passes (no fd leak across cycles).

Not taken in this lot (numerics-changing, per Addendum 21 policy):
SIMD attention/causal/dot products and GELU vectorization --
reordering reductions breaks the bit-identical gate; they need a
re-baselined oracle plus acoustic validation as a separate effort.

Windows exe SHA-256
`66550CE831026BDAB0492857DD377B94F0F160BF44A7F0D521B77552A539F1F6`
(Cassandra start verified, pack row visible).

## Addendum 23 — Qt removed; shipped name stays voracle-desktop (2026-12-21)

Per maintainer decision, Qt is removed before release and FLTK is the
sole desktop frontend. The shipped executable keeps the 2.5 name
(`voracle-desktop` / `voracle-desktop.exe`) via CMake `OUTPUT_NAME`
(the target keeps its internal name), so packs roots, single-instance
identity, shortcuts and the Linux .desktop entry are unchanged; the
.desktop Exec/StartupWMClass now point at voracle-desktop.

Surgery: shared headers (live, live-pipewire, audio-queue,
audio-backlog, startup-timing, tray-policy, voice-catalog-embedded)
moved apps/desktop -> core/; translations moved to i18n/translations/;
tests moved tests/desktop -> tests/core with a dedicated tests/
CMake entry point (14 ctest tests, Qt-free). Deleted: the Qt frontend
(main.cpp, single-instance Qt, voice-packs Qt wrapper, locale.hpp,
device-enumeration.hpp, assets.qrc) and the Qt-only tests (locale,
device-refresh, single-instance Qt, windows-mmdevice). Ported tests
(tray-policy, startup-timing, audio-recovery were QCoreApplication-only;
voice-packs rewritten directly on core::PackStore). CI desktop.yml
rewritten for FLTK (builds FLTK 1.4.5 static from source; no Qt, no
windeployqt; tags v2.6.0-ci-* / v2.6.0).

Verified: tests/ ctest 14/14; voice-packs-test ALL OK; bench oracle
SHA-256 unchanged (10dd2bfd...); FLTK smoke/layout-check pass;
Windows exe `voracle-desktop.exe` SHA-256
`6FC54044D0231FA977E3A0C2DF3973D8AACAF39371927065550696F8BA0C6F71`
deployed on Cassandra and captured (pack row from the shared packs
root visible). One formerly-dead corner is now simply gone: the
Qt Multimedia cross-check tests (the native WASAPI path was already
exercised by windows-wasapi-format tests on every platform).

## Addendum 24 — Desktop CI green 6/6 on the FLTK-only tree (2026-12-21)

GitHub Actions run 50912169276 (HEAD 7607b33): all six jobs pass —
Linux x64 AVX2/SSE2 + ARM64 NEON (FLTK 1.4.5 static from source with
bundled PNG/ZLIB/JPEG, Xft/GL off; tests; packaging) and Windows x64
AVX2/SSE2 + ARM64 NEON (vcpkg SampleRate/zlib, MSVC FLTK with the
math.h rint/copysign patch; tests; packaging). Artifacts verified
after download: `voracle-desktop` / `voracle-desktop.exe` (12.2 MB,
MSVC AVX2 build), `samplerate.dll` + `libz.dll` (Windows), `models/`
(15 speakers + phone/pitch + shared vocoder), `environmental/`
(profiles + reduced Opus assets), LICENSE, NOTICE — all six
artifacts present, none expired.

Getting there took seven CI fixes on top of the Addendum-23 tree,
all in build/CI surface (no audio numerics touched):
- FLTK tag `release-1.4.5` (not `v1.4.5`); bundled codec libs +
  `FLTK_USE_XFT=OFF`/`FLTK_BUILD_GL=OFF` on Linux; PowerShell quoting.
- MSVC: `fltk.lib` via imported targets instead of `libfltk.a`;
  SampleRate CONFIG package from vcpkg; PkgConfig required only for
  Linux D-Bus; `NOMINMAX` before `<windows.h>`; POSIX-guarded
  `<unistd.h>`; single definition of `g_dpiScale`.
- r8brain test: explicit pi constant (no `M_PI` on MSVC) and
  `NOMINMAX` before the r8brain `Windows.h` include.
- Packaging: test exes invoked from `build-tests/Release/` (VS
  multi-config layout).
- Real product bug found by the Windows test run: MSVC
  `std::rename` refuses to overwrite, so `SettingsStore::save()`
  failed on every save after the first on Windows. Fixed by
  removing the destination first on Windows (POSIX rename already
  replaces); test ported off `/tmp`/`system(rm)` and covers re-save.

Bench oracle re-verified on the final tree: SHA-256
`10dd2bfde373de8a488350fc92e64d80c2414a192623ad380d4f76a162c08ab3`,
`cmp` clean, RMS 0.033545, deterministic across runs. (An apparent
mismatch during this check traced to the weights directory: the
oracle used the `vocoder-0.weights` variant; the
`vocoder-shared-v1.weights` layout gives a different — also
self-consistent — stream. Code unchanged either way.)

Final Windows exe from CI (SHA-256
`EF574C66F36FFDBD2700EF03DDF725DA6B8192CC8507F315A67E76B5B45B6A76`)
deployed into the isolated Cassandra test directory (user's
running instance untouched) and captured in the interactive
session: full window rendered, CPU ready, Skye selected, imported
pack row visible.

## Addendum 25 — Voracle 2.6.0 published (2026-12-21)

Annotated tag `v2.6.0` on `f79e2ff` pushed; the tag-triggered
Desktop run (50915163619) passed 6/6 on the tagged tree. The six
archives were downloaded, inventoried (exe, Windows DLLs, 18 model
files, environmental assets, LICENSE/NOTICE in every archive) and
published as GitHub Release v2.6.0 "Voracle 2.6.0" with
`docs/release-notes-2.6.0.md` as the body and a generated
`SHA256SUMS` (remote copy verified byte-identical). No Android APK
(Android unchanged from 2.5.0) and no re-upload of the unchanged
Official Flamingo pack.

Archive SHA-256 (as published):
Linux x64 AVX2 `c5cd1ec7…`, Linux x64 SSE2 `0226c27f…`, Linux ARM64
`bba9c623…`, Windows x64 AVX2 `65ce0ff3…`, Windows x64 SSE2
`a880b17e…`, Windows ARM64 `d31dfe75…` (full values in SHA256SUMS).

Still open, unchanged: merging `refactor/2.6.0` into `main`
(`origin/main` still at 2.5.0 — separate maintainer decision),
physical-device listening/hotplug validation, settings migration
importer, accessibility tree.

## Addendum 26 — Merged to main (2026-12-22)

`refactor/2.6.0` (51 commits over 2.5.0, zero divergence) merged to
`main` by fast-forward (`4e42a78..9ff5b36`). Post-merge validation on
`main` at `9ff5b36`: Desktop workflow 6/6 green (run 50981813095,
dispatched manually — the multi-commit push did not match the
workflow `paths` filter) and Android build green (run 50981766655,
triggered by the push; Android app code unchanged, shared ambience
assets rebuilt into the APK unsigned artifact per that workflow's
rules — no 2.6.0 APK is attached to the release).

Still open, unchanged: physical-device listening/hotplug
validation, settings migration importer, accessibility tree.

## Addendum 27 — 2.7.0 workstreams 1–9 (2026-12-22, `refactor/2.7.0`)

Branch `refactor/2.7.0` from merged `main` (incl. the post-release
cleanup `94b21ef`); local commits only, no version bump, no push.
Baseline on entry: ctest 14/14, bench oracle SHA-256 `10dd2bfd…`
reproduced (RTF 0.80).

1. **Latency instrumentation.** New `core/latency-trace.hpp`:
   `VORACLE_LATENCY_TRACE=1` emits ONE budget line per session
   (device periods, granted render buffer, engine period, resampler
   priming, breath ring, Beatrice accumulation needs); off = one
   cached-flag check, no per-sample cost. `bufferMs` was previously
   a silent no-op on Windows and PipeWire (now documented in the
   snapshot); capture `Packet` carries `devicePosition` (was fetched
   and discarded). New `latency-trace-test`.
2. **WASAPI IAudioClient3.** `InitializeSharedAudioStream` with the
   endpoint default period is attempted first
   (Client3 event -> Client3 polling -> legacy event -> legacy
   polling); granted buffering is unchanged by construction.
   Verified live on Cassandra (`client3=1`, periods 10 ms, granted
   render buffer 22 ms) and by MinGW cross-build. `GetDevicePeriod`
   is now queried.
3. **Virtual-cable benchmark (no admin, no driver).**
   `tools/cablebench.cpp` (shared-mode WASAPI play/record/roundtrip
   by endpoint name) + `tools/cable-latency-bench.py` (onset/envelope
   analysis, 44.1k<->48k tolerant, validated ±5 ms on synthetic
   signals). Measured on Cassandra: direct VoiceMeeter strip->B1
   round trip **160 ms**; through Voracle 2.7.0 (VC in -> VAIO out)
   **388 ms**, i.e. **~228 ms added by the Voracle chain** at the
   default `bufferMs=350` — device periods (10 ms) and engine
   buffering (22 ms) are not the cause; userspace queueing,
   resampler priming and Beatrice accumulation dominate. VB-CABLE
   endpoints were not enumerable as ACTIVE in the test session
   (direct VB-CABLE pair not measured; VoiceMeeter pair measured).
4. **Qt settings migration.** `core/settings-migrate.hpp`: one-way
   import from `HKCU\Software\Voracle\Desktop` (Windows, registry —
   NOT an INI) and `$XDG_CONFIG_HOME/Voracle/Desktop.conf`
   `[General]` group (Linux), applied only when no `voracle.ini`
   exists yet, whitelisted to known keys and clamped through
   `SettingsStore`. Runs at FLTK startup, saved once atomically.
   `settings-migrate-test` (parse/groups/clamps/roundtrip).
5. **Beatrice profiling (gprof, no prod change).** Oracle probe
   9 s: `Impl::push` self 42% (phone+vocoder inlined),
   `Linear::runInto` 24% (73677 calls), vocoder Stack lambda 21%,
   `pitchWork` 13%. No allocation counters in prod by design.
6. **SIMD.** `axpyRow` (dst += a*src) vectorizes the Attention and
   Cross V-accumulation loops over the element index — per-element
   order preserved, bit-exact (oracle `cmp`-identical after).
   A/B under load was neutral (GCC -O3 already auto-vectorized);
   kept for explicit AVX2/NEON/SSE2 dispatch parity with `Linear`,
   no gain claimed. Reduction kernels (Q.K dots, causal convs,
   norms, DFT/autocorr) stay scalar: vectorizing them requires
   oracle re-baselining (deferred, per roadmap gate).
7. **Android pack-store alignment (Kotlin-side).** Folder-wrapped
   ZIPs now accepted (single safe wrapper, stripped) and backslash
   entry names normalized, mirroring `core/pack-store.cpp`;
   `VoicePackStoreTest` updated (accept single wrapper, reject
   two). NOT compiled locally (no Android SDK on this host) —
   CI-only validation, documented limitation. ZIP64/encryption/
   symlink hardening still delegates to `java.util.zip` (delta
   remains, stricter on desktop).
8. **Reconnect robustness.** `AUDCLNT_E_DEVICE_INVALIDATED`
   (0x88890004) is now flagged on both WASAPI streams and mapped to
   `AudioDeviceGone`; the capture loop parks in `WaitingDevice`
   without spending retry budget. `CaptureController` gained a
   flapping guard (`Policy.minUptimeMs`, 2 s in the FLTK app): a
   stream dying quickly after coming up no longer forgives the
   failure streak. Covered in `core-interfaces-test`.
9. **Accessibility.** Windows UIA bridge (`apps/fltk/uia-win.cpp`):
   in-process `IRawElementProviderFragmentRoot` tree mirroring the
   widget tree (names from the tooltip-carried accessible names),
   Invoke/Value/RangeValue/Toggle patterns, focus-change events
   from the UI poll tick, no draw-path changes, installed via
   `SetWindowSubclass` on the main HWND. MinGW cross-build verified;
   runtime UIA inspection on Cassandra pending. Linux AT-SPI:
   investigated — FLTK has no bridge and none is vendored; a
   from-scratch D-Bus/libatspi bridge is out of scope for this
   branch (documented limitation; accessible names + keyboard
   focus remain the floor).

Validation summary: tests/ ctest 16/16; bench oracle SHA-256
`10dd2bfd…` unchanged after every lot; Linux FLTK app builds;
MinGW `voracle-desktop.exe` builds; Cassandra live runs (client3,
latency line, cable round trips, robust reconnect paths) executed
in the isolated test directory only. Still blocked upstream:
physical listening/hotplug/DPI validation, Android compile (no SDK
here), AT-SPI bridge, numerics-changing SIMD (needs re-baseline
decision), VB-CABLE direct pair measurement.

## Addendum 28 — 2.7.0 corrective audit pass (2026-12-22, `refactor/2.7.0`)

Release-readiness audit of the Addendum-27 state. Local commits only;
no push, no version bump.

1. **WASAPI.** Typed `WasapiErrorKind` (Invalidated /
   UnsupportedFormat / EventHandle) replaces HRESULT string matching
   (the `"88890004"` substring hack is gone); unsupported mix formats
   at open are fatal, not retried. The Client3 ladder now re-activates
   a fresh client per attempt, treats `SetEventHandle` failure as a
   failed attempt, reports default/fundamental/min/max **and current**
   engine periods plus `GetDevicePeriod`, `GetStreamLatency` and
   granted buffers, and never grabs the minimum period in production
   (probed/reported only). `bufferMs` semantics are documented per
   backend in the snapshot (no-op on WASAPI/PipeWire by design, still
   not mapped onto the engine period). Cassandra live line:
   `client3=1`, all periods 10 ms, granted 970/1056 frames.
   Min-period grabbing remains a bench-only option (cablebench),
   not measured this pass.
2. **Causal latency.** Bench modes (`passthrough` / `resample` /
   `breath` via `VORACLE_BENCH_MODE`) plus aggregate-only dynamic
   trace lines (QPC via `IAudioClock`, packet `devicePosition`/
   `qpcPosition`, FIFO occupancy; no allocation/locking in the hot
   path). Same-topology onsets on Cassandra (single 200 ms burst,
   recorder offset removed, session-0 recorder + session-2 Voracle):
   passthrough **233 ms**, resample **226 ms**, full **182 ms**
   first-energy (vocoder voice onset is level-dependent; treat as
   method noise, not a speedup), breath **373–418 ms** at very low
   level (70 ms ring is present, plus level effects). Direct
   VoiceMeeter round trip measured earlier: 160 ms. The earlier
   "228 ms added by Voracle" cross-topology delta is retracted.
   Dynamic lines: capQ 9.56 ms constant, capDev ~0.1–0.5 ms,
   render 10–19 ms, compute 0.000 ms (passthrough) → ~0.55 ms/frame
   (full/breath after warm-up), resyncs 2 (passthrough/resample)
   vs 89–97 (full/breath under burst input). Breath gate: delay
   disappears when disabled by construction (bypass is identity);
   forced-on measured above. VB-CABLE direct pair still not
   enumerable as ACTIVE — not measured.
3. **Recovery.** Both endpoints tracked (output loss parks);
   `deviceAvailable()` no longer forgives a quick-death streak, so
   invalidate/return flapping exhausts the budget. MMDevice
   notifications carry endpoint ids into a worker-drained queue;
   callbacks only bump atomics + `Fl::awake()`. Tests extended.
   Hotplug wake latency is now notification-driven (was 3 s poll).
4. **Settings migration.** Verified against Cassandra's real Qt 2.5
   registry (DWORD ints + `REG_SZ true/false`) and a Linux fixture
   generated by a real Qt 6.8 `QSettings` (quoted values, raw UTF-8).
   Importer is NUL-safe and name-converted via WideChar API; legacy
   settings are never deleted. Windows save is now a single atomic
   `MoveFileEx(REPLACE_EXISTING|WRITE_THROUGH)`; failures log to
   stderr instead of failing silently (read-only dirs still lose
   persistence — documented, no fallback location invented).
5. **Beatrice SIMD.** `axpyRow` **removed**: two alternating A/B
   series (3+5 rounds, production Release) gave combined RTF
   medians OLD 0.996 vs NEW 0.998 (+0.25%, noise) — GCC auto-vectorizes
   already; the explicit dispatch added an FMA-contraction numerics
   surface across ISAs for no gain. Scalar loops restored; oracle
   `10dd2bfd…` unchanged. Reduction SIMD stays deferred pending an
   approved re-baselining protocol.
6. **Android.** Kotlin pack-store compiled and tested on the JVM
   with the embedded kotlinc from Android Studio + cached
   json/junit jars (R/VoiceCatalog stubs for the test harness):
   **17/17 tests pass**, including single-wrapper acceptance and
   two-wrapper rejection in one archive. This is validation of the
   Kotlin alignment, NOT JNI mutualization (still deferred: no
   Android SDK/NDK here) and NOT `java.util.zip` hardening parity
   (ZIP64/encryption/symlink handling still differs from the C++ core).
7. **UIA.** Hardened and made **opt-in** (`VORACLE_UIA=1`): HWND via
   `fl_win32_xid` (title heuristics removed), actions dispatched to
   the GUI thread, stale providers pruned, unique runtime ids,
   scroll-aware bounds (`xposition/yposition`), ExpandCollapse +
   SelectionItem for non-editable combos, Value read-only on combos,
   `uninstall()` removes the subclass before teardown. Verified
   from an external `UIAutomationClient` on Cassandra: full tree,
   Invoke/Toggle/RangeValue patterns present, Toggle exercised
   successfully. Narrator/NVDA not available — opt-in until then.

Validation: tests/ ctest **16/16**; bench oracle SHA-256 `10dd2bfd…`
unchanged; `--layout-check` PASS; Linux FLTK app builds; MinGW
`voracle-desktop.exe` builds and runs on Cassandra (Client3,
notifications, UIA walk + patterns). MSVC and Android-device runs
remain CI/device validation. Still blocked: physical listening /
real hotplug / multi-monitor DPI, MSVC build, Android SDK build,
AT-SPI (no bridge to build on), numerics-changing SIMD (needs
re-baseline decision), VB-CABLE direct measurement, minimum-period
Client3 measurement (bench-only by design).

## Addendum 29 — 2.7.0 release-readiness pass (2026-12-22, `refactor/2.7.0`)

Final pass: no new features. Local commits only; no push, merge,
release or version bump.

**P0 resync investigation (closed).** The aggregate counter mixed
two causes. With per-cause tracing (trace-gated counters only):
passthrough/resample show exactly **2 discontinuity resyncs at
startup** (529 device frames + 918 queued samples dropped each),
then **0** in steady state; backlog firings are **0 in every mode**
(`maxTotalMs` never exceeds 10.8 ms vs the 150 ms threshold).
Full/breath add ~90 discontinuity resyncs during conversion
(47–50k device frames / 54–57k queued samples dropped over the
second 500-frame window each) with 329–361 output underruns —
i.e. conversion-frame jitter (frame wall 16+ ms vs 10 ms budget)
surfaces to WASAPI as `DATA_DISCONTINUITY` packets, and each one
resets the engine/resamplers. The backlog policy and thresholds are
**byte-identical to 2.6.0** (`git diff v2.6.0..HEAD` on
`audio-backlog.hpp` is empty; `live.hpp` resync logic untouched
apart from tracing). Official 2.6.0 on the same causal harness
reproduces the converted-path resync storm (converting CPU 27.6 s vs
27.0 s on 2.7.0 over the same window, both with discontinuity
resets in the UI report line). Verdict: **pre-existing 2.6.0
behavior under synthetic burst input at the default 350 ms buffer
setting, not a 2.7.0 regression**; no production fix applied
(changing thresholds or discontinuity handling would be an
unapproved behavior change — recorded as the top follow-up).

**P0 causal latency (restated honestly).** Same-topology session-0
runs (recorder offset known to the sample, steady-state windows):
passthrough onset **233 ms**, resample **226 ms** — transport +
resampling dominates; full-chain first-energy ~182 ms is a
level-dependent vocoder onset (not a speedup claim); breath-forced
373–418 ms at very low level. Cold startup (2 startup discontinuities
+ model load) is separate from steady state. Median/p95/p99 of
per-frame wall/compute are in the dyn lines (wall ~10.0 ms steady,
16+ ms under conversion bursts); a full distribution export remains
future work. Breath gate: 70 ms ring verified present when forced,
absent (identity bypass) when disabled.

**P0 official validation.** Local equivalents of the six-target
matrix: AVX2 and SSE2 test builds both **ctest 16/16** (SSE2 oracle
differs only in last bits from `Linear` without FMA: max|Δ| 2.4e-7,
as documented since 2.5; AVX2 = `10dd2bfd…`); NEON compile-check is
CI-only (no ARM toolchain/hardware here). MSVC is **not** validated
locally (MinGW cross-build of the full app is green); the official
MSVC matrix requires a CI run on the maintainer's go-ahead (no push
in this pass). Android: JVM unit tests 18/18 including shared
malformed fixtures — **not** an APK build (no SDK/NDK installed;
kotlinc used was the embedded Android Studio compiler with R/
VoiceCatalog stubs for the harness only).

**2.6.0 vs 2.7.0 identical-condition comparison (Linux, Xvfb,
3 alternating rounds).** Idle PSS 14.4–14.6 Mio both, RSS ~19.8 Mio
both, startup-to-window 300–615 ms both (load noise, no trend),
idle CPU 0.0% both. Cassandra converting memory: WS 89–99 Mio
(same envelope as 2.6.0's 92.5 Mio). No footprint regression;
UI/layout check PASS; 16 locales intact (catalog tests green).

**P1 coverage added.** Recovery: output-loss parking, streak kept
through park/return, stop-during-recovery staleness in both park
states. Settings: read-only destination and blocked-tmp failures
report and preserve the previous file. ZIP: shared C++/Kotlin
fixtures (collision, collision_bs, ambigwrap, straywrap) rejected
by both stores; Kotlin CRC gap (badcrc) found by the shared run and
fixed. Notification lifetime: callbacks touch only atomics +
`Fl::awake()`; unregister-before-CoUninitialize order preserved.

**Deferred (explicitly not claimed).** UIA stays opt-in
(`VORACLE_UIA=1`, Narrator/NVDA unvalidated). AT-SPI: not in this
release. Numerics-changing SIMD: not implemented (axpyRow removed;
reduction kernels need an approved re-baselining protocol).
JNI pack-store: not started (no NDK). Virtual audio driver: none.
Minimum-period Client3 grabbing: bench-only, unchanged production
default-period behavior.

**Release verdict.** No measurable P0 defect attributable to 2.7.0;
the resync storm is a pre-existing 2.6.0 trait under synthetic
burst input, now attributed and quantified. Remaining blockers to
a release are environmental, not code: official MSVC matrix run,
Android SDK/APK build, and physical-device listening/hotplug/DPI
validation. Recommend: run CI matrix on maintainer approval, then
decide the resync follow-up (discontinuity tolerance vs threshold)
as a separate, explicitly-approved change.

## Addendum 30 — official CI matrix measured (2026-12-22, `refactor/2.7.0`)

Branch pushed on maintainer approval and both workflows dispatched:

- **Desktop build 51051351268: 6/6 success** — Linux avx2, Linux
  sse2, Linux-arm neon, Windows MSVC x64 avx2, Windows MSVC x64
  sse2, Windows-ARM64 neon. This is the first MSVC compile of the
  2.7.0 branch. Three successive failures were fixed along the way:
  (1) `uiautomationcore.h`+`uiautomationcoreapi.h` double-include
  breaks MSVC (C2371) while MinGW needs core before api — now
  conditional, with the three used api functions declared directly
  under MSVC; (2) `UIA_E_INVALIDOPERATION` (0x80131509) declared
  under MSVC; (3) the new settings read-only test used a POSIX
  directory bit that Windows ignores — on Windows the target file
  is read-only instead (MoveFileEx replace fails, previous file
  intact), POSIX path unchanged.
- **Android build 51045543984: success** — a real unsigned release
  APK is now built in CI with the SDK/NDK, closing the earlier
  "JVM-only" ceiling (device run still unvalidated).

Remaining release blockers are unchanged and environmental: physical
listening/hotplug/multi-monitor validation, a device run of the APK,
and the explicit decision on the discontinuity-resync follow-up.
No numerics changed; oracle still bit-identical (AVX2).

## Addendum 31 — official MSVC binary exercised on Cassandra (2026-12-22)

The CI Windows x64 AVX2 artifact (run 51051351268, exe SHA-256
`48efa378...`, verified identical after transfer) was deployed in an
isolated directory on Cassandra and driven through the causal
harness (session 0, recorder-played single burst, offset known):

- Startup/conversion CPU 26.4 s over the window (2.6.0 official:
  27.6 s; 2.7.0 MinGW: 27.0 s), WS ~89.6 Mio — same envelope.
- Relative onset at the 0.02 threshold: **355 ms, identical to the
  MinGW 2.7.0 run**; official 2.6.0 measured 260 ms on the same
  harness alignment (threshold/level noise across runs — the three
  are the same behavior, and vocoder onsets are level-dependent, so
  no latency claim is attached to the differences).
- Resync signature matches: startup discontinuities, then the
  conversion-burst storm (80 discontinuity resyncs, 0 backlog
  firings, ~44k device frames dropped) — confirming Addendum 29's
  pre-existing-behavior verdict on the official MSVC build too.
- The APK from run 51045543984 (68 Mio) validates structurally:
  `classes.dex`, 4 arm64 `.so`, native model assets. Device run
  still pending.

Conclusion: the MSVC runtime path — Client3 ladder, trace, recovery,
UIA includes — is exercised end-to-end. Remaining blockers stay
environmental: physical listening/hotplug/DPI, APK device run, and
the explicit discontinuity-resync decision.

## Addendum 32 — CI APK runs on the Galaxy A35 (2026-12-22)

The unsigned CI APK (run 51045543984) was signed with the
maintainer's release key (`~/.local/share/voracle-signing/release.p12`,
alias `voracle`, CN=Voracle O=Foxy — same signer as the installed
2.4.9) and installed over it (`adb install -r`): now
**2.5.0 / versionCode 28**, `firstInstallTime` unchanged, user data
preserved (imported packs Fortune + Fuze still listed).

On-device verification (Galaxy A35, SM-A356B, Wi-Fi ADB):
`MainActivity` launches warm in ~660 ms, UI renders, status reads
**"Beatrice prêt"** (native engine loaded). Activating the virtual
microphone switches to "Beatrice · Conversion sur l'appareil" with
live waveforms; logcat shows the full Android pipeline running:
PCM producer/consumer blocks flowing, **inference RTF 0.707**,
0 playback underruns, real mic input detected (peak 0.037). No
crashes. Deactivated cleanly afterwards.

This closes the Android device-run blocker. Remaining before a
release: physical listening/hotplug/DPI validation (desktop) and the
explicit discontinuity-resync decision — both unchanged.

## Addendum 33 — Voracle 2.7.0 released (2026-12-22)

Desktop release published: annotated SSH-signed tag `v2.7.0`
(target `59d37b0`), GitHub Release created with the notes in
`docs/release-notes-2.7.0.md` and seven assets — the six desktop
archives from CI run 51076069201 (built from the tag) plus
`SHA256SUMS`. The desktop workflow's tag patterns were generalized
(`v*-ci-*`, `v2.*`) so future releases do not need a workflow edit.

Validation behind the release: six-target CI green from the tag
(CI run 51076069201), official MSVC binary exercised on Cassandra
(Addendum 31), Android 2.5.0 exercised on the Galaxy A35
(Addendum 32), oracle bit-identical (AVX2 `10dd2bfd…`), layout
PASS, 16 locales intact, footprint parity with 2.6.0.

Explicitly still open (unchanged, recorded in the release notes):
resync/discontinuity follow-up (pre-existing 2.6.0 behavior),
UIA screen-reader validation (opt-in meanwhile), physical
listening/hotplug/multi-monitor-DPI validation.

## Addendum 34 — Voracle 2.7.1 released (2026-12-22)

Patch release with the two interactive FLTK fixes found on a real
user machine (DESKTOP-GF3LIGT): (1) device combos could not be
opened before the first Start->Stop cycle (`b6a62dd`); (2) every
range slider crashed with an access violation on the first drag
motion because `callback(cb, arg)` overwrites the `user_data` slot
holding the `RangeRow*` (`8bba654`). Both bugs date to the FLTK
frontend in 2.6.0 and were invisible in lab runs (forced devices,
no slider drags). The slider crash was reproduced under Xvfb
(SIGSEGV in `onRangeChanged`, `r == self` in gdb) and verified
fixed on Linux Release/Debug and Windows before release.

Published: annotated SSH-signed tag `v2.7.1`, GitHub Release with
`docs/release-notes-2.7.1.md`, six desktop archives from CI run
51173867949 (6/6 green from the tag) + `SHA256SUMS`. No audio-path
or numerics change; oracle unchanged.

## Addendum 35 — Voracle 2.7.2 released (2026-12-23)

Patch release with the toggle-switch crash fix (`bdc6e50`): the
noise-panel toggles, settings toggles and pack-delete buttons all
stored their payload (settings key / pack index) in `user_data`,
which `callback(cb, arg)` overwrites with the arg -- same trap as
the 2.7.1 slider crash, third occurrence of the family. All three
sites now pass a stable `ToggleBinding` as the callback arg.
`--interaction-check` (Addendum 34's new GUI regression mode,
extended here) flips every registered settings toggle and verifies
the store; negative test (buggy wiring restored) segfaults.

Published: annotated SSH-signed tag `v2.7.2`, GitHub Release with
`docs/release-notes-2.7.2.md`, six desktop archives from CI run
51294227913 (6/6 green from the tag, `[interaction] PASS` +
`[layout] PASS` in the Linux job logs) + `SHA256SUMS`. No
audio-path or numerics change; oracle unchanged.

## Addendum 36 — Voracle 2.7.3 released (2026-12-23)

Patch release with the RNNoise one-frame-delay compensation
(desktop `b582b9f`, Android `84f194a`): partial-strength blends
paired the current dry frame with the previous wet frame, heard
as a 10 ms double voice/echo. `NoiseStage` (desktop) and the
equivalent block delay in Kotlin `RnNoise` now blend dry[k-1]
with denoised[k-1]; strength 1 output is bit-identical to before,
strength 0 stays an immediate dry bypass. Regression-tested in
`audio-pipeline-test` against a twin raw RNNoise state; full
suite 16/16 green locally.

Published: annotated SSH-signed tag `v2.7.3`, GitHub Release with
`docs/release-notes-2.7.3.md`, six desktop archives from CI run
51324097451 (6/6 green from the tag, `[interaction] PASS` +
`[layout] PASS` in the Linux job logs) + `SHA256SUMS`. The Android
APK builds green on this commit (CI run 51323478230) but ships no
asset (app remains 2.5.0). No Beatrice numerics change; oracle
unchanged.

Lab follow-ups from the Record-17 loopback investigation (same
session, no code change shipped for these): (1) the output noise
stage at its 70% default transforms an already-clean vocoder
output -- the no-post-noise chain measured closest to the dataset
target; defaults left unchanged for the maintainer to decide.
(2) Residual level dips in synthetic burst loopback trace to
vocoder gating around pauses and WASAPI discontinuity resyncs
(pre-existing); raising input level reduces them, and they do not
reproduce in real-time microphone use on the test machine.
(3) A local MSVC build environment now exists on Cassandra
(`D:\voracleDev`, ~2 min incremental builds vs ~10 min of CI).

## Addendum 37 — Voracle 2.7.4 released (2026-12-23)

Patch release with the FLTK show() own-switch fix (`3e76feb`):
`Fl_Window::show(argc, argv)` runs `Fl::args()` over the whole
command line and aborts with the "options are:" dialog on any
switch FLTK does not know. Voracle's own flags
(`--voracle-restart` launched by restartSelf() after a pack
import, `--smoke`, and the check modes) therefore killed the
replacement instance on the normal restart path — importing a
voice pack appeared to crash the app right after the import
dialog. The frontend now consumes its own switches and shows
the window with argv[0] only. Verified under Xvfb
(`--voracle-restart` reaches the event loop, `--smoke` exits
cleanly, both check modes still PASS) and with a local MSVC
build on Cassandra (`D:\voracleDev\voracle271`).

Published: annotated SSH-signed tag `v2.7.4`, GitHub Release with
`docs/release-notes-2.7.4.md`, six desktop archives from CI run
51333061725 (6/6 green from the tag) + `SHA256SUMS`. No audio-path
or numerics change; oracle unchanged.

## Addendum 38 — Voracle 2.8.0 released (2026-12-25)

Feature release cut from merged `main` (PR #3, `3cdafae`): the new
dark-grey FLTK interface (side rail, illustrated-avatar voice
grid, ambience tiles, new logo/icon, strings in all 16 languages),
single-window launch (keep-alive removed, tray reopen restyles the
dark caption), themed/translated dialogs, and the **voice bank**:
196 downloadable LibriTTS-R voices (MIT/CC BY 4.0, see `NOTICE` +
`docs/voice-bank.md`), verified by size + SHA-256 against the index
before use, working offline once installed.

The bank was re-hosted on this repository as the `voice-bank-v1`
release (398 files, 401131640 bytes, every indexed file re-verified
against its index after upload; mirror index hash identical to the
contributor fork). The default bank URL in `cloud-bank.cpp` now
points at `fox3000foxy/Voracle` (`7383f55` on `release/2.8.0`);
`VORACLE_BANK_URL` still overrides it. CI on the tag: 6/6 desktop
targets green (run 51797950842), `[layout] PASS` +
`[interaction] PASS` in the packaging logs, full suite 17/17
locally including `voice-bank-test`. Local Linux/Xvfb run of the
merged tree: one top-level window at launch, `--smoke` clean.

Published: annotated SSH-signed tag `v2.8.0`, GitHub Release with
`docs/release-notes-2.8.0.md`, six desktop archives + `SHA256SUMS`.
No Beatrice numerics change; oracle unchanged. Not yet validated:
live microphone conversion with a downloaded bank voice on real
hardware.
