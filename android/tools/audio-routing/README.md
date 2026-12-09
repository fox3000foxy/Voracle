# ADB virtual microphone probe

The shell helper registers a recorder loopback with exactly one
`RULE_MATCH_UID` criterion. It uses the actual shell package attribution to
create a virtual AudioTrack. The target should open its recorder after the mix
is registered. On Samsung Voice Recorder, try starting the target capture
before Voracle acquires the physical microphone. Its preflight check can
reject recording while Voracle is already recording.
Android removes the route when the helper exits.

A debug Voracle build opens a loopback-only PCM endpoint when its private
files directory contains `route-probe.key`, a one-use 32-byte random key.
Voracle consumes this key and requires 48 kHz output for the probe. Stop
Voracle to close the endpoint. Keep Monitor audio off to exclude speaker
pickup during validation.

Compile the helper with an Android 35 SDK:

```bash
javac --release 8 -cp "$ANDROID_HOME/platforms/android-35/android.jar" VoracleRouteProbe.java
"$ANDROID_HOME/build-tools/35.0.0/d8" --min-api 26 \
  --lib "$ANDROID_HOME/platforms/android-35/android.jar" VoracleRouteProbe*.class
```

Push the DEX read-only with ADB. Run the helper as shell using
`app_process` with the DEX in `CLASSPATH`. The arguments are the one target
UID, a time limit in seconds, and the optional shell-private copy of the
one-use key. Without a key, the helper emits test tones.
