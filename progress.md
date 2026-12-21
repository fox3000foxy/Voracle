# Voracle 2.6.0 Low Footprint — phase 2 progress log

Worktree `voracle-260`, branch `refactor/2.6.0` on official 2.5.0 (`4e42a78`)
+ phase-1 commit `c467287`. User direction: FLTK approved; execute the full
`docs/roadmap-2.6.0.md`; Qt kept until parity is proven; local commits only;
no version bump, no push, no system installs. Builds isolated under
`/partitions/donnees/builds/voracle-260/build*`, parallelism 2, pinned
pocketfft `/partitions/donnees/builds/voracle-244/dependencies/pocketfft`.

## Plan (staged, independently tested commits)

- **A. UI-independent foundations:** pure locale resolver (16 langs), text
  catalog (`.ts` → binary format shared by Qt/FLTK), settings store (INI,
  shared keys/defaults), native controller state machine (start/stop/
  recovery/device-switch), single-instance core (flock + unix socket),
  device-enumeration core (pactl parser), tests.
- **B. GUI-independent pack validation/storage:** `core/pack-store` (ZIP
  reader, JSON via mini-parser, SHA-256, catalog merge) + Qt delegation;
  voice-packs-test must pass unchanged.
- **C. Decouple `live.hpp` from Qt:** `QCoreApplication::translate` →
  injectable device-name parameters; `core/audio-pipeline` shared helpers
  (AGC, gain/enhance/noise blend) reused by Qt and FLTK,
  bit-exact against the original inline math.
- **D. FLTK frontend (`apps/fltk/`):** full control parity (voices, packs,
  devices, sliders, toggles, advanced page, environment panel), HarfBuzz +
  FriBidi text rendering, RTL mirroring for `ar`, keyboard navigation,
  DPI scaling, StatusNotifierItem tray (DBus), flock+socket single
  instance, themes matching Qt stylesheet, `--smoke`, pack icons, lazy
  device enumeration.
- **E. CLI/headless (`voracle-cli`):** `list-voices`, `list-devices`,
  `validate-pack`, `convert` (file→file via shared pipeline), `--check`
  exit codes; headless device-less operation documented.
- **F. Audio/memory optimizations (measured):** selective loading already
  shared-weights; scratch reuse; `live.hpp` RT-path allocation audit
  (rnnoise recreate only on enable edge — already); SIMD already forced;
  sanitizer runs (ASan/UBSan builds of tests), long-session loop test.
- **G. Packaging:** FLTK static linking evaluation, LTO measurement,
  `ldd` closure comparison, optional minimal-distribution note; Qt fallback
  decision recorded with evidence. Roadmap checkboxes updated only with
  evidence; `phase2-report.md` at the end.

## Decisions / discoveries so far

- FLTK 1.4.5 (latest stable, Apr 2026; tarball MD5 `8308c6bb…` matches
  fltk.org) is being built isolated alongside the phase-1 measured 1.3.11.
  Decision between them is by measured integrated footprint, not by age.
- HarfBuzz/FriBidi/FreeType dev headers were obtained with
  `apt-get download` + `dpkg -x` into
  `/partitions/donnees/builds/voracle-260/deps-text/` (no system install).
  Runtimes are system libraries already present (Qt closure includes
  libharfbuzz/libfreetype).
- Translation sources are complete (0 unfinished in all 16 `.ts` files, no
  numerus forms) — a binary catalog compiled from the same `.ts` files can
  serve both frontends, preserving `tr()` fallback semantics.
- `live.hpp` uses Qt only for two device-name strings
  (`QCoreApplication::translate`) — decouple by parameter, no behavior change.
- `audio-recovery.hpp`/`device-selection.hpp`/`pack-ids.hpp`/
  `live-settings.hpp` (phase 1) are reused as-is by the new controller.

## Bugs found and fixed while testing (evidence, not speculation)

1. **Locale-sensitive JSON parsing (fr_FR crash).** The mini JSON parser in
   `core/pack-store.cpp` used `std::strtod`; in `fr_FR.UTF-8` it consumed
   the `,` after `1` as a decimal separator, so every built-in catalog
   threw "Catalogue de voix invalide" and the Qt app aborted at startup.
   Replaced with a locale-independent JSON number grammar; regression check
   in `core-foundation-test` ("catalog JSON parses numbers before commas").
