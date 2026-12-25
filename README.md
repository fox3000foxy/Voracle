# Voracle

Real-time, local voice conversion for Android, Windows and Linux, powered by Beatrice 2.0.

[![Release](https://img.shields.io/github/v/release/fox3000foxy/Voracle)](https://github.com/fox3000foxy/Voracle/releases/latest)
[![License](https://img.shields.io/github/license/fox3000foxy/Voracle)](LICENSE)

## Screenshots

![Voices](docs/screenshots/voices.png)

![Voice bank](docs/screenshots/voice-bank.png)

![Ambiences](docs/screenshots/ambience.png)

## Download and installation

Download the appropriate package from [Releases](https://github.com/fox3000foxy/Voracle/releases/latest).

- Android (ARM64, Android 8+): install the APK and grant microphone access. Virtual microphone routing may require additional setup. The package ID changed in 2.0; uninstall the old public app separately.
- Windows (x64 AVX2/FMA or SSE2, ARM64 NEON): extract the ZIP and run voracle-desktop.exe. Install the appropriate Microsoft Visual C++ redistributable if needed.
- Linux (x64 AVX2/FMA or SSE2, ARM64 NEON): extract the archive and run ./voracle-desktop. On Debian 13, install libqt6widgets6 libpulse0 libsamplerate0 pulseaudio-utils. Other distributions may require equivalent packages.

Keep the desktop models and environmental directories alongside the executable. Select AVX2 for compatible x64 CPUs, SSE2 for older x64 CPUs, or NEON for ARM64.

## Features

- 15 built-in voices (the official Flamingo pack), with calibrated pitch defaults and adjustable pitch.
- Runtime voice packs: import, update and remove custom voices without rebuilding the app.
- Optional pack and voice icons, persistent imports and instant voice switching.
- Automatic localization in 16 languages, with English fallback and Arabic right-to-left support.
- Local inference, microphone and output selection, RNNoise denoising.
- Native desktop applications and an Android application.
- No cloud inference service required.

Browser extensions from earlier releases are legacy and are no longer maintained.

## Voice bank

The **Voice bank** page lists 196 extra voices to search, listen to and download one by one
(about 1.6 MB each, plus 17 MB the first time). Installed voices join the others and work offline.
Nothing is contacted until that page is opened. See [Voice bank](docs/voice-bank.md).

## Custom voice packs

Voracle ships with 15 voices and supports additional Beatrice v2 voice packs.
Select **Import voice pack** in the voice section and choose a compatible ZIP.
Imported packs survive app restarts and updates and can be removed independently.

Want to distribute your own voices?

- [Create your own voice pack](docs/create-voice-pack.md): step-by-step tutorial.
- [Pack builder](tools/create-voice-pack.py): validate and package native models using Python.
- [Starter metadata](templates/voice-pack/): copy and customize the example JSON files.
- [Runtime pack specification](docs/voice-packs.md): technical format and validation rules.

## Languages

English, French, German, Spanish, Italian, Portuguese, Russian, Turkish,
Arabic, Hindi, Chinese (Simplified), Japanese, Korean, Indonesian, Thai and
Vietnamese. The interface follows the system locale, with English as fallback.
See [localization](docs/localization.md) for details.

## Models and credits

The multispeaker model is available at [Hugging Face](https://huggingface.co/fox3000foxy/beatrice-fr-multispeaker).

The Android engine incorporates the [Beatrice Kotlin port by IchiGirl](https://github.com/ichigirl/beatrice-v2-kotlin-port), licensed under MIT. See NOTICE and android/third-party/beatrice-kotlin-MIT.txt.

The voice bank comes from the official [Beatrice](https://huggingface.co/fierce-cats/beatrice-trainer) base checkpoint (MIT), trained on [LibriTTS-R](https://www.openslr.org/141/) (CC BY 4.0). Names and portraits are fictional.

Voracle's original code is Apache-2.0. Third-party components and model assets retain their own licenses.

## Building Android

Use JDK 17, Android SDK 36, NDK 27.0.12077973, CMake 3.22.1 and Gradle 9.6.1.
Export the public checkpoint with `tools/beatrice/export_native.py`, then run `tools/prepare-android.sh /path/to/exported-native-weights`
(or stage the pinned official pack, as CI does: `python3 tools/official-flamingo-pack.py stage --zip Official-Flamingo-Pack.zip --catalog-out android/app/src/main/assets/voice-catalog.json --models-dir android/app/src/main/assets/beatrice-native --manifest`).
From the android directory, run `gradle assembleRelease -PrnnoiseRoot="$(realpath ../third_party/rnnoise)" -PpocketfftRoot=/path/to/pocketfft`.
Sign the resulting APK with your own key. The app version is 2.4.5 (version code 23). The UI language follows the device/system locale automatically.

Voracle is a single application with a fixed identity (`Voracle`, package ID `com.fox3000foxy.voracle`); there are no build-time editions. See [Runtime voice packs](docs/voice-packs.md) for packs users import into an installed app (including optional pack/voice icons).


## Building desktop

The [desktop CI workflow](.github/workflows/desktop.yml) documents the
dependencies and build commands for Windows and Linux, including Qt 6,
Qt Linguist tools, zlib, libsamplerate and pocketfft. Stage the official
native models and catalog as shown in the workflow before building.

## License

See [LICENSE](LICENSE) and [NOTICE](NOTICE) for code and third-party notices.
Only redistribute voice models for which you have the appropriate rights.
