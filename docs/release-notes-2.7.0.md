# Voracle 2.7.0 — Release notes

Scope: desktop (Windows/Linux). The Android app remains versioned
2.5.0 (same UI/engine; the Kotlin pack store gained wrapper/CRC
parity with the desktop core — see below). Full diff vs 2.6.0:
28 commits. Measured evidence and limitations are in
`phase2-report.md` (Addenda 27-32); this file is the user-facing
summary.

The shipped executable keeps its name everywhere:
`voracle-desktop` (Linux) / `voracle-desktop.exe` (Windows). Audio
output is bit-identical to 2.6.0 (deterministic bench oracle
SHA-256 `10dd2bfd…` unchanged across every 2.7.0 change), all 16
locales and the UI/layout are unchanged.

## Highlights

### Windows audio: IAudioClient3 probing, typed errors
- WASAPI now probes `IAudioClient3` and uses the endpoint **default**
  engine period via `InitializeSharedAudioStream`, with automatic
  fallback to classic `IAudioClient` on any failure. The granted
  periods are reported in the log; no minimum-period grabbing in
  production (the current engine period on the test topology is
  10 ms).
- Stream failures are typed (`WasapiError` with HRESULT/phase), so
  recovery can distinguish "device gone" from transient errors
  instead of treating every failure the same.

### Disconnect/reconnect recovery
- Recovery now tracks **both** endpoints (capture and render):
  losing the output device parks the session the same way losing
  the microphone does, instead of dying or spinning.
- Anti-flapping: repeated quick deaths are counted across
  park/return cycles, so a flapping device backs off instead of
  restarting in a tight loop; manual restart still resets the
  streak.
- MMDevice change notifications carry the endpoint id and feed the
  same controller, so unplug/replug is handled without polling
  surprises. Stale callbacks after stop are ignored.
- Settings saves are now atomic (`MoveFileEx` replace on Windows)
  and **report failures** instead of failing silently; the previous
  file is preserved on error.

### Settings migration from Qt 2.5
- On first run with no FLTK settings file, Voracle imports the old
  Qt 2.5 settings (Windows registry / Linux INI-conf) through a
  small whitelist parser with NUL-safe parsing and the usual
  clamping. No Qt dependency; unknown keys are dropped.

### Accessibility (Windows, opt-in)
- An in-process UIA bridge exposes the FLTK widget tree to screen
  readers (Invoke/Toggle/Value/RangeValue patterns). It stays
  **opt-in** (`VORACLE_UIA=1`) until screen-reader validation is
  complete; with it off there is no measurable overhead and no
  draw-path change. Linux AT-SPI is out of scope for this release
  (FLTK has no AT-SPI bridge to build on; accessible names +
  keyboard focus remain the floor).

### Latency instrumentation (opt-in, zero cost when off)
- `VORACLE_LATENCY_TRACE=1` emits a per-stage latency snapshot
  (periods, queue depths, breath-gate delay, clock positions) and
  a dynamic trace every 500 frames, including **resync attribution**
  (WASAPI discontinuities vs backlog policy, with dropped-sample
  counts per reset) and per-stage sample provenance.
- Bench modes (`VORACLE_BENCH_MODE=passthrough|resample|full|breath`)
  plus `cablebench` endpoint diagnostics for loopback measurements.
- Causal measurements on the test topology (recorder offset known
  to the sample): passthrough onset 233 ms, resample-only 226 ms —
  transport + resampling dominate; steady-state frame wall is
  ~10 ms against the 10 ms period budget.

### Android pack-store parity (app stays 2.5.0)
- The Kotlin `VoicePackStore` now matches the desktop rules:
  folder-wrapped ZIPs accepted, macOS junk skipped, and **CRC
  verification** added explicitly (the gap was found by shared
  malformed-ZIP fixtures run against both implementations).
  Shared fixtures (traversal, path-normalization collisions,
  wrapper ambiguity, symlinks, encryption flag, ZIP64, resource
  limits) are rejected identically by both stores.
- The 2.5.0 APK built by CI was installed and run on a Galaxy A35:
  native Beatrice loads ("Beatrice prêt"), virtual-mic conversion
  runs at RTF 0.707 with 0 underruns, mic input detected. An
  upgrade over 2.4.9 preserved user data and imported packs.

## Fixes since 2.6
- MSVC build fixes for the UIA bridge headers (SDK 26100 vs MinGW
  include nesting) — the Windows CI targets now compile the bridge
  first-hand.
- Settings write-failure tests (read-only destination / blocked
  tmp) on both POSIX and Windows semantics.
- Recovery tests: output-loss parking, streak kept through
  park/return, stop-during-recovery staleness in both park states.
- Beatrice: an experimental SIMD `axpyRow` was measured neutral in
  two A/B series and **removed**; numerics are exactly 2.6.0.

## Known limitations (explicit)
- **Resync behavior unchanged, now attributed**: under synthetic
  burst input while converting, WASAPI delivers discontinuity
  packets (~90 per 5 s window in the lab harness; 2 at startup in
  every mode) and the engine resets, dropping audio. Backlog-policy
  firings stay at 0 (max total backlog 10.8 ms vs the 150 ms
  threshold). This reproduces identically on official 2.6.0 — it is
  pre-existing, not a 2.7.0 regression — and a dedicated follow-up
  (discontinuity tolerance vs thresholds) is planned separately.
- UIA is opt-in and not yet validated with Narrator/NVDA; no AT-SPI.
- Physical validation still pending: real listening, hardware
  hotplug, multi-monitor DPI.
- Android ships no new APK in this release (app unchanged at
  2.5.0); use `Voracle-2.5.0-android-arm64.apk` from the 2.5.0
  release. The JNI pack-store mutualization remains deferred (no
  NDK on the build host; parity is validated, not shared code).

## Validation
- Desktop CI on this tag: all six targets green (Linux/Windows x64
  AVX2 + SSE2, ARM64 NEON) — app + full 16-test suite + packaging.
- The official MSVC x64 binary was run on the lab machine:
  conversion envelope and resync signature identical to 2.6.0 and
  to the MinGW build; 2.6.0-vs-2.7.0 idle/startup parity measured
  (PSS ~14.5 MiB both, idle CPU 0.0% both).

## Downloads
Desktop archives (built and tested in CI from this tag; each contains
`voracle-desktop` / `voracle-desktop.exe`, `models/`, `environmental/`,
LICENSE and NOTICE; Windows archives also carry `samplerate.dll` and
`libz.dll`):

- `Voracle-Linux-x64-avx2.tar.gz` — Linux x86-64, AVX2 (recommended)
- `Voracle-Linux-x64-sse2.tar.gz` — Linux x86-64, SSE2 baseline
- `Voracle-Linux-arm64-neon.tar.gz` — Linux ARM64 (NEON)
- `Voracle-Windows-x64-avx2.zip` — Windows x86-64, AVX2 (recommended)
- `Voracle-Windows-x64-sse2.zip` — Windows x86-64, SSE2 baseline
- `Voracle-Windows-arm64-neon.zip` — Windows ARM64 (NEON)

`SHA256SUMS` lists the SHA-256 of each archive. There is no Android
APK asset in this release (the Android app is unchanged at 2.5.0).
The Official Flamingo model pack is unchanged and staged from the
existing `models-beatrice-native-v1` release.
