# Technical debt — 2.4.4 phase 1 record

Phase 1 only: reproducible baseline, verified dead-code removal, and relocation
of the shared audio post-processing library out of the Android-specific tree
into `engine/`. No public APIs, pack format, settings, app identity, licenses
or behavior changed. No SIMD kernels were rewritten; no broad formatting.

Work was done in the `voracle-technical-debt` worktree on branch
`refactor/2.4.4`. Nothing was committed or pushed.

## Baseline (2.4.3, commit `3cd01b7`)

### First-party LOC (tracked text files, excl. `vendor/`, `cpp/third_party/`)

| Language | Files | Lines |
|---|---:|---:|
| C++ (`.cpp`) | 24 | 1,777 |
| C++ headers (`.hpp`) | 15 | 1,731 |
| C/C++ headers (`.h`) | 8 | 251 |
| Java | 8 | 2,701 |
| Kotlin | 8 | 1,315 |
| Python | 5 first-party | 614 |
| XML (Android resources) | 25 | 2,891 |
| Qt `.ts` translations (16 langs) | 16 | 7,696 |
| Markdown | 8 first-party | 662 |
| JSON / TOML / Gradle / YAML / Shell / AIDL / misc | — | ~1,500 |
| **Total first-party text** | | **21,177** |

Per top dir: `desktop/` 9,282 · `android/` 9,126 · `engine/` 1,091 ·
`docs/` 650 · `tools/` 628 · `.github/` 250.

Third-party (excluded above): `vendor/rnnoise` (~470k lines incl. generated
tables) and `third_party/audio_codecs` (ogg/opus/opusfile, 451 files, ~22 MiB).
Binary assets in-repo: 10 environmental `.opus` files (~11 MiB).

### Build / test matrix (before)

| Check | Command (essence) | Result |
|---|---|---|
| Linux desktop | `cmake -S desktop -B <build> -G Ninja -DCMAKE_BUILD_TYPE=Release -DPOCKETFFT_ROOT=<sdk>/pocketfft` + build | ✅ 269 targets |
| `locale-test` | run | ✅ ALL OK (38 cases) |
| env DSP ctest | `ctest` in `environmental/` | ✅ 2/2 (`biquad_filters`, `resampler_mixer`) |
| env opus tests | `test_opus_decoder`, `test_opus_pipeline`, `test_environment_renderer`, `test_ambience_stream`, `test_loop_short` on bundled `rainy__pluie-sous-un-parapluie.opus` | ✅ all exit 0 |
| `beatrice-lifecycle-test <shared> 2` | run | ✅ fd stable (4), RSS 8.7→92.1 MiB after first load, no leak growth |
| Android unit tests | `gradle :app:testDebugUnitTest --offline` (SDK `/partitions/donnees/sdk/android-sdk`, Gradle 9.6.1, JDK 21) | ✅ BUILD SUCCESSFUL |
| Android release APK | `gradle :app:assembleRelease --offline` | ✅ 20,700,830 B, sha256 `36402d58…` |

### Native output fixture + RTF/RSS

- Fixture: public `shared/` weights from
  `/partitions/donnees/builds/voracle-unified-public` (phone/pitch +
  `vocoder-shared-v1` + `speaker-N`), input = first 1048 frames (10.48 s
  @16 kHz) of `speech600.f32`, output 250,440 samples via `beatrice-bench`.
- Determinism verified: two runs bit-identical.
- **Historical caveat:** the pre-existing `shared-0.f32` does **not** match a
  fresh run on this input (its RMS 0.030387 matches `dedup-test.log`, i.e. an
  earlier, now-unavailable input; the historical `bench` binary re-run on the
  `speech600` prefix gives RMS 0.0308522, matching this baseline to 7 digits,
  differing only in FP last-bits from different compile flags). The
  before/after oracle for phase 1 is therefore a fresh same-flags run.
- Baseline (Release, AVX2 auto, this machine): speaker 0 RTF 0.74–0.99
  (3 runs; noisy — machine load varies), RSS ≈ 92.7 MiB (child maxrss),
  lifecycle RSS ≈ 92.1 MiB. Sustained 600 s continuity was **not** re-run in
  phase 1 (it takes >10 min at RTF≈1); historical log shows stable RSS
  76,232 KiB over 60 s of audio.

## Phase-1 changes

### 1. Relocated shared audio post-processing into the engine

- `android/app/src/main/cpp/audio_post_processing/` → `engine/audio_post_processing/`
  (git rename; zero content changes except README path references).
- `android/app/src/main/cpp/third_party/audio_codecs/` →
  `engine/third_party/audio_codecs/` (vendored ogg/opus/opusfile; licenses
  `COPYING` files moved with them, intact).
