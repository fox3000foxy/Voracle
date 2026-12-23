# Voracle 2.7.2 — Release notes

Patch release on top of 2.7.1. One interactive bug fixed; no
audio-path or numerics change (deterministic bench oracle
SHA-256 `10dd2bfd…` unchanged), no settings-format change, no
UI/layout change.

## Fixes since 2.7.1

- **Input/Output switches crashed on click.** The noise-reduction
  toggles on the main page (Input / Output) — and the settings-page
  toggles (Output AGC, Breath gate) — crashed with an access
  violation on the first click. Same root cause as the 2.7.1 slider
  crash: the settings key was stored in `user_data`, then
  `callback(cb, &app)` overwrote that slot with the app pointer, so
  the callback interpreted the app object as a `const char*` key.
  The voice-pack **Delete** buttons carried the same trap on their
  pack index (silently inert). All three sites now pass a stable
  binding struct (owner + widget + owned key copy) as the callback
  argument instead.

- **Regression coverage.** `--interaction-check` now also flips
  every registered settings toggle (noise panels, settings rows,
  source enhancement) and verifies the settings store follows,
  in addition to the device-combo and range-slider checks from
  2.7.1. The check runs in CI on all six desktop targets; restoring
  the buggy wiring makes it segfault, as verified locally.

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

Everything else from 2.7.x stands (see `release-notes-2.7.0.md` and
`release-notes-2.7.1.md`). Still open, unchanged: the
discontinuity-resync follow-up, UIA screen-reader validation
(opt-in meanwhile), and physical listening/hotplug/multi-monitor-DPI
validation.
