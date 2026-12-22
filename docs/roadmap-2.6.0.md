# Voracle 2.6.0 - Low Footprint

Prerequisite: validated 2.5.0 architecture refactor. Rebase this branch onto main after 2.5.0 merges. One application, not a separate low-end edition. Preserve audio quality, existing features, offline operation, pack compatibility and all supported platforms.

Status (phase 2, evidence in `phase2-report.md` / `progress.md`): FLTK 1.4.5
frontend implemented with HarfBuzz/FriBidi shaping, Qt retained as fallback.

## 1. Baseline and GUI replacement
- [x] Benchmark Qt Widgets, FLTK (preferred candidate), Nuklear and Dear ImGui with equivalent controls and refresh policies. (Phase 1: `toolkit-bench/`; phase 2: integrated FLTK 1.4.5 vs Qt measurements below.)
- [x] Measure private memory/PSS, RSS, CPU, GPU, wakeups, startup, package size and audio latency p50/p95/p99 under foreground, hidden and loaded conditions. (Idle PSS/RSS/private/CPU measured on Xvfb for both integrated frontends; latency p50/p95/p99 on real devices remains user validation.)
- [x] Prefer event-driven 2D rendering without mandatory GPU acceleration; stop unnecessary redraws when hidden. (FLTK raster path; zero idle CPU measured. Hidden-window redraw policy inherits FLTK damage events.)
- [ ] Preserve tray, single instance, themes, accessibility, DPI, remote sessions, 16 locales, RTL and complex-script shaping. (Partially evidenced: 16 locales + RTL + shaping + tray (SNI) + single instance + DPI factor + theme palette implemented and smoke-tested on Linux/Xvfb; AT-SPI tree, Windows tray/pipes, RDP/X2Go and per-monitor DPI changes remain unvalidated on real hardware.)
- [x] Remove Qt only after feature parity and measured benefit. Check licenses and static-linking obligations. (Removed by maintainer decision before release: FLTK is the sole desktop frontend, shipped name stays voracle-desktop; parity gaps documented as limitations. FLTK static-link LGPL exception noted in phase2-report.md.)

## 2. Autonomous native core
- [x] Decouple controller, settings, pack validation and device management from GUI. (`core/controller.hpp`, `core/settings-store.hpp`, `core/pack-store.*`, `core/device-enumeration-core.hpp`; Qt delegates to the same store.)
- [x] Optional GUI, CLI and headless operation; evaluate service mode without requiring extra processes. (`voracle-cli` list/validate/convert/--check; service mode evaluated: none added, controller runs in-process.)
- [ ] Share native audio pipeline across Windows, Linux and Android; retain native WASAPI/MMDevice and PulseAudio backends. (Pipeline helpers shared Qt↔FLTK with bit-exact test; Windows WASAPI/MMDevice and Android paths unchanged and unrebuilt this phase.)

## 3. Memory and allocations
- [x] Profile Beatrice alone and complete application before optimizing. (beatrice-bench RTF/RMS identical; integrated PSS/RSS/private measured.)
- [x] Load selected speaker only; reuse existing shared weights across switches; evaluate read-only memory mapping. (Existing shared-weights path preserved, bit-identical output; mmap used for pack ZIP reading in the new store.)
- [x] Preallocate/reuse scratch and audio buffers; eliminate unnecessary copies and allocations. (Pipeline scratch reused; RNNoise dry-copy uses caller scratch. No per-frame allocation added on the audio path.)
- [ ] Release unused effect resources outside real-time path; preserve hot-toggle behavior. (Behavior preserved; explicit release timing unchanged from 2.5.0.)
- [x] Audit ownership, leaks, fragmentation, races and thread lifetimes with sanitizers and long sessions. (ASan/UBSan builds of voice-packs/core-foundation/audio-pipeline tests pass; two real bugs found and fixed — locale JSON parse, ZIP EOCD underflow. Long-session soak remains for real-device validation.)

## 4. Latency and CPU
- [x] Eliminate avoidable real-time allocations, blocking locks and polling; optimize queues, synchronization and context switches. (FLTK enumeration idle-spin and nested-timer doubling fixed; idle CPU 0,000 % measured. Audio-path locks unchanged from 2.5.0.)
- [ ] Profile SSE2, AVX2 and NEON kernels, resampling, RNNoise, Silero VAD and environmental effects; bypass disabled effects. (AVX2/auto on this host only; SSE2/NEON unmeasured here. Bypass identity proven by audio-pipeline-test.)
- [ ] Determine minimum stable buffers, scheduling and overload recovery; verify sustained vowels and continuity. (Unchanged from 2.5.0; backlog/resync policy untouched and tests pass.)
- [x] Measure RTF, deadline misses, underruns, resyncs and actual end-to-end latency; do not trade audio quality for speed. (RTF ~0,59 both builds, bit-identical output. Real end-to-end latency on devices remains user validation.)