- The module's own `CMakeLists.txt` needed **no** source change: its relative
  `../third_party/audio_codecs` resolves identically under `engine/`.
  Project/target names unchanged (`voracle_audio_post_processing`,
  `voracle_opus_decoder`, `voracle_ambience_stream`,
  `voracle_environment_renderer`, test executables).
- Android consumer (`android/app/src/main/cpp/CMakeLists.txt`): introduced
  `AUDIO_POST_ROOT` (same `../../../../../` style as the existing
  `BEATRICE_ROOT`) and passes an explicit binary dir
  (`${CMAKE_BINARY_DIR}/audio_post_processing`, required for out-of-tree
  `add_subdirectory` — CMake rejects it otherwise). `libvoracle_environment.so`
  source path updated accordingly; JNI exports verified present.
- Desktop consumer (`desktop/CMakeLists.txt`): one line,
  `../android/app/src/main/cpp/audio_post_processing` →
  `../engine/audio_post_processing`, binary dir name `environmental` preserved.
- CI path filters widened `engine/beatrice/**` → `engine/**` in
  `.github/workflows/desktop.yml` and `.github/workflows/android.yml`
  (otherwise engine audio changes would no longer trigger builds).

### 2. Removed demonstrably dead first-party code (reference-checked)

| Removed | Evidence |
|---|---|
| `android/app/src/main/cpp/bridge.cpp` (156 lines) | Not in any CMakeLists; includes `audio_dsp.hpp`, `voracle.h`, `pitch_shift.hpp` which do not exist in the tree; its `Java_…_ConversionService_*` natives have no Java declarations; no `loadLibrary` for it. Uncompilable leftover from the initial public-repo commit. |
| `android/app/src/main/cpp/output_resampler.hpp` | Referenced only by the dead `bridge.cpp` above. |
| `tools/beatrice/package_windows.py` | Zero references in repo, docs, CI, or existing build scripts; superseded by the unified desktop build + `voracle.rc`. |
| `android/app/src/main/assets/beatrice20k/` (pitch-manifest.json + paraphernalia TOML) | Zero references in Java/Kotlin/C++/docs/CI; no `assets.open()` touches it. Pitch defaults live in `voice-catalog.json` (verified: default pitches match the manifest values). |
| Empty placeholder dirs | `native/.gitkeep`, `voice-factory/.gitkeep` (+ dirs), redundant `android/.gitkeep`, `docs/.gitkeep` (both dirs contain real files). No references anywhere. |

### 3. Build-config consolidation — considered, deferred

RNNoise target construction is duplicated (~8 lines) in
`android/app/src/main/cpp/CMakeLists.txt` (`rnnoise`, from Gradle
`-PrnnoiseRoot`) and `desktop/CMakeLists.txt` (`voracle_noise`, from
`vendor/rnnoise`). Unifying would require a shared CMake module and target
renaming across the Android JNI boundary for a ~8-line saving with real
regression risk. **Not clearly beneficial in phase 1; deferred.** No other
duplication met the bar.

### Explicitly preserved

`LICENSE`, `NOTICE`, `docs/legacy/model-licenses/*`, `vendor/rnnoise/*`,
opus/ogg `COPYING` files — all untouched. Pack format, settings keys, app
identity (`com.fox3000foxy.voracle`, version 2.4.3 code 21), 16 locales,
JNI/AIDL contracts — unchanged. `tools/beatrice/export_native.py` and
`deduplicate_native.py` kept (referenced by README/docs/`prepare-android.sh`
and the lossless dedup pipeline).

## After — actual results

| Check | Result |
|---|---|
| Linux desktop build (fresh dir) | ✅ 269 targets, `voracle-desktop` 6,865,928 B (before: 6,870,024 B; Δ = path-length/debug-info noise) |
| `locale-test` | ✅ ALL OK |
| env DSP ctest | ✅ 2/2 |
| env opus tests (decoder/pipeline/renderer/ambience/loop) | ✅ identical outputs to before (e.g. pipeline peak 0.085756, renderer RMS 0.050063/peak 0.084355, 0 underflows) |
| `beatrice-lifecycle-test <shared> 2` | ✅ fd=4 stable, RSS 8.7→92.2 MiB |
| Native fixture, speakers 0/8/14 + speaker 0 @ +5 st | ✅ **bit-identical** before/after (sha256: spk0 `10274af2…`, spk8 `f273610f…`, spk14 `44a5fc52…`, spk0+5 `30dde02d…`); RTF 0.79/0.84/0.94/1.00 (same noisy range as baseline — no regression signal), child maxrss ≈ 92.7 MiB |
| Android unit tests | ✅ BUILD SUCCESSFUL |
| Android release APK | ✅ 20,699,508 B (−1,322 B vs before: removed `beatrice20k` assets); native libs `libvoracle_beatrice.so`, `libvoracle_environment.so`, `libvoracle_noise.so` present; all 5 `EnvironmentalEffects` JNI exports present in the `.so` |
| First-party text LOC | 21,177 → 20,643 (−534: dead C++ 156 + Python 11 + JSON/TOML 204 + headers/docs/misc) |

