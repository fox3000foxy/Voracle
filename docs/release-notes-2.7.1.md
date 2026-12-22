# Voracle 2.7.1 — Release notes

Patch release on top of 2.7.0. Two interactive bugs in the FLTK
frontend fixed; no audio-path or numerics change (deterministic
bench oracle SHA-256 `10dd2bfd…` unchanged), no settings-format
change, no UI/layout change.

## Fixes since 2.7.0

- **Range sliders crashed on drag.** Every settings slider (Input /
  Output volume, pitch, audio buffer, breath attenuation, and the
  environment profile sliders) crashed with an access violation on
  the first drag motion. Root cause: the slider wiring stored the
  row pointer in `user_data`, then `callback(cb, &app)` overwrote
  that same slot with the app pointer, so the callback read the app
  object as a slider row. The row now travels as the callback
  argument and the owning app pointer rides in the row struct.
  Reproduced under Xvfb (SIGSEGV backtrace in `onRangeChanged`),
  verified fixed on Linux (Release + Debug) and on the reporting
  Windows machine. Present since the FLTK frontend (2.6.0);
  invisible in lab runs, which never drag sliders.

- **Microphone / Output menus could not be opened.** The two device
  combos are created deactivated and were only re-activated by a
  completed Start→Stop cycle, so on a fresh launch they stayed
  unopenable forever — users were stuck on "Default" with no way to
  select a microphone or output device. Both combos are now enabled
  as soon as a device enumeration is applied (and capture is not
  running). Verified via UIA on Windows (`enabled=True` at startup
  for both combos) and by the populated menus themselves. Also
  present since 2.6.0; lab runs forced devices via environment
  variables, which masked it.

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

Everything else from 2.7.0 stands (see `release-notes-2.7.0.md`).
Still open, unchanged: the discontinuity-resync follow-up, UIA
screen-reader validation (opt-in meanwhile), and physical
listening/hotplug/multi-monitor-DPI validation.