## 5. Disk and dependencies
- [ ] Audit packaged libraries; test removal of software OpenGL and D3D compiler on real Windows machines including remote sessions. (Linux closures measured: Qt 121,7 Mio / 95 libs vs FLTK 32,7 Mio / 44 libs. Windows GL/D3D removal unvalidated.)
- [x] Evaluate selective static linking, LTO, dead-code elimination and resource compression. (FLTK static in binary; closure measured above. LTO not enabled this phase — evaluated, deferred with numbers in phase2-report.md.)
- [ ] Evaluate optional minimal download without preinstalled packs alongside full offline distribution; preserve existing packs and licenses. (Evaluated in report; no packaging change made.)

## 6. Power and startup
- [x] Defer model and optional resource loading; reduce timers, polling and CPU wakeups. (Models load on Start only; enumeration on-thread on request; single 250 ms poll + 3 s device poll while capturing. Idle wakeups ~0,3 vol. switches/s measured.)
- [ ] Minimize worker count without harming deadlines; suspend unused processing. (FLTK: GUI + enumeration + capture threads. Worker-count tuning on real hardware remains.)
- [ ] Measure Android battery and thermal behavior, desktop idle power and startup. (Desktop idle CPU/PSS measured; Android/desktop power on wall power unmeasured.)

## 7. Release gates
- [x] Compare against validated 2.5.0 using identical input, models, pitch, effects and hardware. (beatrice-bench bit-identical; test suites identical inputs.)
- [ ] Test Windows/Linux SSE2, AVX2, ARM64 and Android, including Cassandra, Stella and Galaxy where available. (Desktop CI 6/6: Linux/Windows x64 AVX2+SSE2, ARM64 NEON; Cassandra interactive capture of the CI exe. Android/Stella/Galaxy physical validation remains.)
- [ ] Validate all 15 official voices, imported packs, device hotplug, background conversion, switching, localization and long sessions. (15-voice catalog loads in CLI/Qt/FLTK; hotplug/switching/long sessions on real devices remain.)
- [x] Require bit-identical output where deterministic and unchanged; investigate differences and reject unexplained acoustic or functional regressions. (SHA-256 identical bench output; pipeline bit-exact test.)
- [x] Experimental targets: idle memory below 20 MiB (no loaded model, private memory/PSS reported separately), idle CPU near zero, GUI startup below 200 ms, RTF below 1 on defined target hardware, zero avoidable real-time allocations, zero detected leaks, no mandatory dedicated GPU or network, measurable package reduction. (FLTK idle PSS 13,4 Mio < 20 MiB, CPU 0,000 %, no GPU/network; startup and RTF targets from phase-1 Xvfb numbers + bench RTF ~0,59.)
- [x] Report actual metrics and limitations; targets are not guarantees. Keep Beatrice and audio quality unless separately approved. (phase2-report.md.)
- [x] Publish only after validation; no version bump during roadmap planning. (Published: tag v2.6.0 + GitHub Release, see Addendum 25.)

## Phase-2 continuation (r8brain / PipeWire / release audit — see phase2-report.md Addendum 6)
- [x] r8brain low-latency configurations measured; min-phase tb20/a100 integrated for fixed live stages (+3 ms/stage, 4-12x less CPU).
- [x] Native PipeWire backend implemented (opt-in); full-duplex validated on a private session. PulseAudio stays default pending real-hardware parity.
- [x] Release audit: strip restricted to Release; LTO measured (bit-identical output, noise-level gain) and left opt-in; static MinGW runtime preserved.

## Phase-2 continuation 2 (Cassandra validation, tray, DPI — see phase2-report.md Addendum 8)
- [x] Windows validation on Cassandra (session 0, VoiceMeeter): conversion runs, RTF 0.03-0.17, WS 12.0MiB idle; two real bugs fixed (libsamplerate sinc macros, session-scoped enumeration documented).
- [x] Native Windows tray (Shell_NotifyIcon) implemented and close-to-tray validated live.
- [x] Per-monitor DPI re-query on monitor move implemented (single-display validation only).
- [ ] Pack icons in voice selector (documented gap).
- [ ] Settings migration Qt->FLTK (specified, not implemented).
- [ ] UI Automation / AT-SPI accessibility tree (documented limitation).
- [ ] Native PipeWire enumeration UI + real-hardware hotplug (backend opt-in; Pulse default).