Notes: first Android after-build attempt failed on the out-of-tree
`add_subdirectory` rule (fixed with the explicit binary dir above; stale
`.cxx` cache cleared). `/tmp` is 93% full — all builds used
`TMPDIR=/partitions/donnees/builds/voracle-244/tmp`.

## Blockers / not run

- **`voice-packs-test` could not run** (before or after): it needs generated
  ZIP fixtures in `tools/voice-pack-fixtures/` (gitignored) which are absent
  and have no in-repo generator; not found under the public builds dir either.
  Pre-existing gap, unrelated to phase 1. Compensating evidence: the JVM
  `VoicePackStoreTest` (same store logic) passes on Android.
- **Windows desktop + ARM Linux CI variants not run locally** (only via CI):
  the relocation touches only the shared-subdirectory line and `CODECS`
  relative path, both exercised by the Linux + Android builds; recommend
  confirming via the six-variant desktop CI before release.
- **Sustained 600 s continuity / on-device Android audio** not re-run in
  phase 1 (per scope: desktop + Android builds if feasible — done; device
  validation belongs to the migration checklist in `ROADMAP.md`).
- Historical `shared-N.f32` fixtures predate `speech600.f32`; if the project
  wants committed golden outputs, regenerate them from `speech600.f32` with
  pinned flags (candidate phase 2).

## Remaining for later phases (per ROADMAP)

Desktop UI refactor, header/impl splits + formatting, shared pack-validation
schema, archive import hardening, CI/release validation, version bump.

---

# Technical debt — 2.4.4 phase 2 record (Kotlin migration)

Phase 2 only: migrate all first-party Android application Java to idiomatic
Kotlin, split `MainActivity` and `ConversionService` by responsibility, and
reduce production LOC where clarity is preserved. No engine rewrite, no new
features. JNI class/method signatures, the AIDL interface (`IVirtualMicRoute`),
manifest components, lifecycle, audio routing, permissions, Shizuku flow,
settings keys, localization (16 locales), pack compatibility
(`VoicePackStore`/`VoiceCatalog`, untouched) and app identity
(`com.fox3000foxy.voracle`, 2.4.3 code 21) are preserved — verified below.

`android/tools/audio-routing/VoracleRouteProbe.java` is a standalone
`javac --release 8` diagnostic tool (compiled outside Gradle, against
`android.jar` only, see its README); it is not part of the application build
and was intentionally left in Java.

## Baseline (same config, before)

Same worktree/branch, `TMPDIR=/partitions/donnees/builds/voracle-244/tmp`,
SDK `/partitions/donnees/sdk/android-sdk`, Gradle 9.6.1
(`/partitions/donnees/builds/voracle-android-runner/gradle/gradle-9.6.1/bin/gradle`),
pocketfft `/partitions/donnees/builds/voracle-244/dependencies/pocketfft`,
offline:

| Metric | Before |
|---|---|
| Production Java (`app/src/main/java`, excl. tests) | 7 files, 2,540 lines (+827 pre-existing Kotlin = 3,398 total incl. tests) |
| `:app:testDebugUnitTest` | ✅ (18 tests: `VoicePackStoreTest` 16 + `LocalizationTest` 2) |
| Release APK | 20,699,508 B, sha256 `f3397d71…`, classes.dex 2,289,632 B |
| JNI exports | `NativeBeatrice` (3) + `RnNoise` (3) in Kotlin; `EnvironmentalEffects` (5) in Java |

## Phase-2 changes

| Java (removed) | Kotlin (added) | Lines before → after |
|---|---|---:|
| `MainActivity.java` (953) | `MainActivity.kt` (571) + `PackActions.kt` (95) + `ui/MainUiHelpers.kt` (191) | 953 → 857 |
| `ConversionService.java` (459) | `ConversionService.kt` (344) + `ConversionState.kt` (33) + `EnginePreload.kt` (91) | 459 → 468 |
| `VirtualMicControls.java` (369) | `VirtualMicControls.kt` (252) + `VirtualMicOutput.kt` (83) | 369 → 335 |
| `VirtualMicUserService.java` (361) | `VirtualMicUserService.kt` | 361 → 301 |
| `VoracleAccessibilityService.java` (164) | `VoracleAccessibilityService.kt` | 164 → 145 |
| `EnvironmentalEffects.java` (146) | `EnvironmentalEffects.kt` | 146 → 156 |
| `RouteProbeOutput.java` (88) | `RouteProbeOutput.kt` | 88 → 90 |

