# Unified native Voracle roadmap

> **2.5.0 phase 1 (this refactor):** directories reorganized — `core/beatrice`, `effects/silero-vad`, `effects/environmental`, `third_party/{rnnoise,codecs}`, `platform/windows`, `apps/desktop`, `tests/{desktop,beatrice,environmental}`, shared `cmake/VoracleNative.cmake` + root `CMakeLists.txt`. Historical entries below keep the paths as written at the time. See `/partitions/donnees/builds/voracle-250/report.md` (outside the repo) and `docs/technical-debt.md`.


The public repository is the shared source of truth for Android, Windows and Linux.
Private voice assets, branding and artifacts remain outside this repository.

## Migration
- [x] Remove legacy web and extension sources (retain history).
- [x] Port native Beatrice memory optimizations and ARM NEON.
- [x] Port Android environmental renderer, controls and ambience assets.
- [x] Export public multispeaker weights and integrate native JNI.
- [ ] Validate Android build, all voices, pitch, switching, ambience and audio routing. (User-reported 2026-12-18: signed build with Kotlin fix `769e334` confirmed working on Galaxy including the virtual microphone — single-device report, not an exhaustive pass; see `docs/technical-debt.md` phase 3.)
- [ ] Remove obsolete ONNX assets, notices and preparation scripts where no longer needed.

## Priority: lossless multispeaker weight deduplication
- [ ] Inventory byte-identical tensors and speaker-specific embeddings and projected attention K/V.
- [ ] Measure baseline: 271 MiB native public weights, APK size, load time, RSS/PSS and RTF.
- [ ] Define a versioned shared-weight format with explicit speaker records and validated bounds.
- [ ] Export common tensors once; retain exact FP32 speaker-specific data.
- [ ] Update native loader and Android packaging; keep legacy reader until migration is validated.
- [ ] Compare all 15 voices against the existing native format on identical input and pitch; require bit-identical output on the same deterministic backend or investigate every discrepancy.
- [ ] Measure package size, switching latency, memory, sustained RTF and audio continuity.
- [ ] Consider FP16/INT8 only as a separate experiment after lossless validation.

## Desktop parity
- [ ] Port audio queue, lifecycle and memory improvements to Windows and Linux.
- [ ] Integrate environmental renderer and matching controls.
- [ ] Validate desktop builds, routing and all voices.

## Build variants and distribution
- [x] Load voice IDs, labels, speaker indices and pitch defaults from a validated catalog.
- [x] Hide selector for a single voice; migrate unavailable saved selections.
- [x] Single fixed-identity application: no build-time editions or app-name/application-ID/icon overrides; native optimizations retained.
- [ ] Verify signing certificate compatibility and monotonic version codes.
- [x] Build public artifacts in public CI; private voices are imported locally as runtime packs. The former private application is retired.
- [ ] Audit repository access, workflow permissions, logs, caches and artifacts for private asset leakage.
- [ ] Verify model and ambience redistribution rights and attribution.
- [ ] Run cross-platform regression tests before release.

## Runtime voice packs / official Flamingo (2.4.2)
- [x] Runtime pack importers (Android + desktop) with strict ZIP/catalog/model validation; built-ins are non-deletable.
- [x] Canonical runtime ZIP converted from the pinned official pack with `tools/official-flamingo-pack.py`; original ZIP untouched.
- [x] Reserved pack id `official-flamingo` refused at import/scan/delete, so built-in Flamingo voices are never duplicated or deleted.
- [x] Optional `icon.png` / `icons/<voice_id>.png` in the runtime pack format (PNG only, ≤512×512, ≤1 MiB, header-validated), rendered in pack management and the voice selector with a generic fallback; iconless packs stay compatible.
- [x] CI pins the official ZIP by SHA-256 and stages built-in catalog/models from it; release signing retained; version 2.4.2 (code 20).

