# Voracle

Real-time, local voice conversion for Android, Windows and Linux, powered by Beatrice 2.0.

[![Release](https://img.shields.io/github/v/release/fox3000foxy/Voracle)](https://github.com/fox3000foxy/Voracle/releases/latest)
[![License](https://img.shields.io/github/license/fox3000foxy/Voracle)](LICENSE)

## Installation

Download the appropriate package from [Releases](https://github.com/fox3000foxy/Voracle/releases/latest).

- Android (ARM64, Android 8+): install the APK and grant microphone access. Virtual microphone routing may require additional setup. The package ID changed in 2.0; uninstall the old public app separately.
- Windows (x64 AVX2/FMA or SSE2, ARM64 NEON): extract the ZIP and run voracle-desktop.exe. Install the appropriate Microsoft Visual C++ redistributable if needed.
- Linux (x64 AVX2/FMA or SSE2, ARM64 NEON): extract the archive and run ./voracle-desktop. On Debian 13, install libqt6widgets6 libpulse0 libsamplerate0 pulseaudio-utils. Other distributions may require equivalent packages.

Keep the desktop models and environmental directories alongside the executable. Select AVX2 for compatible x64 CPUs, SSE2 for older x64 CPUs, or NEON for ARM64.

## Features

- 15 built-in voices (the official Flamingo pack), with calibrated pitch defaults and adjustable pitch.
- Runtime voice packs: import validated ZIPs on Android and desktop (see [Runtime voice packs](docs/voice-packs.md)).
- Local inference, microphone and output selection, RNNoise denoising.
- Native desktop applications and an Android application.
- No cloud inference service required.

Browser extensions from earlier releases are legacy and are no longer maintained.

## Models and credits

The multispeaker model is available at [Hugging Face](https://huggingface.co/fox3000foxy/beatrice-fr-multispeaker).

The Android engine incorporates the [Beatrice Kotlin port by IchiGirl](https://github.com/ichigirl/beatrice-v2-kotlin-port), licensed under MIT. See NOTICE and android/third-party/beatrice-kotlin-MIT.txt.

Voracle's original code is Apache-2.0. Third-party components and model assets retain their own licenses.

## Building Android

Use JDK 17, Android SDK 36, NDK 27.0.12077973, CMake 3.22.1 and Gradle 9.6.1.
Export the public checkpoint with `tools/beatrice/export_native.py`, then run `tools/prepare-android.sh /path/to/exported-native-weights`
(or stage the pinned official pack, as CI does: `python3 tools/official-flamingo-pack.py stage --zip Official-Flamingo-Pack.zip --catalog-out android/app/src/main/assets/voice-catalog.json --models-dir android/app/src/main/assets/beatrice-native --manifest`).
From the android directory, run `gradle assembleRelease -PrnnoiseRoot="$(realpath ../vendor/rnnoise)" -PpocketfftRoot=/path/to/pocketfft`.
Sign the resulting APK with your own key. The app version is 2.4.3 (version code 21). The UI language follows the device/system locale automatically (English and French built in; see `docs/localization.md`).

Voracle is a single application with a fixed identity (`Voracle`, package ID `com.fox3000foxy.voracle`); there are no build-time editions. See [Runtime voice packs](docs/voice-packs.md) for packs users import into an installed app (including optional pack/voice icons).