The first Kotlin pass measured 3,884 production lines (+13% vs the Java
baseline). A simplification pass then removed the mechanical verbosity
without changing behavior: shared `Spinner`/`SeekBar` listener helpers
(4 spinner and 2 seekbar anonymous listeners collapsed), `Context`
extension builders for `dp`/cards/sections/sliders/noise-cards (dropping
the `MainUiHelpers` instance threaded through every call), one
`ensureQuietChannel` for the duplicated notification-channel setup, one
`Throwable.isConversionFailure()` replacing ~10 copy-pasted
catch-rethrow blocks, the duplicated `VoicePackStore` construction and
toast calls in `PackActions`, collected locals in the realtime loops, and
shortened KDoc (rationale kept in `docs/technical-debt.md`, not in code).
No mechanical minification: no statement packing that hurts reading, no
allocation added to realtime paths (resampler/waveform loops unchanged in
structure; the resampler's per-block buffer allocation is the original's).

Net production LOC across the app (`app/src/main/java`):
**3,398 (Java+pre-existing Kotlin) → 3,207**, i.e. −191 (−5.6%) vs HEAD
and −677 vs the first Kotlin pass; the 3,367 target is met. Test LOC is
501 (44-line `ConversionWaveformTest` added). APK growth vs the Java
baseline is +16,384 B (+0.08%), attributable to the additional
classes/dex entries, not to assets or native code (native `.so` sizes
identical to the baseline build).

Split rationale:

- **`ConversionState`** — process-wide volatile status snapshot (status,
  error flag, engine status, active flag, levels, waveform arrays). Previously
  static fields on `ConversionService` accessed cross-class; now one named
  holder. No API is exposed outside the app module (`internal`).
- **`EnginePreload`** — idle engine preload/acquire/release lifecycle that
  could previously only live inside the service. `ConversionService` keeps
  the foreground-service lifecycle, notification and streaming loop.
- **`PackActions`** — document-picker import and pack delete (background
  copy + toasts + activity restart) extracted from `MainActivity`; the
  activity result callback delegates.
- **`ui/MainUiHelpers`** — palette, `dp`/section/description helpers, pack
  icon decode, recycled voice-spinner row, and the shared slider builder.
- **`VirtualMicOutput`** — the stateful 48 kHz resampling pipe thread,
  extracted from the `VirtualMicControls.Output` inner class.

Verified dead code removed during migration (reference-checked, no callers):

- `MainActivity.toggle()` — never called.
- `MainActivity.requestStart()` — never called (permission flow runs through
  `enableVirtualNotice`/`connectShizuku`/`launchService` only).
- `VirtualMicControls.openPhysicalMicrophone()` — wrapper with no callers
  (the AIDL `openPhysicalMicrophone` itself is unchanged and still used by
  the Shizuku service).

**`ConversionService.privilegedMic` — reviewed against the original and
left removed.** In the Java at HEAD (and since the initial public commit
`6ca71c3`) the local `privilegedMic` is initialized to `null` and never
assigned anywhere: the `else if (privilegedMic != null)` read branch and
its cleanup close were unreachable. The only way to obtain such a stream
is `IVirtualMicRoute.openPhysicalMicrophone()` in the Shizuku process,
which no Java/Kotlin caller invoked (its wrapper in `VirtualMicControls`
was dead too, above). Restoring a live privileged-mic path would be a new
feature, not a migration fix; the AIDL method and its Shizuku-side
implementation remain intact for a future caller. The dead `speaker`
field in `BeatriceAdapter` (assigned, never read) was removed in the same
pass.

Behavior-preserving details kept deliberately: `EnvironmentalEffects.native*`
names/descriptors and the `Choice.id/label` public fields; `NativeBeatrice`
and `RnNoise` untouched (already Kotlin); `VoicePackStore`/`VoiceCatalog`
untouched; settings keys, string resources, permissions and notification
channels unchanged; `System.exit(0)` in `VirtualMicUserService.destroy()`
preserved via `exitProcess(0)`; live output-rate switching, monitor gating,
environmental open/close ordering and cleanup logging in `ConversionService`
unchanged in substance. The debug-only `RouteProbeOutput` tap (loopback
socket, token file) is preserved in Kotlin.