## Localization (2.4.3)
- [x] Automatically select the UI language from the Android device locale and the desktop system locale. Android resolves string resources (with `locales_config.xml` declaring all 16 shipped languages); Qt resolves `QLocale::system()` in `desktop/locale.hpp` and loads the matching embedded catalog (supported list in `desktop/CMakeLists.txt` `VORACLE_LANGS` and `desktop/main.cpp`).
- [x] Fall back to English when the locale is unsupported or a translation is missing. Android falls back to the default English catalog; desktop falls back to the base language, then English (missing keys keep the English source string, missing catalogs load English).
- [x] Externalize UI strings using Android string resources and Qt translation catalogs. Complete catalogs in all 16 fox3000foxy.com languages (en fr de es it pt ru tr ar hi zh ja ko id th vi) on both platforms: Android 172 keys per language, Qt 117 messages per catalog (Window/AudioWorker/VoicePackStore); voice names and pack metadata are preserved untranslated (only the joining format strings are localized); ambience preset labels are mapped by id to localized resources with the asset label as fallback; `.qm` catalogs are compiled and embedded at build time on desktop. Arabic is RTL end-to-end (Android auto-mirror + desktop `Qt::RightToLeft`, letter-spacing disabled for joining scripts, logical-order placeholders without directional marks); regional variants (`fr_CA`, `pt_BR`, `zh_TW`, `ar_EG`, ...) resolve to the base language; CJK/Devanagari/Thai/Arabic use platform fonts. The obsolete voice-switch toast was removed (string and call).
- [x] Test locale changes, regional variants and English fallback on Android and desktop. Android `LocalizationTest` (all 15 non-English catalogs key/placeholder parity, `locales_config.xml` listing all 16) passes via `:app:testDebugUnitTest`; release APK builds (20 MiB, version 2.4.3 code 21) and bundles all 16 `values-<lang>` configs (verified with `aapt2 dump resources`, no `voice_applied_next_start`); desktop `locale-test` (resolution for all 16 incl. regional/`C`/unsupported cases, catalog `tr()` application with English fallback) passes, all 16 `.qm` catalogs compile and translate through `tr()` when loaded (verified per language), and the desktop build/smoke test passes locally (incl. `de_DE`/`ar_EG` starts). CI runs `locale-test` on Linux and Windows. See `docs/localization.md`.


## Technical debt release (2.4.4)

Scope: behavior-preserving maintenance only. No new audio features, model format changes, or new runtime dependencies without a measured justification.