2. **ZIP EOCD scan underflow (segfault).** `parseZip` computed
   `total - (65536+22)` in `size_t` then cast to `long`; for files smaller
   than 64 KiB the window start went negative and `le32` read before the
   mmap. ASan pinpointed `le32`/`pack-store.cpp:513` on the malformed
   fixtures (`truncated.zip`…). Fixed with bounded `size_t` window math;
   full `voice-packs-test` now passes under ASan/UBSan and 3× Release.
3. **FLTK device-enumeration self-trigger.** The worker loop called
   `refresh.request()` itself, which re-armed forever → ~13 % idle CPU
   (measured before fix). Replaced with a GUI-requested condition variable;
   idle CPU is now 0,000 % (same 3 s window, same harness).
4. **FLTK nested timeout doubling.** The UI poll used
   `add_timeout(+repeat_timeout)` inside the handler, doubling handlers
   every tick. Replaced with a single self-rearming `repeat_timeout`.
5. **FLTK device ids were labels.** `currentId()` returned menu labels
   instead of backend ids, so non-Default selections would open the wrong
   PulseAudio device. Ids are now kept index-aligned (`inputDeviceIds_`/
   `outputDeviceIds_`), unavailable entries are deactivated menu items,
   and Start gating goes through `Controller::selectionValidFor`.
6. **FLTK voice pitch was hardcoded to 0** and models dir came from a
   dangling `user_data` pointer to a temporary string. Both now come from
   the catalog entry by index.
7. **FLTK environment panel was an empty group** (combo existed, no
   sliders, profile never applied). It now mirrors Qt `populate()`: five
   sliders + Reset, real profile parsing (label/asset/gains), persisted
   selection, live `EnvironmentControls` sync.
8. **`restartSelf()` exited without relaunching** (pack import/delete left
   the app dead). It now spawns `<exe> --voracle-restart` and hides the
   window so `Fl::run()` returns and threads join cleanly.

## Measured results (Xvfb :99, 800×700, identical harness, medians)

Integrated frontends (not shells), window open, no model loaded:

| Metric | Qt 2.5.0-baseline build | FLTK 1.4.5 integrated |
|---|---:|---:|
| Idle PSS | 95,848 KiB | **13,389 KiB** (7,2×) |
| Idle RSS | 126,400 KiB | **18,508 KiB** |
| Private | 70,884 KiB | **11,576 KiB** |
| Idle CPU (3 s) | 0,000 % | 0,000 % |
| Binary | 8,284,904 B | 9,386,128 B (static FLTK inside) |
| `ldd` closure (binary+libs, dedup) | 121,718,576 B (95 libs) | **32,668,424 B** (44 libs) |

Audio equivalence: `beatrice-bench` (shared weights, synthesized 3 s
220 Hz tone, speaker 0, pitch 0) — RMS 0,144047 both sides, output
bytes **bit-identical** (SHA-256 `3d6ec14a…`, `cmp` clean). RTF ~0,59
both sides (load-dependent; output unchanged).

Shaping: `shapeText("Hello مرحبا", 13)` → shaped, 11 glyphs, width
71,4 px with charset-coverage font selection; the earlier Type1 fallback
font is avoided. FLTK `--smoke` and Qt `--smoke` both exit 0 under Xvfb.

Tests: `voice-packs-test` ALL OK (incl. all 13 malformed fixtures),
`core-foundation-test` ALL OK (30 checks), `audio-pipeline-test` ALL OK
(bit-exact vs original inline math), `locale-test` ALL OK (16 langs),
`core-interfaces-test` ALL OK, ctest single-instance suites passed in the
interrupted run's background result (preserved evidence).

## Remaining / blocked (documented, Qt stays available)

- Windows FLTK tray + single-instance named pipes: Linux-first here;
  Windows paths are stubbed (`tray.cpp` non-Linux returns false → close
  quits, never traps) and must be validated on real Windows.
- True AT-SPI accessibility tree: FLTK has none; accessible names are
  exposed via `copy_tooltip` and keyboard focus is native. Not claimed
  as screen-reader parity.
- Real-desktop validation (DPI monitors, RDP/X2Go, tray hosts, screen
  readers, Android battery/thermal) — user validates real devices later.
- LTO/static-linking and minimal-distribution packaging evaluation is
  documented in `phase2-report.md` with the measured closures above;
  no package recipe changed in this phase.