Numerical parity was checked explicitly for the two pure computations:
the waveform peak-picking downsample is line-for-line the Java algorithm
(covered by `ConversionWaveformTest`), and the virtual-mic resampler in
`VirtualMicOutput` now reproduces the Java float interpolation, clamp and
`round(*32767)` exactly (an earlier Kotlin pass interpolated in double,
which could differ by ±1 LSB on some samples; restored). Output lengths
for 8/16/24/44.1/48 kHz inputs match the Java state machine. Two cosmetic
log-string drifts from the first pass were also restored to the Java
text: the environment-disabled message keeps its space after the colon,
and the producer log keeps the original `blockedMs` field. The pack-import
success toast and activity restart were merged into one main-thread post
(same user-visible result, one fewer queued runnable).

## After — actual results (same config)

| Check | Result |
|---|---|
| `:app:testDebugUnitTest` | ✅ 22/22 (prior 18 + new `ConversionWaveformTest` 4) |
| `:app:assembleRelease` | ✅ 20,715,892 B (+16,384 B, +0.08% vs Java baseline), sha256 `195c47bb…`; classes.dex 2,315,104 B; native `.so` sizes unchanged (`libvoracle_beatrice.so` 1,317,408 B, `libvoracle_environment.so` 653,896 B, `libvoracle_noise.so` 5,599,312 B) |
| JNI ABI | ✅ all 11 exports present with identical names/addresses class: `NativeBeatrice_create/process/destroy`, `RnNoise_create/destroy/frame`, `EnvironmentalEffects_nativeCreate/Process/Destroy/Underflows/Adjust`; `javap` descriptors for the five `EnvironmentalEffects` natives identical to the Java baseline (`nativeCreate (Ljava/lang/String;FFFI)J` etc.) |
| App identity | ✅ `aapt2 dump badging`: `com.fox3000foxy.voracle`, versionCode 21, versionName 2.4.3, minSdk 26, targetSdk 35, same permissions; manifest/AIDL/gradle files untouched (`git diff` empty) |
| Remaining Java in app | none (`find android/app/src -name '*.java'` empty) |
| Production LOC | ✅ 3,207 (target < 3,367 met; 3,398 at HEAD) |

New regression test: `ConversionWaveformTest` covers the peak-picking
downsample extracted to `ConversionService.waveform` (empty input → 128
zeros, single-sample broadcast, sign-of-peak, short-input monotonic bounds).

## Blockers / not run (carried from phase 1, unchanged)

- **On-device validation not run** (no install/phone in scope): accessibility
  capture, Shizuku arm/bind, virtual-mic injection, foreground-service
  permission prompts, monitor toggle, live rate switching and the debug
  route-probe socket need a device pass before release.
- **Windows/ARM desktop CI variants** not run locally (phase 2 touches no
  desktop/engine code; Android CI should confirm the split on its runner).
- **`voice-packs-test` fixtures** remain absent (pre-existing; the JVM
  `VoicePackStoreTest` covering the same store logic passes).
- Sustained 600 s audio-continuity and RTF/RSS re-measurement were out of
  scope for phase 2 (no native/engine changes); phase-1 figures stand.

## Remaining for later phases (per ROADMAP)

Desktop UI refactor, header/impl splits + formatting, shared pack-validation
schema, archive import hardening, CI/release validation, version bump.

---

# Technical debt — 2.4.4 phase 3 record (desktop C++ simplification)

**User-reported device validation (recorded 2026-12-18, not a benchmark):**
the signed Android build containing the phase-2 Kotlin fix `769e334`
(virtual-microphone mix reflection) was confirmed working on the user's
Galaxy device, including the virtual microphone. This is a single-device
user report; the full voice/pitch/switching/ambience/routing matrix in
`ROADMAP.md` remains open.

Phase 3 only: desktop-specific C++ simplification — Qt UI helpers,
live-audio orchestration, pack handling. The shared Beatrice engine and
SIMD are untouched (verified: no diff under `engine/`, bench outputs
bit-identical). No new dependencies, features, settings keys, pack-format
changes, or app-identity changes. Nothing was committed or pushed.

## Baseline (769e334, before)

Desktop production C++ (excl. tests, `vendor/`, `third_party/`, generated
`.qm`/`.ts`): `main.cpp` 344 · `live.hpp` 150 · `voice-packs.hpp` 735 ·
`locale.hpp` 47 = **1,276 lines**. Tests: `voice-packs-test` 112,
`locale-test` 104.

Linux x86-64 Release build: `voracle-desktop` 6,865,928 B.

