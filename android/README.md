# Voracle Android

The app captures mono microphone audio at 48 kHz in 20 ms blocks, applies
optional RNNoise before and after the C++ voice converter, and plays Voracle
locally. A microphone foreground service keeps the stream running when the
activity rotates, moves to the background, or the screen turns off. Start
the service from the visible app and stop it in the app or via its notification.
Wear headphones while testing live monitoring.

Settings persist across launches. Voice conversion, RNNoise switches and
strengths, ODE steps, pitch, monitoring and output volume apply during the
session. Monitoring starts muted by default. Playback buffer and the actual
output sample rate (8 to 48 kHz) take effect at the next start. Inference uses
one CPU thread.

## Build

Use Gradle 8.9, JDK 17 or 21, Android SDK 35, NDK 27.0.12077973 and CMake
3.22.1. Extract the ONNX Runtime Android 1.26.0 AAR from Maven Central and
locate the PocketFFT header, the prepared RNNoise source tree and Rubber Band 3.3.0 source.

From this directory:

```bash
gradle :app:assembleDebug \
  -PortAndroidRoot=/absolute/path/to/unpacked-ort-aar \
  -PpocketfftRoot=/absolute/path/to/pocketfft \
  -PrnnoiseRoot=/absolute/path/to/rnnoise \
  -PrubberbandRoot=/absolute/path/to/rubberband-3.3.0
adb install -r app/build/outputs/apk/debug/app-debug.apk
```

## Model assets

The APK bundles neutral MeanVC2 and Vocos models plus the seven public voice profiles. See the root README for installation. For source builds, populate assets/models_int8 with asr, dit, fbank, gtm and vocos ONNX files, and assets/voices with the catalog embeddings. The asset manifest verifies sizes and SHA-256 hashes.

## Samsung virtual microphone

Enable the virtual mic notification in Voracle and grant the requested
Shizuku permission. Shizuku must be running in ADB mode. The notification
stays available while the virtual microphone is off.

Tap **Arm**, then start recording in Samsung Voice Recorder. Tap **Convert**
in the notification to open the physical microphone and start Voracle.
**Turn off** stops capture and releases the single-UID route. The route
uses 48 kHz PCM and leaves the saved local playback rate intact.

Some Samsung builds arbitrate the physical and virtual recording sessions as
two microphone clients. If Android silences Voracle, the notification shows
the blocked state. The route and notification do not alter this policy.