- [x] Establish a 2.4.3 baseline: first-party source inventory, build matrix, tests, model output fixtures, RTF, latency, RSS/PSS and sustained audio continuity. (Phase 1: `docs/technical-debt.md`; sustained 600 s continuity and on-device validation carried over.)
- [x] Remove verified dead code, unused assets and obsolete scripts; retain licensing notices and historical documentation where required. (Phase 1: dead `bridge.cpp`/`output_resampler.hpp`, `package_windows.py`, unreferenced `beatrice20k` assets, empty placeholder dirs; licenses untouched.)
- [x] Move platform-independent audio processing out of Android-specific directories into the shared engine; consolidate duplicated build configuration where practical. (Phase 1: `audio_post_processing` + vendored codecs → `engine/`; both CMake consumers and CI path filters updated; RNNoise CMake dedup deferred — not clearly beneficial, see `docs/technical-debt.md`.)
- [ ] Keep C++ for inference, DSP and necessary native platform integration. Avoid rewriting working SIMD kernels or adding abstraction solely to reduce line counts.
- [x] Migrate first-party Android Java to Kotlin incrementally; split MainActivity and ConversionService by responsibility, preserve JNI/AIDL contracts, lifecycle and routing behavior. (Phase 2: all 7 app Java files → Kotlin, zero Java left in `android/app`; splits: `ConversionState`/`EnginePreload`/`PackActions`/`ui/MainUiHelpers`/`VirtualMicOutput`; production LOC 3,398 → 3,207 after simplification (first pass was 3,884); dead `toggle`/`requestStart`/`VirtualMicControls.openPhysicalMicrophone` wrapper removed, unreachable `privilegedMic` reviewed and left out; JNI descriptors + AIDL + identity verified, 22/22 unit tests incl. new waveform regression test, release APK +0.08%, native `.so` sizes unchanged. See `docs/technical-debt.md`.)
- [x] Refactor desktop UI into focused components; split large implementation headers into declarations and implementation files. (Phase 3: `voice-packs.hpp` 735 → `voice-packs.hpp` 131 + `voice-packs.cpp` 618 with icon/manifest dedupes; `AudioQueue`/`AudioResampler` → `audio-queue.hpp`; duplicated AGC loops → one `Agc` class; `pactl` enumeration deduped. Desktop production C++ 1,276 → 1,334 (+58: declarations/readability, partly offset by dedupes). The single `Window` class was not split further — no measured benefit for one window. See `docs/technical-debt.md`.)
- [ ] Format first-party C++ consistently. (Phase 3 evaluated clang-format: Google style expands `main.cpp` +71% and `live.hpp` +111% by un-densifying the one-line style; deferred as churn. Phase-3-touched files follow the existing style.)
- [x] Evaluate eliminating duplicate pack parsing and validation through a shared schema and cross-platform fixtures; avoid introducing JNI or a new language merely to share code. (Phase 3: evaluated — rejected. Android validates in Kotlin/JVM, desktop in Qt/C++; sharing code would need JNI or a new language. Shared fixture semantics instead: `tools/voice-pack-fixtures.py` generates the desktop test ZIPs mirroring the Android JVM test builder, closing the previously unrunnable `voice-packs-test`.)
- [x] Harden archive import with malformed ZIP fixtures, resource limits, path traversal and transactional installation tests. (Phase 3: 13 malformed fixtures — truncated/empty/non-ZIP, bad CRC, unknown method, ZIP64 sentinel, encryption flag, symlink, duplicate/absolute/backslash/deep-model entries, oversized metadata — all rejected with nothing installed; failed re-import leaves the installed pack untouched. `voice-packs-test` now 51 checks, all passing.)
- [x] Test concurrent model switching and lifecycle. (Final pass: throwaway headless probe — serialized speaker rebuilds on one worker thread plus concurrent construction churn on a second thread over all 15 speakers, fd count stable, no failures; engine lifecycle test unchanged and passing. The desktop UI start/stop path itself still has no headless harness; product switching is serialized on the `AudioWorker` thread.)
- [x] Keep existing pack IDs, settings, app identity, signing, 16 locales and all supported targets compatible. (Android 2.4.4 code 22 prepared — previous released code 21 verified at tag `v2.4.3`; identity, pack format and signing unchanged.)
- [ ] Require passing Android tests and six desktop CI variants; compare native output on identical fixtures and reject unexplained regressions in RTF, memory or audio continuity. (Local Linux x86-64 avx2 + Android unit tests/release build pass with bit-identical fixtures; the six desktop CI variants and signed release remain to be run by the release tag.)
- [ ] Document remaining platform-specific duplication, measured before/after metrics and migration decisions. Update version and publish only after validation. (Version bumped to 2.4.4/code 22 and CI tag filters + signed artifact names aligned; publishing/tagging left to the release step.)

Speaker Gate, Speaker Isolation and AEC remain experimental and out of scope for 2.4.4.

## Breath gate continuous vowel protection (2.4.6 candidate, unreleased)

- [x] Reproduce the baseline defect: synthetic formant vowels (not real recordings) at 80–300 Hz are attenuated the full −16 dB floor over 30 s because Silero probability decays to ~0 on sustained vowels. No real sustained-vowel recording was available locally (only ~10 s speech clips, used as a loud-window sanity check with unchanged behavior).
- [x] Add lightweight voicing protection in the shared C++ engine (`engine/silero-vad`): normalized autocorrelation + harmonic richness/inter-harmonic energy + energy floor, strong-candidate and speech-context/episode paths, mains-lock rejection for rock-stable 50/60/100/120 Hz pitch, 150 ms voiced hangover. 70 ms latency, bit-exact bypass, no allocations/locks, no new model/dependencies; desktop and Android JNI share the path.
- [x] Fix `feedVad` timing/chunk assumptions: feed the 16 kHz side chain before the audio block, feed the VAD in 160-sample slices so no Silero chunk is dropped on large blocks, and run voicing analysis once per 10 ms of vad16 timeline regardless of caller slicing.
- [x] Quantify before/after worst 100 ms window gain (vowels 0.00 dB worst/mean after, breath/tones/fan/mains/breath-after-speech at the −16 dB floor, −60 dBFS vowel below the energy floor) and add regression tests to `desktop/breath-gate-test`; desktop CI now runs it on Linux and Windows. Desktop CMake build, full desktop smoke run, Android JNI compiled for arm64-v8a/x86_64 (+4,792 bytes), and the Kotlin BreathGateTest pass locally; full APK build still needs a Gradle ≥ 9.6 host with staged model weights. See `docs/breath-gate-live-settings.md`.
- [ ] Bump version to 2.4.6, tag and publish — pending review (deliberately not done with this change).

