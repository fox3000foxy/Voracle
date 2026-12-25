# Voracle 2.8.0 — Release notes

Scope: desktop (Windows/Linux). The Android app remains versioned
2.5.0 and is unchanged by this release. This is the first feature
release of the 2.7 line: it carries every 2.7.1–2.7.4 fix and adds
the new desktop interface and voice bank (PR #3). Audio numerics
are unchanged (deterministic bench oracle SHA-256 `10dd2bfd…`);
no settings-format change.

## Highlights

### New desktop interface
- Neutral dark-grey theme with a side rail, a voice grid with
  illustrated avatars, ambience tiles, and a new logo/icon.
  All new strings are translated in the 16 languages.
- **One window at launch:** the iconified 1×1 keep-alive window is
  gone — no second “Voracle” entry in the taskbar/Alt+Tab. Closing
  to the tray still keeps the app running, and reopening from the
  tray keeps the dark title bar.
- Dialogs are themed and translated (they were unreadable black on
  black); pack icons are centred in their cards.

### Voice bank (196 downloadable voices)
- A new page to search, filter, preview and download **196 extra
  voices** (110 women, 86 men) exported from the official Beatrice
  base checkpoint (MIT; LibriTTS-R data CC BY 4.0 — see `NOTICE`
  and `docs/voice-bank.md`). All voices share the phone/pitch/
  vocoder weights; each voice adds one speaker file.
- Nothing is contacted until the page is opened. Every file is
  verified against the size and SHA-256 in the bank index before
  use; installed voices work offline and show up without restart.
- The bank is hosted on this repository’s `voice-bank-v1` release
  (about 400 MB of static files). `VORACLE_BANK_URL` overrides the
  address at runtime.

### Fixes carried from 2.7.1–2.7.4
- Device menus openable from first launch; range sliders and
  Input/Output switches no longer crash on interaction.
- Partial-strength noise reduction no longer sounds like a double
  voice (RNNoise one-frame delay compensated, desktop + Android).
- Importing a voice pack no longer kills the relaunched app with
  FLTK’s “options are:” dialog.

## Known limitations (explicit)
- Live microphone conversion with a downloaded bank voice has not
  been validated on real hardware yet (download/select/delete and
  pack import were exercised in-app; the offline bench oracle is
  unchanged).
- The voice bank needs network on first download of each voice;
  installed voices then work offline.
- UIA stays opt-in (`VORACLE_UIA=1`, not yet validated with
  Narrator/NVDA); no AT-SPI. Physical listening/hotplug/
  multi-monitor-DPI validation remains pending, as does the
  WASAPI discontinuity-resync follow-up (pre-existing since 2.6.0).

## Validation
- CI on this tag: all six desktop targets green (Linux/Windows x64
  AVX2 + SSE2, ARM64 NEON) — app + full test suite (17 tests,
  including the new voice-bank index validation) + packaging,
  `--layout-check` and `--interaction-check` in the packaging step.
- The merged interface was additionally built and run locally
  (Linux/Xvfb): layout/interaction checks pass, `--smoke` exits
  cleanly, and exactly one top-level window appears at launch.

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
APK asset in this release (the Android app remains 2.5.0). The
Official Flamingo model pack is unchanged and staged from the
existing `models-beatrice-native-v1` release; the voice-bank files
live in the separate `voice-bank-v1` release of this repository.
