# Breath gate and live settings

Scope: the owner-approved optional, default-OFF post-Beatrice breath gate and
thread-safe hot updates for the desktop live path, plus the Android audit and
the safe Android extensions made from it. No version bump, no model/device
hot-swaps. This tree is the 2.4.4-derived desktop-recovery worktree
(recovery/tray work preserved); the pilot (`voracle-breath-test/REPORT.md`)
inspected an older private tree plus the public pack, and its pipeline
description was re-verified against this tree's `desktop/live.hpp` before
implementation (same stage order and defaults; the recovery loop and tray are
additions around the same `liveAudio` core).

## Breath gate (post-Beatrice only, no pre-gate)

The pilot's recommendation 2 was implemented: an optional Silero-VAD gate
applied **after Beatrice conversion** (in the desktop chain: after post
RNNoise and the output AGC, before the environment renderer and output gain;
in the Android chain: after Beatrice/RNNoise, before the environment
renderer). There is deliberately **no pre-Beatrice gate**: the pilot showed it
destroys quiet-speech onsets (-44 dB first 40 ms) while loud breaths pass it
anyway, and Beatrice already suppresses noise-only breath by ~31 dB.

Placement after the output AGC (rather than directly after RNNoise as in
pilot conditions 03/05) is required by the actual pipeline: the always-on
output AGC (target RMS 0.10, gain clamp x1-x4) would otherwise re-amplify
gated pauses back toward the target within seconds and largely undo a -16 dB
floor. The VAD therefore sees the post-AGC signal; AGC gain moves slowly
(seconds), so brief breath/pause regions reach the VAD at pilot-like levels.

Validated pilot parameters are preserved: Silero probability per 32 ms chunk,
hysteresis on=0.60/off=0.35 on 10 ms frames, 30 ms lookahead re-open, 120 ms
hangover, attack tau 5 ms / release tau 25 ms, with the floor exposed as the
adjustable attenuation (0-40 dB, default 16 dB). The gate delays audio by a
fixed 70 ms ring while active (>= 32 ms VAD chunk + 30 ms lookahead, plus
margin for resampler jitter in the 16 kHz side chain). While bypassed it is a
bit-exact, zero-delay pass-through; enable/disable crossfade over ~20 ms, and
the VAD state resets on the rising enable edge. Default is OFF in both UIs.

Measured on the actual downstream chain (RNNoise post 70% -> output AGC ->
gate, fed with the pilot's Beatrice outputs for the synthetic composite and
Record17; private audio, not in this repo):

| Region | Pilot (03/05) | This chain, gate vs bypass |
|---|---|---|
| speech (3 regions) | 0.0 dB | 0.0 dB |
| quiet synthetic breath | -12.3 / -18.3 dB | -14.0 dB |
| loud synthetic breath | 0.0 dB | 0.0 dB |
| synthetic fricative | 0.0 dB | 0.0 dB |
| whisper-like | -4.2 / -4.3 dB | -6.5 dB |
| quiet speech | -0.7 dB | 0.0 dB |
| speech+breath overlap | 0.0 dB | 0.0 dB |
| Record17 speech, first-40 ms onsets | ~0.0 dB | 0.0 dB |

Pilot limitations carry over unchanged: a broadband gate cannot separate
breath mixed *under* speech; loud breaths fool every VAD tested; the pilot
had no verified real-breath ground truth (synthetic shapes + unverified
auto-labels), and neither does this gate's validation. Do not claim verified
real-breath suppression.

### Silero inference without ONNX Runtime

The pinned model is Silero VAD v5.1.2 ONNX, SHA-256
`2623a2953f6ff3d2c1e61740c6cdb7168133479b267dfef114a4a3cc5bdd788f`
(MIT, Silero Team; license in `engine/silero-vad/LICENSE`). Runtime options
were inspected before choosing:

- System `libonnxruntime.so.1.21` on the build host: 16 MiB shared library,
  no development headers installed; the Python wheel is 28 MiB for the core
  `.so` alone (68 MiB directory). Shipping that for a 2.3 MiB model, plus
  per-platform builds, was judged the "unnecessarily huge ORT distribution"
  the task warned against.
- A hand-written C++ reimplementation of the 16 kHz graph branch was instead
  prototyped in NumPy and compared with ONNX Runtime: STFT magnitude
  (reflect-pad, basis correlation, 4 frames) -> 4 encoder convolutions ->
  one LSTM step -> sigmoid decoder. Parity is bit-close: max probability
  error 4.5e-07 across silence/sine/burst/noise golden sequences (see
  `desktop/breath-gate-test.cpp`). The shipped `engine/silero-vad/` core is
  that implementation; `generate_weights.py` re-extracts the weights from the
  pinned ONNX and refuses any other file hash. No ONNX Runtime dependency
  remains on either platform (weights are compiled in; the desktop binary
  gained ~1.2 MiB and no new shared libraries).

Cost on this host (single thread, loaded machine): Silero ~25 ms CPU per
second of audio (RTF 0.025), full gate ~0.019 RTF. Added latency when enabled
is the fixed 70 ms ring; zero when bypassed.

## Hot (live) settings

Desktop settings live in `LiveSettings` (`desktop/live-settings.hpp`):
UI-thread relaxed atomic stores, audio-thread per-frame loads with clamping
and click-free ramps (gain/mix/strength interpolated across each 10 ms
frame). No locks, no per-frame allocation, no capture restart. Verified with
a 300 ms hot-writer hammer (16M reads, also clean under ThreadSanitizer).

