# Voracle 2.7.3 — Release notes

Patch release on top of 2.7.2. One audio bug fixed on desktop and
Android; no settings-format change, no UI/layout change, no change
to the Beatrice numerics (deterministic bench oracle SHA-256
`10dd2bfd…` unchanged).

## Fixes since 2.7.2

- **Partial-strength noise reduction sounded like a double voice.**
  RNNoise's `rnnoise_process_frame()` synthesizes the *previous*
  input frame on every call. The strength blend paired that wet
  frame with the *current* dry frame, so at any strength below 100 %
  (the output default is 70 %) the dry and denoised voices were
  heard 10 ms apart — a comb/echo coloration users described as a
  doubled voice. The blend now delays the dry component by the same
  frame (`NoiseStage` on desktop, the equivalent block delay in the
  Android `RnNoise` wrapper), so dry[k−1] is blended with
  denoised[k−1]. Full-strength (100 %) output is bit-identical to
  before; strength 0 remains an immediate dry bypass. The first
  frame after enabling a stage passes through dry while the delay
  line primes.
  Regression-tested against a twin raw RNNoise state in
  `audio-pipeline-test`; the full suite (16 tests) is green.

## Notes
- No default values changed in this release. If you use the noise
  reduction on an already-clean source (e.g. a virtual cable fed by
  the vocoder), note that the *output* stage at its 70 % default is
  itself audible as a transformation of the converted voice; on the
  lab harness the no-post-noise chain measured closest to the
  reference target. The input stage (default on at 100 % in some
  profiles, off in others) is unaffected by this advice.
- Residual level dips heard in synthetic loopback tests trace to
  the vocoder's own gating around pauses and to WASAPI discontinuity
  resyncs under burst load (pre-existing, documented since 2.7.0);
  they do not reproduce in real-time microphone use on the test
  machine, and raising the input level reduces them further.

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
APK asset in this release (the Android app remains versioned 2.5.0;
the Kotlin fix above is included in the source and validated by the
CI APK build, run 51323478230).
The Official Flamingo model pack is unchanged and staged from the
existing `models-beatrice-native-v1` release.

Everything else from 2.7.x stands (see `release-notes-2.7.0.md`,
`release-notes-2.7.1.md` and `release-notes-2.7.2.md`). Still open,
unchanged: the discontinuity-resync follow-up, UIA screen-reader
validation (opt-in meanwhile), and physical
listening/hotplug/multi-monitor-DPI validation.
