# Voracle Audio Post-Processing (experimental)

Standalone, allocation-free-in-callback DSP module, C++17: low/high-pass,
low/high-shelf, band-pass, peak, notch; up to 8 cascaded bands,
gain and bypass. Filter coefficients are configured off the audio callback.
Sample rate is provided by the caller (tested 24/48 kHz).

Build and test on Stella:

```sh
cmake -S engine/audio_post_processing -B /tmp/voracle-audio-dsp-build
cmake --build /tmp/voracle-audio-dsp-build -j2
ctest --test-dir /tmp/voracle-audio-dsp-build --output-on-failure
```

The environmental renderer is connected to the converted 24 kHz voice path
in `LiveEngine` and to the `HookSession` inference worker. The full eight-band
EQ remains available as a standalone library; the experimental environmental
presets currently use only gain, a first-order low-pass, and ambience mixing.
Opus/Ogg decoding always runs on a separate worker, not inside the audio path.

## Streaming ambience pipeline (prototype)

- `OpusDecoder`: local Ogg/Opus files decoded at 48 kHz mono. Never use
  disk I/O or Opus decode in a real-time audio callback.
- `Downsampler48To24`: stateful Blackman-windowed 63-tap FIR decimator,
  cutoff 10.2 kHz, 31 source-frame group delay. It emits one 24 kHz sample
  for every two 48 kHz input samples. For full-stream alignment compensate
  the FIR delay during offline rendering or scheduling.
- `Mixer`: independent voice and ambience gains, ambience enable, bypass,
  float mono sample mixing and hard clamp at +/-1. It expects matched sample
  rates and is allocation-free during `mix`.
- Profiles are described by JSON metadata in `app/src/main/assets/environmental/`.
  Ambience audio is bundled under `app/src/main/assets/environmental/ambiences/`.
  Android JNI via `voracle_environment` handles 24 kHz output after conversion.
  Smooth realtime profile hot-swapping and a proper limiter remain future work.

Host build with codecs:

```sh
cmake -S engine/audio_post_processing -B /tmp/voracle-audio-codecs-build -DVORACLE_ENABLE_OPUS=ON
cmake --build /tmp/voracle-audio-codecs-build -j3
ctest --test-dir /tmp/voracle-audio-codecs-build --output-on-failure
/tmp/voracle-audio-codecs-build/test_opus_pipeline path/to/foret-lisiere.opus
```

## Background ambience streaming (experimental)

- `SpscAudioRing` is bounded FIFO for exactly one producer and one consumer.
  6000 mono float frames occupy 24 KB at 24 kHz. Push/pull is lock-free and
  allocation-free. No implicit voice-path delay is introduced.
- `AmbienceStream` uses a worker thread to decode Ogg Opus at 48 kHz,
  decimate to 24 kHz and prefill the ring. `pull` is safe for callbacks:
  it never waits on files, decoding, or a mutex. Missing samples are zeroed.
- `start`, `set_source`, `stop` are control-thread operations; never call
  them concurrently with `pull` during a restart, or from the callback.
  In particular, changing source is not yet a realtime-safe hot swap.
- Looping uses Opus seek while **preserving FIR state and decimator phase**
  across the boundary. The bundled debug recordings are **preprocessed** with
  offline 1-second equal-power overlaps. The Opus codec may still introduce
  a small decoded sample discontinuity; audible review is required.
- A 5 ms fade is used on startup/underrun recovery, not at every file loop.
- Remaining: nonblocking live profile hot swaps, true crossfade on profile
  changes, better underrun recovery, optional output limiter, and validation
  on a real arm64 Android device. The native JNI bridge was host-compiled
  using OpenJDK JNI headers, but ARM64 compilation needs the Android NDK.

Host tests: `test_ambience_stream <opus-file>` tests 12 s realtime
consumption and source reload; `test_loop_short <opus-file>` exercises loops
with a 160 ms Opus test fixture.


## Android test integration

- `EnvironmentLibrary` checks the metadata, SHA-256, file size and allowed
  asset filenames; copies Opus to private app storage outside the audio path.
- `EnvironmentalEffects` loads `libvoracle_environment.so` and applies a native
  renderer directly to 24 kHz model output on the inference worker.
- Both `LiveEngine` and `HookSession` process the converted voice before
  AudioTrack output / hook sample-rate conversion.  Non-24k backends bypass it.
- UI: Beatrice -> Advanced settings -> Environmental Effects.
  Selections are persisted. They apply on the **next** live or hooked session;
  changing the selection does not interrupt an active stream.
- **Release builds contain no audio** from the unlicensed test library and do
  not offer these sample-based presets. Source files remain on Stella at

The repository's Android gradle build has not been run on Stella because
Android SDK platforms and the NDK are not installed (only platform-tools).


## Voracle Private Android integration

The module is integrated into the `feature/private-public-alignment`
worktree under `engine/audio_post_processing` (moved there from the
Android-specific path in 2.4.4 phase 1; both CMake consumers updated). Its JNI
entry point uses `com.fox3000foxy.voracle.EnvironmentalEffects`; it is not the
Beatrice reference app bridge.

For the Android Private stream, the decoded ambience remains at **24 kHz**,
with the native renderer using a stateful 2x linear interpolator when the
converted voice is emitted at **48 kHz**. Profiles support output at **24 or
48 kHz**; other output rates bypass environmental treatment. The 48 kHz
feature has an independent 4-second host test with underflow assertions.

Build using the Android SDK and Gradle 9.6.1 (AGP 9.4.1):

    ANDROID_HOME=/partitions/donnees/sdk/android-sdk \
    /tmp/gradle961/gradle-9.6.1/bin/gradle :app:assembleDebug \
    --offline -PrnnoiseRoot=/home/lsannier/projects/audio/Voracle/voracle-repo/engine/deps/rnnoise

The experimental Ogg Opus test media is shipped only in an Android *debug*
APK and excluded from Git. Rights must be independently verified before
public distribution. No realtime hot swap, sophisticated physical room
simulation, Lombard speech generation or end-to-end on-device listening test
has been performed yet.