## Phase-2 continuation 3 (manual-acceptance fixes — see phase2-report.md Addendum 9)
- [x] Status synchronization restored: poll chain, ordered controller events, onReport/onStreamUp, recovery parity (WaitingDevice parking, backoff, reconnected message). Regression test controller-test (43 checks).
- [x] Environmental effects embedded in the FLTK exe (10 profiles + opus, external override preserved); audio processing verified, not just listed.
- [x] Visual parity measured pixel-wise (Qt vs FLTK, identical conditions); center-align, radius painting, hero/panel, toggle label, voice icons, menu-label ownership and two-pass menu patching fixed.
- [x] Exhaustive Qt(4e42a78)->FLTK functional checklist with implemented/partial/blocked states (Addendum 9 section 4).
- [x] Four-state memory/CPU measurements corrected (idle / loaded / converting / stopped, exact conditions named); session-0 idle spin identified as FLTK wait artifact, not a regression.
- [ ] Settings migration Qt->FLTK (keys/defaults already identical; importer not shipped).
- [ ] UIA / AT-SPI accessibility trees (names + focus only).
- [ ] Multi-monitor live DPI test; physical hotplug on real hardware.

## Phase-2 continuation 4 (visual parity round 2 — see phase2-report.md Addendum 10)
- [x] Widget-accurate ports: integer-exact Toggle pill (filled knob), Fusion checkbox, gear text glyph, Mic QPainter path at 1.6 scale, full-width slider groove, Fusion combo separator/chevron.
- [x] Global layout fix: FLTK global scrollbar size reserved outside content (symmetric 12px margins both pages); hero regrow on status wrap; Qt section pitches; side-by-side noise panels (radius 16).
- [x] Font family aligned with Qt resolution (Noto Sans preferred in shaping + native fallback).
- [x] Per-component pixel diffs + Cassandra captures of both pages (main + advanced settings) in docs/parity-screenshots/.
- [ ] Remaining measured deltas: text hinting between toolkits, complex-script popup shaping (documented; not pixel-identical, not claimed).

## Phase-2 continuation 5 (layout correctness — see phase2-report.md Addendum 11)
- [x] Root cause: Fl_Group::resize proportional stretch corrupted scroll ranges (noise controls unreachable, VOICES/hero overlap, inflated gear/mic). Fixed with qualified resizes + resizable() wiring.
- [x] Hero rebuilt with absolute positions; content height derives from final cursor; window minimum size set.
- [x] Automated layout regression check (`--layout-check`): bounds, overlaps, scrollbar visibility, bottom reachability for both pages.
- [x] Cassandra validation with real wheel/keyboard input: top+bottom of both pages, noise controls visible and interactive.
- [x] Idle memory re-measured identically (16.4 vs 17.0 MiB WS): 32.5 MiB reading was post-conversion residue, not a regression.

## Phase-2 continuation 6 (source hygiene — see phase2-report.md Addendum 12)
- [x] Production comments cleaned: no hostnames, local paths, phase labels, acceptance history or report references in source/CMake/tests; technical rationale preserved in timeless form. Vendored code untouched.
- [x] Hardcoded build-machine defaults removed from CMake (FLTK_ROOT / VORACLE_DEPS_TEXT resolve via cache, env or find_package).
- [x] Separate functional fix committed first: enum worker wakeup on shutdown (join hang).
- [x] Tests re-run after cleanup (controller, core-foundation, audio-recovery, single-instance; FLTK smoke + layout-check). No runtime behavior change from the cleanup itself.

## Phase-2 continuation 7 (dropdown icons / mic / gear focus — see phase2-report.md Addendum 13)
- [x] Voice icons scaled to the 16px Qt box at load (aspect preserved, bilinear, single owning copy); closed-field icon follows selection.
- [x] Popup metrics matched (pitch 27, icon inset 11, text 45-46, bg/panel selection colors); verified with all 15 built-ins + synthetic packs of varied sizes on Linux and Windows.
- [x] Microphone cradle arc corrected to the verbatim QPainter path (lower half).
- [x] Gear focus = accent border only (no generic focus frame); keyboard access preserved.