| Setting | Desktop | Android (pre-existing audit) |
|---|---|---|
| Added pitch | **hot** (per 10 ms Beatrice push; integer semitones) | hot (per push) |
| Voice/speaker | next start (Beatrice session owns speaker weights; not swapped live) | hot, but swaps the native engine and resets RNNoise on the audio thread when changed (existing behavior) |
| Input gain | **hot, ramped** | hot; was abrupt, now ramped (`GainSmoother`) |
| Output gain | **hot, ramped** | hot; was abrupt, now ramped |
| RNNoise pre/post enable | **hot** (states always created at start; recreated on enable edge) | hot (per push) |
| RNNoise strengths | **hot, ramped** | sliders existed but were **ignored** (always 100%); now blended like desktop (see below) |
| Source enhancement (HP/LP + input AGC) | **hot** (crossfaded mix; filter/AGC state always tracks) | n/a (no equivalent stage) |
| Output AGC | **hot toggle** (new; default ON, as before) | **absent** (no AGC anywhere on Android; not added - see limitations) |
| Breath gate + attenuation | **hot** (new, default OFF) | **hot** (new, default OFF, same shared C++ core via JNI) |
| Environment params (5 per profile) | hot (existing atomics) | hot (read per process call) |
| Environment profile choice | next start (renderer path loaded at start) | next start / rate change |
| Audio buffer | next start (device buffer) | next start |
| Input/output device | existing recovery design (locked while running; switch stops/restarts) | input device at mic start only; output rate **is** hot (existing track swap) |
| Output rate | n/a (device format negotiated at start) | **hot** (existing; gate instance recreated on rate change) |

### Android extensions made (safe, default-preserving)

- **RNNoise strengths fixed.** `BeatriceAdapter` read only the on/off prefs;
  the strength sliders were dead. `RnNoise.process` now takes a strength and
  blends dry/wet exactly like desktop. NOTE: this changes effective post
  RNNoise from 100% to the UI's 70% default for users who never touched the
  slider. That is the documented UI intent and matches desktop defaults, but
  it is a real behavior change to be aware of when comparing builds.
- **Gain smoothing.** Input/output gains ramp per 20 ms block instead of
  jumping; steady-state values (including the gain==1 exact case) unchanged.
- **Breath gate.** `audio/BreathGate.kt` + `voracle_silero` JNI library built
  from the same `engine/silero-vad` sources. Settings keys `breathGate`
  (default false) and `breathAttenuation` (default 16) are read per block,
  so both are hot; the advanced page gained the section, toggle and slider
  in all 16 locales.

Not extended, deliberately: Android AGC (adding a default-on AGC would change
every Android user's levels; adding it default-off is possible future work),
hot input-device or buffer swaps (AudioRecord/buffer rebuild mid-stream is
not a compatible-control change), and hot environment-profile or voice-model
swaps on desktop (would require stopping renderer/session state; Android's
existing voice swap is kept as-is and documented above).

## Localization

New desktop strings ("Output AGC", "BREATH GATE", "Breath gate",
"Breath attenuation", "Applies in real time.") and Android strings
("BREATH GATE" section, "Breath gate", "Breath attenuation") are translated
in all 16 shipped languages (desktop `.ts` catalogs report 130 finished
translations each; Android catalogs stay key-complete per `LocalizationTest`
rules). Breath-gate and AGC settings persist via the existing QSettings /
SharedPreferences mechanisms.

## Verification performed

- `breath-gate-test`: Silero parity vs ONNX Runtime golden vectors
  (max diff < 5e-7), bypass bit-exactness, speech preservation (0.00 dB),
  noise-tail attenuation (-15.96 dB at the -16 dB floor), onset protection
  (0.00 dB), click-free enable/disable/attenuation transitions, CPU bench.
- `live-settings-test`: ramp convergence/no-overshoot and a concurrent
  hot-update hammer; also run clean under ThreadSanitizer.
- Actual-chain harness (RNNoise 70% -> AGC -> gate) on pilot Beatrice outputs:
  table above.
- Existing desktop tests (locale, audio-recovery, tray, lifecycle) and an
  offscreen `--smoke` run pass; `voice-packs-test` unchanged (requires its
  fixture/workdir arguments).
- Android: SDK 36 / NDK 27 and Gradle 9.6 are not installed in this
  environment, so `./gradlew`-style builds are a **blocker** here (exact
  failure: plugin requires Gradle >= 9.6.0, host has 9.1.0; no SDK platform
  either). The new pure-Kotlin code was compiled and unit-tested directly
  with the cached Kotlin compiler (GainSmoother/BreathGate tests pass,
  RnNoise.kt compiles), and the JNI bridge was compiled and symbol-checked
  against host JDK headers. A full APK build still needs a proper SDK host.
- Package audit: no ONNX/ORT files, no private audio, no private weights in
  the tree (`git status` clean of such paths); the only added model data is
  the MIT Silero-derived weight arrays.

## Limitations and unresolved items

- No verified real-breath ground truth exists (pilot finding); gate benefit
  on real speech beyond the provided recordings is unproven.
- The gate adds 70 ms latency **when enabled** (default OFF: 0 ms).
- Enabling the gate or an RNNoise stage mid-stream resets that stage's state
  (VAD reset / RNNoise recreate); transitions are crossfaded/ramped but a
  brief state transient is inherent.
- Pitch changes apply in whole semitones from the next frame (engine API);
  there is no fractional-pitch smoothing.
- Android has no AGC (documented gap, not addressed); Android voice switching
  remains a heavy on-thread operation (pre-existing).
- Windows packaging was not built in this environment (Linux host): the
  silero-vad library is plain C++17 with no platform APIs, and the desktop
  CMake links it in the existing audio block, but a Windows build should be
  run before release.
