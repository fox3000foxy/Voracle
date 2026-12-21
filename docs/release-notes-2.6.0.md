# Voracle 2.6.0 — Release notes

Scope: desktop (Windows/Linux). The Android app is unchanged from 2.5.0
(same UI and engine; only the shared ambience assets below were reduced,
with profile hashes regenerated). Full diff vs 2.5.0: 48 commits,
216 files. Measured evidence and limitations are in
`phase2-report.md` (Addenda 1-24); this file is the user-facing summary.

The shipped executable keeps its 2.5 name everywhere:
`voracle-desktop` (Linux) / `voracle-desktop.exe` (Windows), including
the new FLTK build (output renamed via CMake `OUTPUT_NAME`; the CMake
target keeps its internal name). Installs, shortcuts and the Linux
`.desktop` entry are unaffected by which frontend is used.

## Highlights

### New FLTK frontend (Qt removed)
- A complete FLTK 1.4.5 frontend with measured parity against the Qt
  reference (Addenda 9-16): same layout, palette, widgets, scrolling,
  16 locales, RTL/complex-script shaping, tray (Linux SNI + Windows
  `Shell_NotifyIcon`), single instance, close-to-tray lifecycle.
- The Qt frontend is removed in this release: FLTK is now the only
  desktop frontend, and the shipped executable keeps its 2.5 name
  (`voracle-desktop` / `voracle-desktop.exe`). Shared headers moved to
  `core/`, translations to `i18n/`, the test suite is Qt-free and runs
  via `cmake -S tests`. (The last Qt build remains available as
  Voracle 2.5.0.)
- Measured footprint (Linux/Xvfb, integrated Release apps, idle):
  FLTK PSS ~13-14 MiB vs Qt ~49-96 MiB (~3x less), RSS ~19 MiB vs
  ~58 MiB, idle CPU 0.000% both, startup to first window comparable
  (~250 ms median cold). Windows exe 12.2 MiB (CI MSVC build) vs the
  36.3 MiB Qt shared deployment (-66%); only `samplerate.dll` and
  `libz.dll` ship alongside.
- Audio output is bit-identical to 2.5.0 (deterministic bench oracle
  SHA-256 unchanged across all 2.6 changes).
- Desktop CI is green on all six targets (Linux/Windows x64 AVX2 +
  SSE2, ARM64 NEON): app + full test suite + packaging; the final
  Windows exe was captured running on Cassandra.

### Low-footprint core
- GUI-independent core extracted and shared by Qt/FLTK/CLI: session
  controller (ordered coalescing event queue), settings store, pack
  store, single-instance transports, device enumeration, text
  shaping, locale resolution.
- r8brain resampling for the fixed internal stages (48k->16k,
  24k->48k, breath downsample): measured 4-12x less resampler CPU
  and 20-100 dB deeper stopband (Addendum 6a). libsamplerate remains
  the device-rate default. Opt-in build flag, on by default.
- Per-frame allocation removal and KV-cache repacking in the Beatrice
  path, breath-gate/Silero hot-path tightening (Addendum 22) --
  bit-exact, mostly jitter/cache wins.
- Environmental ambience assets re-encoded to the 24 kHz working
  rate (32 kbps mono; the two ~6 min takes are now seamless 120 s
  loops): 12.2 MB -> 3.65 MB (-70%).

### Headless CLI (`voracle-cli`)
- `list-voices`, `--check`, `validate-pack`, offline
  `convert in.wav out.wav --voice <id>` (48k->16k->Beatrice->48k)
  with correct exit codes.

### Opt-in audio backends (defaults unchanged)
- Native PipeWire backend (`VORACLE_LINUX_PIPEWIRE`, off by default;
  PulseAudio stays the Linux default), ALSA backend
  (`VORACLE_LINUX_ALSA`). Windows WASAPI/MMDevice native as in 2.5.

## Fixes since 2.5

- Pack import actually works end-to-end (Addendum 17):
  - FLTK now imports into the same packs root Qt uses
    (`~/.local/share/voracle-desktop/voice-packs` on Linux honoring
    `XDG_DATA_HOME`, `%APPDATA%\voracle-desktop\voice-packs` on
    Windows) instead of its own `$HOME/.local/share/Voracle/...`
    directory; packs under the old FLTK root stay visible/removable.
  - ZIPs wrapped in a single folder (the common "compress the
    folder" shape) now import; macOS junk entries (`__MACOSX/`,
    `.DS_Store`, junk directories included) are skipped.
  - Backslash entry names normalized to `/` at parse time
    (Windows-created archives); chooser errors are reported instead
    of silently ignored. Native OS file chooser with localized
    titles, busy cursor, 40 px pack icons.
- Status freeze: dead poll chain + single-slot event overwrite
  fixed; `ReportUpdated` now emitted (Addendum 9).
- Shutdown hang: enumeration worker wakeup on stop (Addendum 9).
- Layout corruption: bounds-only resizes now use qualified
  `Fl_Widget::resize` (Addendum 11), hero rebuilt, window minimum
  size, automated `--layout-check` regression test.
- Tray icon (group-name `IDI_ICON1` load), window icons at all
  standard sizes, Linux `.desktop`/hicolor install rules,
  close-to-tray lifecycle with bounded joins (Addenda 14-15).
- Voice dropdown icons at native 16 px, closed-field icon follows
  selection; microphone glyph re-rasterized to match Qt exactly
  (Addenda 13, 18-19).
- Windows single-instance ack bug + overlapped-pipe churn fixed
  (Addendum 3).
- Windows settings re-save: MSVC `rename` refused to overwrite, so
  settings saves after the first one silently failed; fixed to
  replace-then-rename (Addendum 24).
- Production sources cleaned of development-environment traces
  (Addendum 12); default build type is now Release.

## Known limitations (explicit)

Desktop/FLTK:
- No UIA/AT-SPI accessibility tree (accessible names + keyboard
  focus only). Settings from a 2.5 Qt install are not auto-migrated
  (keys/defaults already identical; the importer is specified but not
  shipped -- re-selecting preferences takes a minute).
- Residual measured deltas vs Qt: text hinting between toolkits and
  complex-script popup shaping (documented, not pixel-identical).
- All six desktop targets build and pass the test suite in CI, and
  the Windows exe renders on Cassandra; multi-monitor live DPI,
  real-hardware hotplug and physical mic/speaker listening remain
  to be validated on real devices.

Android:
- App code unchanged from 2.5.0 (no commits). Only the shared
  ambience assets were reduced; Android's copy-time SHA-256
  verification passes with the regenerated profile hashes.
- Android pack import still rejects folder-wrapped ZIPs (desktop
  accepts them) -- a known divergence.
- Battery/thermal behavior unmeasured (no device available).

Ambiences:
- Two recordings (forest, strong wind in trees) replaced their
  ~6 min takes with seamless 120 s loops (the presets loop them
  indefinitely, 16-40 dB under the voice). Listening validation of
  the two loops is pending.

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
APK in this release: the Android app is unchanged from 2.5.0 (use
`Voracle-2.5.0-android-arm64.apk` from the 2.5.0 release). The
Official Flamingo model pack is unchanged and staged from the
existing `models-beatrice-native-v1` release.
