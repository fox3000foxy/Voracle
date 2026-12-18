# Unified native Voracle roadmap

The public repository is the shared source of truth for Android, Windows and Linux.
Private voice assets, branding and artifacts remain outside this repository.

## Migration
- [x] Remove legacy web and extension sources (retain history).
- [x] Port native Beatrice memory optimizations and ARM NEON.
- [x] Port Android environmental renderer, controls and ambience assets.
- [x] Export public multispeaker weights and integrate native JNI.
- [ ] Validate Android build, all voices, pitch, switching, ambience and audio routing.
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
- [ ] Refactor desktop UI into focused components; split large implementation headers into declarations and implementation files, format first-party C++ consistently.
- [ ] Evaluate eliminating duplicate pack parsing and validation through a shared schema and cross-platform fixtures; avoid introducing JNI or a new language merely to share code.
- [ ] Harden archive import with malformed ZIP fixtures, resource limits, path traversal and transactional installation tests; test concurrent model switching and lifecycle.
- [ ] Keep existing pack IDs, settings, app identity, signing, 16 locales and all supported targets compatible.
- [ ] Require passing Android tests and six desktop CI variants; compare native output on identical fixtures and reject unexplained regressions in RTF, memory or audio continuity.
- [ ] Document remaining platform-specific duplication, measured before/after metrics and migration decisions. Update version and publish only after validation.

Speaker Gate, Speaker Isolation and AEC remain experimental and out of scope for 2.4.4.