`voice-packs-test` was unrunnable from a fresh checkout (fixtures
gitignored, no generator — carried over from phases 1–2). With fixtures
generated by the new tool below, the unmodified store passed all 34
existing checks; that output is the regression oracle for this phase.

## Phase-3 changes

### 1. Pack store: header/impl split + dedupe (735 → 131 + 618)

- Public declarations in `desktop/voice-packs.hpp`; ZIP/JSON/store
  implementation in new `desktop/voice-packs.cpp`, compiled once and
  linked into `voracle-desktop` and `voice-packs-test` (was header-only,
  included in both translation units). The `detail::` helpers are now
  file-local to the `.cpp` instead of exposed in the public header.
- Icon handling deduplicated: `extractEntryBytes`/`readPackIcon`/
  `validateInstalledIcon` and a shared `stripDotSlash` replace four
  near-identical extract-and-validate blocks across `importZip`/`load`
  (pack icon + voice icons, import + installed paths).
- Manifest: SHA-256 is computed from the extracted bytes during staging
  instead of re-reading ~40 MB of staged models to hash them (matches the
  Android store's `DigestInputStream` approach; installed `manifest.json`
  contents verified against the staged files). Import is a busy-cursor UI
  path; holding one model (≤17 MB) in memory briefly is acceptable.
- `isValidPackId`/`isValidVoiceId` share `isValidIdShape`. Dead desktop
  code removed: `PackInfo.defaultVoiceId` (assigned, never read on
  desktop; Android's separate `Pack` keeps its own field) and the unused
  `rootDir()` getter.
- Behavior preserved: test stdout identical to baseline except the added
  checks; all rejection messages unchanged.

### 2. Live audio (`live.hpp` 150 → 152 + new `audio-queue.hpp` 48)

- `AudioQueue`/`AudioResampler` extracted verbatim to
  `desktop/audio-queue.hpp`. They stay desktop-local deliberately:
  libsamplerate is a desktop-only dependency and Android's cross-thread
  primitive is the engine's `SpscAudioRing`; there is no second consumer
  to justify an engine move.
- The two copy-pasted AGC loops (input enhancer, output limiter) are now
  one `Agc` class parameterized by target RMS (0.08 / 0.10). Numerically
  identical — same float operations (the square is precomputed, same
  value; verified by simulation: 0/200,000 differing samples per stage).
- The Windows capture block was expanded from dense one-liners to readable
  form; no logic change. Audio threading unchanged: everything still runs
  on the `AudioWorker` thread, no allocations added to per-frame paths
  (`Agc` is stack state; queue/resampler buffers pre-reserved as before).

### 3. Qt UI (`desktop/main.cpp` 344 → 338)

- Ambience preset labels: the 11-line per-id if-chain is gone; the label
  comes from the profile JSON through `tr()`. Verified all 10 shipped
  labels are byte-identical between the JSONs and the old literals and
  present as `<source>` keys in all 16 `.ts` catalogs, so translations
  are unchanged and no catalog edits were needed. Unknown future presets
  fall back to the English asset label, as before.
- PulseAudio enumeration: the paired input/output `pactl` loops collapsed
  into one `enumerate()` helper (same commands, 1 s timeout, same parsing).
- The single `Window` class was deliberately **not** split: there is one
  window; splitting it would add Qt meta-object exposure across files for
  no measured benefit. The reusable/testable pieces (pack store, audio
  queues, locale resolution) are extracted instead.

### 4. Shared pack fixtures + malformed-archive tests

- New `tools/voice-pack-fixtures.py` (260 lines, test tooling)
  deterministically generates all 26 ZIP fixtures (944 KiB total,
  gitignored like `*.zip`), mirroring the Android JVM
  `VoicePackStoreTest`'s in-code builder (same pack ids, names, versions,
  model sizes). This closes the phases 1–2 gap:
  `python3 tools/voice-pack-fixtures.py` then
  `voice-packs-test tools/voice-pack-fixtures <workdir>` runs from a
  fresh checkout.
- 13 malformed fixtures added to `voice-packs-test` (now 51 checks):
  truncated, empty, non-ZIP, bad CRC, unknown compression method, ZIP64
  sentinel, encryption flag, symlink entry, duplicate entry, absolute
  path, backslash path, deep-nested model, oversized `pack.json`
  metadata. All rejected; nothing installed; no traversal writes.
- Transactional check: a corrupt re-import leaves the installed pack
  (version) untouched.

### Considered and rejected

- **Shared pack-validation code across Android/desktop**: the ecosystems
  differ (Kotlin/JVM vs Qt/C++); sharing would require JNI or a new
  language, which `ROADMAP.md` explicitly discourages. Shared fixture
  semantics instead (above).