## Desktop background latency (2.4.7 candidate, unreleased)

Scope: desktop only (no Android, model or pack changes). The live loop is paced by device reads/writes, so when the window is occluded the worker can be throttled/poll late and capture backlog — hence latency — grows without bound.

- [x] Audit Qt capture/playback waits: the capture and playback loops spun on 1 ms `QThread::msleep` polling when a read/write returned 0; they now block on `QIODevice::waitForReadyRead`/`waitForBytesWritten` (2 ms cap, 1 ms sleep fallback, `processEvents` kept for the worker's event thread duties).
- [x] Instrument separately: capture backlog from the actual `QIODevice::bytesAvailable()` (plus the 48 kHz `captureQueue`) and output occupancy from `QAudioSink::bytesFree()`/`bufferSize()` are sampled per frame; loop wall time is accumulated over the 100-frame report window and reported alongside compute-only RTF, backlog peaks and the cumulative resync count (`desktop/live.hpp`, status line in `desktop/main.cpp`). Linux (PulseAudio blocking reads) reports loop time with zero backlog peaks.
- [x] Bound excessive backlog with a conservative pure policy (`desktop/audio-backlog.hpp`): resync only above 150 ms total device+queue backlog (jitter ≤140 ms never fires, ordinary speech untouched, normal latency unchanged), then a ~0.5 s cooldown and 3-sample ≤50 ms re-arm hysteresis; under sustained overload resyncs repeat at most every cooldown period instead of growing latency to seconds. On resync the caller drains the device (`skip`), clears the capture/engine/pending queues and resets the resamplers, Beatrice engine and breath gate.
- [x] Windows worker-thread scheduling help (`desktop/win32-thread-priority.hpp`, constructed on the `AudioWorker` thread in `liveAudio`): MMCSS registration on the actual worker thread ("Pro Audio", falling back to "Audio", reverted via `AvRevertMmThreadCharacteristics` on exit — process priority class untouched, never realtime); execution-speed throttling opt-out for the thread (`SetThreadInformation`/`ThreadPowerThrottling`, controlled-off = HighQoS, control handed back on exit); process timer-resolution throttling opt-out (`SetProcessInformation`/`ProcessPowerThrottling`, `IGNORE_TIMER_RESOLUTION` controlled-off) plus a scoped 1 ms `timeBeginPeriod`/`timeEndPeriod`, so polls keep waking at 1 ms while occluded. All APIs are resolved dynamically: unsupported Windows versions/exports fail silently and behaviour is unchanged.
- [x] Pure-policy tests (`desktop/audio-backlog-test`, synthetic overload/recovery: conversion guards, jitter never fires, threshold boundaries, single resync per stall, cooldown/re-arm hysteresis, bounded flapping under sustained overload, two-episode drain/recovery) wired into desktop CI (Linux + Windows jobs run it).
- [x] Verified locally on Linux (Release build with pocketfft at `/partitions/donnees/builds/voracle-244/dependencies/pocketfft`): full build, `audio-backlog-test`, `locale-test`, `audio-recovery-test`, `live-settings-test`, `breath-gate-test`, `tray-test` and the `--smoke` run all pass.
- [ ] Windows runtime validation pending: the MMCSS/power-throttling opt-outs, `waitForReadyRead`/`waitForBytesWritten` blocking behaviour of Qt Multimedia devices, and `bytesAvailable()`/`bytesFree()` sampling while occluded are compile-checked by CI only — no Windows runtime test was performed for this change; validate on a real Windows machine (foreground + occluded/minimized, buffer 40 ms vs 350 ms) before release.
- [ ] Bump version to 2.4.7, tag and publish — pending review (deliberately not done with this change).
