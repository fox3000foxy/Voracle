# Voracle Android

The app captures mono microphone audio at 48 kHz in 20 ms blocks, applies
optional RNNoise before and after the C++ voice converter, and plays Voracle
locally. A microphone foreground service keeps the stream running when the
activity rotates, moves to the background, or the screen turns off. Start
the service from the visible app and stop it in the app or via its notification.
Wear headphones while testing live monitoring.

Settings persist across launches. The shared native Beatrice engine processes
80 ms blocks, with optional RNNoise and environmental audio effects.

## Build

Use Gradle 9.6.1, JDK 17 or 21, Android SDK 36, NDK 27.0.12077973 and CMake 3.22.1.
Prepare the public native weights as described in the root README.

From this directory:

```bash
gradle :app:assembleDebug -PpocketfftRoot=/path/to/pocketfft -PrnnoiseRoot="$(realpath ../third_party/rnnoise)"
```

The APK bundles shared FP32 weights and fifteen speaker conditioning records.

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
