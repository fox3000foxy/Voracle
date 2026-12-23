# Voracle 2.7.4 — Release notes

Patch release on top of 2.7.3. One startup bug fixed; no audio-path
or numerics change (deterministic bench oracle SHA-256
`10dd2bfd…` unchanged), no settings-format change, no UI/layout
change.

## Fixes since 2.7.3

- **Importing a voice pack could kill the app on restart.** After a
  successful pack import, Voracle relaunches itself with its own
  `--voracle-restart` switch. The FLTK frontend passed the whole
  command line to `Fl_Window::show(argc, argv)`, which parses it as
  FLTK options and aborts with an “options are: …” error dialog on
  any switch it does not know — including ours. The replacement
  instance therefore died right after the import. Voracle now
  consumes its own switches (`--voracle-restart`, `--smoke`, and
  the `--layout-check` / `--interaction-check` test modes) itself
  and shows the window with only `argv[0]`, so no FLTK options
  dialog can appear on these paths.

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
APK asset in this release (the Android app is unchanged since 2.7.3;
it remains versioned 2.5.0).
The Official Flamingo model pack is unchanged and staged from the
existing `models-beatrice-native-v1` release.

Everything else from 2.7.x stands (see `release-notes-2.7.0.md`,
`release-notes-2.7.1.md`, `release-notes-2.7.2.md` and
`release-notes-2.7.3.md`). Still open, unchanged: the
discontinuity-resync follow-up, UIA screen-reader validation
(opt-in meanwhile), and physical listening/hotplug/multi-monitor-DPI
validation.