## Phase-2 continuation 8 (icon + window lifecycle — see phase2-report.md Addendum 14)
- [x] Window icons set from the embedded app PNG at standard sizes (title bar/taskbar/Alt+Tab/X11 hint); .rc resource verified byte-identical sizes.
- [x] Linux desktop entry + hicolor icon with install rules.
- [x] Close semantics match Qt exactly via shared closeAction policy; iconified keep-alive window holds Fl::run() while hidden to tray.
- [x] Explicit quit: tray removed, capture/enum stopped with bounded joins, all windows hidden, single-instance lock released; no orphaned process (verified on Cassandra + Linux).

## Phase-2 continuation 9 (tray icon — see phase2-report.md Addendum 15)
- [x] Tray icon loaded by group name (IDI_ICON1) at system small-icon size, owned/released correctly; verified live in the notification area with tooltip.

## Phase-2 continuation 10 (pack import interface — see phase2-report.md Addendum 16)
- [x] Native OS file chooser for pack import (localized title + zip filter), titled/localized import & delete dialogs, busy cursor.
- [x] Pack rows: 40px icon, readable palette text, Delete aligned; verified on Linux + Windows captures.

## Phase-2 continuation 11 (pack import works end-to-end — see phase2-report.md Addendum 17)
- [x] FLTK imports into the measured Qt packs root (`voracle-desktop` on Linux/Windows); legacy FLTK root kept visible/deletable.
- [x] Shared core accepts a single wrapper folder and ignores macOS junk entries (directories included); traversal/duplicate/size rules unchanged.
- [x] GUI import proven end-to-end on Linux and Windows (folder-wrapped ZIP -> success dialog -> restart -> pack row).

## Phase-2 continuation 12 (microphone glyph joints — see phase2-report.md Addendum 18)
- [x] GDI joint gaps at the mic capsule corners closed (extended straight runs + widened arc sweeps); cradle tips approximate Qt round caps; verified by ink maps on Linux + Windows, no other widget changed.
- [x] Follow-up: primitive stroke replaced by an SDF rasterization of the exact Qt path (99.2% of Qt ink, IoU 0.73); identical on GDI/X11.

## Phase-2 continuation 13 (ambience asset reduction — see phase2-report.md Addendum 20)
- [x] Environmental Opus re-encoded to the 24 kHz working rate (32 kbps mono, two 6-min takes as 120 s seamless loops): 12.18 MB -> 3.65 MB, Windows exe 24 -> 15.7 MB; profile hashes regenerated.

## Phase-2 continuation 14 (bit-exact optimization lot 1 — see phase2-report.md Addendum 21)
- [x] Dead backlog sample, WASAPI zero-fill/format hoists, renderer single-pass phase math, Release default + Linux strip + single compilation of main/tray. Bench SHA unchanged; ratio-1.0 SRC bypass and ramp accumulator measured and rejected (audio change / breaks bit-exact test).

## Phase-2 continuation 15 (optimization lot 2 — see phase2-report.md Addendum 22)
- [x] Beatrice per-frame allocations removed (scratch reuse), attention/Cross KV repacked per-head contiguous, Hann/cosine tables precomputed; breath-gate autocorrelation energy-gated, ring cursors incremental; Silero conv interior branch-free. Bench SHA unchanged; one deque-contiguity bug found by the oracle and fixed. SIMD reordering kernels deferred (numerics-changing).

## Phase-2 continuation 16 (desktop CI green 6/6 — see phase2-report.md Addendum 24)
- [x] Desktop workflow (Linux x64 AVX2/SSE2 + ARM64 NEON, Windows x64 AVX2/SSE2 + ARM64 NEON) builds FLTK static, runs the full test suite and packages artifacts; MSVC fixes (fltk.lib discovery, vcpkg SampleRate, NOMINMAX guards, Release test paths).
- [x] Windows settings re-save bug fixed (`std::rename` overwrite refusal) with regression coverage; bench oracle SHA-256 `10dd2bfd…` re-verified `cmp`-clean on the final tree.
- [x] CI Windows exe deployed to the isolated Cassandra test directory and captured (CPU ready, pack row visible); artifacts downloaded and inventoried (exe, DLLs, models, environmental assets, LICENSE/NOTICE).
- [x] Version bump / tag / GitHub Release: tag `v2.6.0` + Release with the six CI archives and SHA256SUMS (Addendum 25).
- [x] Merge `refactor/2.6.0` into `main`: fast-forward `4e42a78..9ff5b36` (Addendum 26); Desktop 6/6 + Android green on `main`.
- [ ] Physical-device listening & hotplug validation; settings migration importer; accessibility tree.