- **clang-format repo-wide**: measured with Google style at 100 columns —
  `voice-packs.cpp` +4%, but `main.cpp` 344→587 (+71%) and `live.hpp`
  150→317 (+111%) by expanding the dense one-line style. Deferred as
  churn without behavior benefit; phase-3-touched code follows the
  existing file style. The ROADMAP formatting item remains open.
- **Moving `AudioQueue`/`AudioResampler` to `engine/`**: no shared
  consumer; libsamplerate is desktop-only. Not justified.

## After — actual results (same config)

| Check | Result |
|---|---|
| Fresh Linux desktop build (271 targets, 98 s) | ✅ `voracle-desktop` 6,873,280 B (+7,352 B, +0.11% vs baseline) |
| `voice-packs-test` (26 fixtures) | ✅ ALL OK, 51 checks (34 baseline checks with identical output + 17 added) |
| `locale-test` (+ French catalog) | ✅ ALL OK, 41 checks |
| `voracle-desktop --smoke` (offscreen) | ✅ exit 0 |
| `beatrice-lifecycle-test <shared> 2` | ✅ fd=4 stable, RSS 8.7→92.2 MiB |
| Native fixtures spk0 / spk0+5 / spk8 / spk14 | ✅ bit-identical to phase-1 hashes (`10274af2…`, `30dde02d…`, `f273610f…`, `44a5fc52…`); RTF in the same noisy range as before (0.68–1.18 observed across runs) |
| env DSP `ctest` | ✅ 2/2 |
| Binary UI strings | ✅ identical set before/after (preset labels now JSON-sourced `tr()` keys; all catalog keys verified present) |
| `engine/` diff | ✅ empty |

## LOC (production, excl. tests/vendor/generated)

Desktop production C++: **1,276 → 1,334 (+58, +4.5%)** — declaration/split
overhead in the pack store (735 → 131 + 618) and readability expansion in
the live path (150 → 152 + 48, whose classes previously occupied 33 lines
inside `live.hpp`), partly offset by the dedupes above. Test/tool LOC grew
by design: `voice-packs-test` 112 → 131, new fixture generator 260.
The +58 is declarations and readable formatting, not new logic: no new
behavior, only helpers replacing duplicated blocks.

## Blockers / not run (remaining for release)

- **Six-variant desktop CI not run locally** (only Linux x86-64 avx2):
  Windows avx2/sse2 + ARM64-neon and Linux ARM-neon need CI. The
  Windows-only paths (QtMultimedia capture/playback) are verified by
  inspection — the reformatted capture loop is logic-identical but had no
  Windows build available here.
- **Concurrent model switching / UI start-stop lifecycle** headless test
  still open (no harness; worker threading unchanged).
- **Sustained 600 s continuity** not re-run (engine untouched; lifecycle +
  fixture parity instead).
- **On-device**: single user-reported Galaxy validation (above); the full
  voice/pitch/ambience/routing matrix remains open per `ROADMAP.md`.
- **Catalogs**: preset-label keys were already present in all 16 `.ts`
  files, so no regeneration was needed. (No `lupdate` step exists in the
  documented workflow; a new preset label needs catalog entries added on
  both platforms, same as before.)
- `android/tools/audio-routing/VoracleRouteProbe.java` remains standalone
  Java by design (phase-2 note stands); Android pack store untouched.

## Remaining for later phases (per ROADMAP)

Six-variant CI/release validation, concurrent-switching test, repo-wide
C++ formatting decision, version bump and publish (not done here).

---

# Technical debt — 2.4.4 final bounded maintenance pass

Fast release pass over the uncommitted phase-3 changes above (worktree
only; nothing committed, pushed, tagged or published). Only obvious safe
simplifications; no broad reformat.

## Findings and fixes

1. **Pack extraction memory (phase-3 regression) — fixed.** Phase 3
   replaced the streaming model extraction with a whole-model `QBuffer`
   (~17.5 MB per file) just to hash the bytes for the manifest, on top of
   the mmap'd ZIP. `extractEntry` now streams chunks straight to the
   staging file and feeds the same chunks to an incremental
   `QCryptographicHash` (optional out-parameter, desktop-only), restoring
   the pre-phase-3 streaming behavior without the second read. The
   generated `manifest.json` is byte-identical (verified by the pack test,
   which hashes and re-scans installed packs).
2. **Dynamic ambience translations — verified correct, kept.** The
   per-id `tr()` if-chain was replaced by `tr(asset label)`. Checked
   programmatically: all 10 profile JSON labels are byte-identical to the
   old literals and present as `<source>` keys in the `Window` context of
   all 16 `.ts` catalogs, so every locale resolves exactly as before.
   Unknown presets keep the English asset label (Qt fallback), matching
   the old behavior. `docs/localization.md` updated accordingly.
