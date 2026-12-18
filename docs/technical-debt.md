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

Kotlin migration, MainActivity/ConversionService split, desktop UI refactor,
header/impl splits + formatting, shared pack-validation schema, archive
import hardening, CI/release validation, version bump.
