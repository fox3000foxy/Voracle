# Voracle

> [!IMPORTANT]
> **Deprecated / No longer maintained.** Voracle is no longer actively developed or supported. For an actively developed alternative, see **[VoiceMaude](https://github.com/joynix28/VoiceMaude)**.
>
> Existing Voracle releases and source code remain available for archival purposes. VoiceMaude is a separate project, not an official Voracle update.

[![License](https://img.shields.io/badge/license-Apache%202.0-blue.svg)](LICENSE)

[![Release](https://img.shields.io/github/v/release/fox3000foxy/Voracle)](https://github.com/fox3000foxy/Voracle/releases)
[![Android](https://img.shields.io/badge/Android-8%2B-3DDC84?logo=android&logoColor=white)](#android)
[![Chromium](https://img.shields.io/badge/Chromium-extension-4285F4?logo=googlechrome&logoColor=white)](#chromium)
[![Inference](https://img.shields.io/badge/inference-local-blue)](#models)
[![Downloads](https://img.shields.io/github/downloads/fox3000foxy/Voracle/total)](https://github.com/fox3000foxy/Voracle/releases)

Real-time, local voice conversion powered by MeanVC2 and Vocos. Choose from seven voice profiles: Skye, Sebastien, Axel, Harper, Quinn, Justus and Solara. Audio inference runs on your device.

## Chromium

1. Download **voracle-chromium.zip** from the [latest application release](https://github.com/fox3000foxy/Voracle/releases/tag/v1.0.0).
2. Extract the ZIP into a permanent folder.
3. Open `chrome://extensions` (or `edge://extensions`).
4. Enable **Developer mode**, click **Load unpacked**, and select the extracted folder containing `manifest.json`.
5. Open the extension popup, select a voice and allow microphone access when requested.
6. Reload the website that uses your microphone and select the Voracle virtual microphone where available.

The first use downloads approximately 176 MiB of models from GitHub. Subsequent sessions reuse the verified local cache. Keep the extracted folder in place. To update, replace its contents and reload the extension. This is a browser virtual microphone, not a system-wide audio device.

## Android

1. Download **voracle-android.apk** from the [application release](https://github.com/fox3000foxy/Voracle/releases/tag/v1.0.1).
2. Open the APK and allow installation from the downloading app if Android asks.
3. Launch Voracle, grant microphone and notification permissions, and select a voice.
4. Start conversion and enable monitoring if desired. Use headphones to avoid feedback.

The initial APK includes the models and can run offline. It targets ARM64 devices running Android 8 or later. This initial build is debug-signed.

### Experimental virtual microphone

For compatible Samsung devices, install [Shizuku](https://shizuku.rikka.app/), start it in ADB mode and enable Voracle's virtual microphone notification. Grant the requested permission, tap **Arm**, start recording in a compatible app, then tap **Convert**. Tap **Turn off** to stop. Android microphone arbitration may prevent concurrent recording; this feature is not guaranteed on every device. Shizuku is not required for local monitoring.

## Models

The versioned [models-v1 release](https://github.com/fox3000foxy/Voracle/releases/tag/models-v1) contains the neutral MeanVC2 ONNX graphs and Vocos vocoder. The Chromium extension downloads them automatically and verifies SHA-256 hashes. The voice catalog describes embeddings and vocoder selection.

See the model release NOTICE and licenses for upstream attribution.

## Source

- `engine/`: C++ inference engine and APIs
- `android/`: Android client
- `extension/chromium/`: Chromium virtual microphone
- `web/`: experimental browser studio and WASM engine
- `catalog/`: voice profiles

The standalone browser studio is experimental and is not part of the validated application release.

## License

Original Voracle source code is licensed under the [Apache License 2.0](LICENSE). See [NOTICE](NOTICE) for attribution. Third-party code and dependencies retain their respective licenses. Model weights and voice embeddings are not relicensed by the project source license; see [model notices and licenses](docs/model-licenses/NOTICE) and the applicable asset terms.