3. **AGC arithmetic — verified bit-identical.** Re-simulated old inline
   loops vs. the new `Agc` class in float32 over 200,000 mixed-level
   samples at both targets (0.08/0.10): 0 differing samples. The clamp
   comment was corrected (gain correction is band-limited to [1, 4];
   only the output sample is clamped to ±0.98).
4. **Build portability — one hazard avoided.** An initial
   `QByteArrayView` hash overload (clean on local Qt 6.8.2) was replaced
   with the `QByteArray` overload available on all supported Qt versions,
   after noting CI's Ubuntu Qt 6.4.2 may lack it. No deprecation warnings
   remain; the copy is one bounded 64 KiB chunk per inflate step.
5. **Fixture determinism — fixed.** `tools/voice-pack-fixtures.py` now
   pins ZIP entry timestamps; two fresh generations are byte-identical
   (previously differed only in timestamps).
6. **Release/version prep.** Android `versionName 2.4.4`, `versionCode
   22` (previous release verified: tag `v2.4.3` and HEAD both carry code
   21 / 2.4.3, so 22 is the correct monotonic successor). README version
   line updated. CI tag filters moved to `v2.4.4-ci-*` / `v2.4.4` in both
   workflows, the Android sign-job condition and the signed artifact name
   aligned to `Voracle-2.4.4-android-arm64.apk`, plus
   `tools/voice-pack-fixtures.py` added to path filters so fixture-only
   changes trigger builds. Desktop CI now generates the fixtures and runs
   `voice-packs-test` on Linux and Windows in the package steps (Android
   keeps its in-code JVM builder).

## Actual results (this pass)

| Check | Result |
|---|---|
| Desktop build (Linux x86-64, Release, fresh dir) | ✅ 271 targets, `voracle-desktop` 6,873,480 B, no new warnings |
| `voice-packs-test` (26 generated fixtures) | ✅ ALL OK, 51 checks |
| `locale-test` | ✅ ALL OK |
| `voracle-desktop --smoke` (offscreen) | ✅ exit 0 |
| `beatrice-lifecycle-test <shared> 2` | ✅ fd=4 stable, RSS 8.7→92.2 MiB |
| Native fixtures spk0 / spk0+5 / spk8 / spk14 | ✅ bit-identical to phase-1 hashes (`10274af2…`, `30dde02d…`, `f273610f…`, `44a5fc52…`); RTF 1.14–1.55 under build load (noisy, no regression signal) |
| Sustained 600 s continuity (`beatrice-bench`, spk0, full `speech600.f32`) | ✅ 60,000 frames → 14,398,920 samples, all finite, RMS 0.03264, 0/600 dead seconds (18 near-silent seconds are quiet speech), no clicks (max \|Δ\| 0.35, consistent with speech transients); first 10.48 s bit-identical to the short bench; RTF 1.61 under parallel build load, RSS ≈ 76 MiB steady |
| Concurrent switching probe (throwaway, not committed) | ✅ serialized speaker rebuilds on the worker thread (product pattern) + concurrent construction churn on a second thread, all 15 speakers: no failures, fd count stable. (Note: speaker is fixed at `Stream` construction — there is no in-place switch API to race.) |
| AGC equivalence simulation | ✅ 0/200,000 differing samples at both targets |
| Android unit tests | ✅ 22/22 pass |
| Android release APK (unsigned, offline) | ✅ `app-release-unsigned.apk` 20 MiB; `aapt2 dump badging`: `versionCode 22`, `versionName 2.4.4`, identity/minSdk/targetSdk unchanged |
| env DSP ctest | ✅ 2/2 |
| `engine/` diff, fixtures determinism | ✅ empty / ✅ byte-identical |

## Blockers / not run

- **Six-variant desktop CI and signed release not run** (no tag pushed,
  per scope): Linux avx2/sse2/neon + Windows avx2/sse2/neon must pass on
  the `v2.4.4` tag; the new CI `voice-packs-test` steps are unverified on
  Windows runners. Windows-only realtime paths remain verified by
  inspection only.
- **On-device validation** still rests on the single user-reported Galaxy
  check (phase 3 record); the full voice/pitch/ambience/routing matrix
  remains open in `ROADMAP.md`.
- The desktop UI start/stop path still has no headless harness; the
  switching probe covers the engine lifecycle pattern the UI uses
  (serialized rebuild on `AudioWorker`).
- Repo-wide C++ formatting remains deferred (phase-3 measurement stands).

---
