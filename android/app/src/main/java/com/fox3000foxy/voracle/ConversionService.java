package com.fox3000foxy.voracle;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Intent;
import android.content.SharedPreferences;
import android.media.AudioAttributes;
import android.media.AudioFormat;
import android.media.AudioRecord;
import android.media.AudioTrack;
import android.media.MediaRecorder;
import android.os.Build;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.PowerManager;
import android.util.Log;

import java.io.DataInputStream;
import android.os.ParcelFileDescriptor;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;

public final class ConversionService extends Service {
    static final String PREFERENCES = "conversion";
    static final String START_VIRTUAL = "com.fox3000foxy.voracle.START_VIRTUAL";
    static final String STOP = "com.fox3000foxy.voracle.STOP";
    private static final String CHANNEL = "conversion_quiet_v2";
    private static final int RATE = 48000;
    private static final int BLOCK = 960;
    private final Handler main = new Handler(Looper.getMainLooper());
    private Thread worker;
    private volatile boolean running;
    static volatile boolean active;
    static volatile float inputLevel, outputLevel;
    // Immutable snapshots for the UI; never share mutable audio buffers with Canvas.
    static volatile float[] inputWave = new float[128];
    static volatile float[] outputWave = new float[128];
    private static float[] waveform(float[] samples) {
        float[] points = new float[128];
        if (samples.length == 0) return points;
        for (int i = 0; i < points.length; i++) {
            int start = i * samples.length / points.length;
            int end = Math.max(start + 1, (i + 1) * samples.length / points.length);
            float peak = 0f;
            float sign = 1f;
            for (int j = start; j < end && j < samples.length; j++) {
                if (Math.abs(samples[j]) > peak) {
                    peak = Math.abs(samples[j]);
                    sign = Math.signum(samples[j]);
                }
            }
            points[i] = peak * sign;
        }
        return points;
    }
    static volatile String status = "Ready";

    private static native long open(String models, float[] target, int outputRate);
    private static native float[] convert(long engine, float[] input, int steps, boolean voice,
            boolean pre, boolean post, float preStrength, float postStrength, float pitch);
    private static native void close(long engine);
    private static native void setOutputRate(long engine, int rate);

    // One engine per process. Preloading never opens AudioRecord or activates routing.
    private static final Object engineLock = new Object();
    private static long cachedEngine;
    private static int cachedRate;
    private static String cachedVoice, activeVoice;
    private static boolean engineInUse;
    private static boolean engineLoading;
    static volatile String engineStatus = "Chargement de VoxCore…";

    static void preload(android.content.Context context) {
        synchronized (engineLock) {
            if (cachedEngine != 0 || engineLoading || engineInUse) return;
            engineLoading = true;
        }
        new Thread(() -> {
            long loaded = 0;
            int rate = context.getSharedPreferences(PREFERENCES, MODE_PRIVATE)
                    .getInt("outputRateHz", context.getSharedPreferences(PREFERENCES, MODE_PRIVATE)
                            .getInt("outputRateKhz", 48) * 1000);
            try {
                String voice = context.getSharedPreferences(PREFERENCES, MODE_PRIVATE).getString("selectedVoiceId", "skye");
                PublicAssets.prepare(context, voice);
                float[] target = readTargetFile(context.getFilesDir(), voice);
                System.loadLibrary("voracle_jni");
                loaded = open(new File(context.getFilesDir(), "models_int8").getAbsolutePath(), target, rate);
                if (loaded == 0) throw new IOException("VoxCore initialization returned null");
                synchronized (engineLock) {
                    if (cachedEngine == 0 && !engineInUse) {
                        cachedEngine = loaded;
                        cachedRate = rate;
                        cachedVoice = voice;
                        loaded = 0;
                    }
                }
                engineStatus = "VoxCore prêt · Micro désactivé";
            } catch (Exception | LinkageError error) {
                engineStatus = "VoxCore : " + error.getClass().getSimpleName();
                Log.w("Voracle", "Background model preload failed", error);
            } finally {
                if (loaded != 0) close(loaded);
                synchronized (engineLock) {
                    engineLoading = false;
                    engineLock.notifyAll();
                }
            }
        }, "voracle-preload").start();
    }

    private static long acquireEngine(android.content.Context context, int rate) throws IOException {
        File files = context.getFilesDir();
        String voice = context.getSharedPreferences(PREFERENCES, MODE_PRIVATE).getString("selectedVoiceId", "skye");
        long previous = 0;
        synchronized (engineLock) {
            while (engineLoading || engineInUse) {
                try { engineLock.wait(); }
                catch (InterruptedException interrupted) {
                    Thread.currentThread().interrupt();
                    throw new IOException("Interrupted while waiting for VoxCore", interrupted);
                }
            }
            engineInUse = true;
            activeVoice = voice;
            if (cachedEngine != 0 && cachedRate == rate && voice.equals(cachedVoice)) {
                long engine = cachedEngine;
                cachedEngine = 0;
                return engine;
            }
            previous = cachedEngine;
            cachedEngine = 0;
        }
        try {
            if (previous != 0) close(previous);
            System.loadLibrary("voracle_jni");
            PublicAssets.prepare(context, voice);
            return open(new File(files, "models_int8").getAbsolutePath(), readTargetFile(files, voice), rate);
        } catch (IOException | RuntimeException | LinkageError error) {
            synchronized (engineLock) { engineInUse = false; engineLock.notifyAll(); }
            throw error;
        }
    }

    private static void releaseEngine(long engine, int rate) {
        synchronized (engineLock) {
            if (engine != 0) {
                if (cachedEngine != 0) close(cachedEngine);
                cachedEngine = engine;
                cachedRate = rate;
                cachedVoice = activeVoice;
            }
            engineInUse = false;
            engineLock.notifyAll();
        }
    }


    @Override public IBinder onBind(Intent intent) {
        return null;
    }

    @Override public int onStartCommand(Intent intent, int flags, int id) {
        if (intent != null && STOP.equals(intent.getAction())) {
            if (worker == null) stopSelf();
            else {
                status = "Stopping…";
                running = false;
            }
            return START_NOT_STICKY;
        }
        if (worker != null) return START_NOT_STICKY;
        // A foreground service must call startForeground even when the route is not ready.
        // Validate the Samsung recording only after the notification is established.

        NotificationManager notifications = getSystemService(NotificationManager.class);
        NotificationChannel quiet = new NotificationChannel(
                CHANNEL, "Silent voice conversion", NotificationManager.IMPORTANCE_MIN);
        quiet.setSound(null, null);
        quiet.enableVibration(false);
        quiet.setShowBadge(false);
        notifications.createNotificationChannel(quiet);
        int pendingFlags = PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT;
        PendingIntent open = PendingIntent.getActivity(this, 1,
                new Intent(this, MainActivity.class), pendingFlags);
        PendingIntent stop = PendingIntent.getService(this, 2,
                new Intent(this, ConversionService.class).setAction(STOP), pendingFlags);
        Notification notification = new Notification.Builder(this, CHANNEL)
                .setSmallIcon(R.drawable.voracle_notification)
                .setContentTitle("Voracle is using the microphone")
                .setContentText("VoxCore · Local voice conversion")
                .setContentIntent(open)
                .addAction(new Notification.Action.Builder(null, "Stop", stop).build())
                .setOngoing(true)
                .build();
        try {
            startForeground(1, notification);
        } catch (SecurityException unavailable) {
            VirtualMicControls.finish(this, "Android blocked microphone access", false);
            status = "Android blocked microphone access";
            stopSelf();
            return START_NOT_STICKY;
        }
        if (intent != null && START_VIRTUAL.equals(intent.getAction()) &&
                !VirtualMicControls.claimStart(this)) {
            stopForeground(STOP_FOREGROUND_REMOVE);
            stopSelf();
            return START_NOT_STICKY;
        }
        running = true;
        active = true;
        status = "Loading VoxCore…";
        worker = new Thread(this::stream, "voracle-audio");
        worker.start();
        return START_NOT_STICKY;
    }

    @Override public void onDestroy() {
        running = false;
        super.onDestroy();
    }

    private static float[] readTargetFile(File files, String voice) throws IOException {
        float[] target = new float[256];
        try (DataInputStream input = new DataInputStream(
                new FileInputStream(new File(files, "voices/"+voice+".f32")))) {
            for (int i = 0; i < target.length; i++) {
                target[i] = Float.intBitsToFloat(Integer.reverseBytes(input.readInt()));
                if (!Float.isFinite(target[i])) throw new IOException("Invalid VoxCore embedding");
            }
            if (input.read() != -1) throw new IOException("Invalid VoxCore embedding size");
        }
        return target;
    }

    private AudioTrack createPlaybackTrack(int rate, int bufferMs) throws IOException {
        int minimum = AudioTrack.getMinBufferSize(rate,
                AudioFormat.CHANNEL_OUT_MONO, AudioFormat.ENCODING_PCM_FLOAT);
        if (minimum <= 0) throw new IOException("Unsupported playback sample rate " + rate);
        AudioTrack track = new AudioTrack.Builder()
                .setAudioAttributes(new AudioAttributes.Builder()
                        .setUsage(AudioAttributes.USAGE_MEDIA)
                        .setContentType(AudioAttributes.CONTENT_TYPE_SPEECH).build())
                .setAudioFormat(new AudioFormat.Builder().setSampleRate(rate)
                        .setChannelMask(AudioFormat.CHANNEL_OUT_MONO)
                        .setEncoding(AudioFormat.ENCODING_PCM_FLOAT).build())
                .setBufferSizeInBytes(Math.max(minimum, rate * Float.BYTES * 400 / 1000))
                .build();
        if (track.getState() != AudioTrack.STATE_INITIALIZED) {
            track.release();
            throw new IOException("AudioTrack initialization failed at " + rate + " Hz");
        }
        if (Build.VERSION.SDK_INT >= 31)
            track.setStartThresholdInFrames(Math.min(track.getBufferSizeInFrames(),
                    rate * bufferMs / 1000));
        return track;
    }

    private void stream() {
        AudioRecord mic = null;
        DataInputStream privilegedMic = null;
        AudioTrack speaker = null;
        long engine = 0;
        int engineRate = 48000;
        RouteProbeOutput routeProbe = null;
        String result = "Stopped";
        PowerManager.WakeLock wakeLock = getSystemService(PowerManager.class)
                .newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "Voracle:Conversion");
        try {
            wakeLock.acquire();
            SharedPreferences settings = getSharedPreferences(PREFERENCES, MODE_PRIVATE);
            boolean virtual = VirtualMicControls.active();
            int outputRate = settings.getInt("outputRateHz", settings.getInt("outputRateKhz", 48) * 1000);
            if (BuildConfig.DEBUG) routeProbe = RouteProbeOutput.open(getFilesDir(), outputRate);
            engineRate = outputRate;
            engine = acquireEngine(this, outputRate);
            if (engine == 0) throw new IOException("VoxCore initialization failed");
            if (!running) return;

            int micBuffer = AudioRecord.getMinBufferSize(RATE,
                    AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT);
            if (micBuffer <= 0) throw new IOException("Unsupported microphone format");

            AudioRecord.Builder recorder = new AudioRecord.Builder()
                    .setAudioSource(MediaRecorder.AudioSource.VOICE_RECOGNITION)
                    .setAudioFormat(new AudioFormat.Builder().setSampleRate(RATE)
                            .setChannelMask(AudioFormat.CHANNEL_IN_MONO)
                            .setEncoding(AudioFormat.ENCODING_PCM_16BIT).build())
                    .setBufferSizeInBytes(Math.max(micBuffer, BLOCK * Short.BYTES * 8));
            if (virtual) {
                if (!VoracleAccessibilityService.available())
                    throw new IOException("Enable Voracle accessibility service first");
            } else {
                mic = recorder.build();
                int deviceId = settings.getInt("inputDeviceId", -1);
                if (deviceId != -1) {
                    android.media.AudioManager audio = getSystemService(android.media.AudioManager.class);
                    for (android.media.AudioDeviceInfo device : audio.getDevices(android.media.AudioManager.GET_DEVICES_INPUTS))
                        if (device.getId() == deviceId) mic.setPreferredDevice(device);
                }
            }
            speaker = createPlaybackTrack(outputRate, settings.getInt("buffer", 350));
            if ((mic != null && mic.getState() != AudioRecord.STATE_INITIALIZED) ||
                    speaker.getState() != AudioTrack.STATE_INITIALIZED)
                throw new IOException("Audio initialization failed");

            long started = System.nanoTime();
            Log.i("Voracle", "Playback configured at " + speaker.getSampleRate() + " Hz");
            if (mic != null) mic.startRecording();
            if (mic != null && mic.getRecordingState() != AudioRecord.RECORDSTATE_RECORDING)
                throw new IOException("Microphone did not start");
            long inferenceNanos = 0;
            int packets = 0;
            float inputPeak = 0;
            boolean firstOutput = true;
            if (running) status = "VoxCore · Converting on device";
            int volume = -1;
            int lastPitch = Integer.MIN_VALUE;
            short[] pcm = new short[BLOCK];
            float[] block = new float[BLOCK];
            int filled = 0;
            byte[] privilegedBytes = new byte[BLOCK * 2];
            while (running) {
                int requestedRate = settings.getInt("outputRateHz",
                        settings.getInt("outputRateKhz", 48) * 1000);
                if (requestedRate != outputRate) {
                    // Keep the microphone, injection route and VoxCore session running.
                    // Prepare playback before switching the native resampler.
                    try {
                        AudioTrack replacement = createPlaybackTrack(requestedRate,
                                settings.getInt("buffer", 350));
                        try {
                            setOutputRate(engine, requestedRate);
                        } catch (Exception | LinkageError failure) {
                            replacement.release();
                            throw failure;
                        }
                        speaker.pause();
                        speaker.flush();
                        speaker.release();
                        speaker = replacement;
                        outputRate = requestedRate;
                        engineRate = requestedRate;
                        volume = -1;
                        firstOutput = true;
                        if (routeProbe != null) { routeProbe.close(); routeProbe = null; }
                        Log.i("Voracle", "Live output rate changed to " + outputRate + " Hz");
                    } catch (Exception | LinkageError failure) {
                        Log.w("Voracle", "Live rate change rejected; keeping " + outputRate + " Hz", failure);
                        settings.edit().putInt("outputRateHz", outputRate).apply();
                    }
                }
                int read;
                if (virtual) {
                    short[] a11yBlock = VoracleAccessibilityService.nextBlock();
                    System.arraycopy(a11yBlock, 0, pcm, 0, BLOCK);
                    read = BLOCK;
                } else if (privilegedMic != null) {
                    privilegedMic.readFully(privilegedBytes);
                    for (int i = 0; i < BLOCK; i++)
                        pcm[i] = (short) ((privilegedBytes[i * 2] & 255) |
                                (privilegedBytes[i * 2 + 1] << 8));
                    read = BLOCK;
                } else read = mic.read(pcm, filled, BLOCK - filled);
                if (read < 0) throw new IOException("Microphone error " + read);
                filled += read;
                if (filled < BLOCK) continue;
                filled = 0;
                for (int i = 0; i < BLOCK; i++) {
                    block[i] = pcm[i] / 32768f;
                    if (virtual) inputPeak = Math.max(inputPeak, Math.abs(block[i]));
                }
                // Software input gain applies to both local and virtual capture.
                float inputGain = settings.getInt("inputGain", 100) / 100f;
                if (inputGain != 1f) {
                    for (int i = 0; i < BLOCK; i++)
                        block[i] = Math.max(-1f, Math.min(1f, block[i] * inputGain));
                }
                float inPeak = 0f;
                for (float sample : block) inPeak = Math.max(inPeak, Math.abs(sample));
                inputLevel = inputLevel * 0.65f + inPeak * 0.35f;
                inputWave = waveform(block);
                long inferenceStart = System.nanoTime();
                boolean monitor = virtual && VirtualMicControls.active()
                        && settings.getBoolean("monitor", false);
                // Converted PCM already receives the shared output gain below.
                // Keep monitor at unity to avoid applying output volume twice.
                int newVolume = monitor ? 100 : 0;
                int pitch = settings.getInt("pitch", 0);
                if (pitch != lastPitch) {
                    Log.i("Voracle", "Pitch shift " + pitch + " st");
                    lastPitch = pitch;
                }
                if (volume != newVolume) {
                    volume = newVolume;
                    speaker.setVolume(volume / 100f);
                    Log.i("Voracle", "Monitor gain " + volume + "%");
                }
                float[] output = convert(engine, block, settings.getInt("steps", 2),
                        virtual || settings.getBoolean("voice", true), settings.getBoolean("pre", false),
                        settings.getBoolean("post", true), settings.getInt("preStrength", 100) / 100f,
                        settings.getInt("postStrength", 70) / 100f, pitch);
                inferenceNanos += System.nanoTime() - inferenceStart;
                packets++;
                if (firstOutput && output.length != 0) {
                    firstOutput = false;
                    speaker.play();
                    Log.i("Voracle", "First converted PCM after " +
                            (System.nanoTime() - started) / 1_000_000 + " ms");
                }
                if (packets % 50 == 0) {
                    Log.i("Voracle", "Inference RTF " + inferenceNanos / 1_000_000_000.0 +
                            ", playback underruns " + speaker.getUnderrunCount());
                    if (virtual && Build.VERSION.SDK_INT >= 29) {
                        var recording = mic == null ? null : mic.getActiveRecordingConfiguration();
                        boolean silenced = recording != null && recording.isClientSilenced();
                        Log.i("Voracle", "Virtual mic input peak " + inputPeak + ", silenced " + silenced);
                        main.post(() -> VirtualMicControls.updateCapture(this, silenced));
                        inputPeak = 0;
                    }
                    inferenceNanos = 0;
                }
                // Output gain applies to the actual converted PCM, including virtual mic.
                float outputGain = settings.getInt("volume", 80) / 100f;
                if (outputGain != 1f) {
                    for (int i = 0; i < output.length; i++) {
                        float sample = output[i] * outputGain;
                        output[i] = Math.max(-1f, Math.min(1f, sample));
                    }
                }
                float outPeak = 0f;
                for (float sample : output) outPeak = Math.max(outPeak, Math.abs(sample));
                outputLevel = outputLevel * 0.65f + outPeak * 0.35f;
                if (output.length > 0) outputWave = waveform(output);
                if (packets % 50 == 0)
                    Log.i("VoracleWave", "in=" + inPeak + " out=" + outPeak +
                            " outputSamples=" + output.length);
                if (routeProbe != null) routeProbe.send(output);
                if (virtual) VirtualMicControls.send(output, outputRate);
                // Monitoring must never block the microphone-injection pipeline.
                // The virtual microphone is the primary output in virtual mode.
                if (!virtual) {
                    for (int at = 0; running && at < output.length;) {
                        int written = speaker.write(output, at, output.length - at, AudioTrack.WRITE_BLOCKING);
                        if (written <= 0) throw new IOException("Playback error " + written);
                        at += written;
                    }
                } else if (monitor) {
                    int written = speaker.write(output, 0, output.length, AudioTrack.WRITE_NON_BLOCKING);
                    if (written < 0) Log.w("Voracle", "Monitor playback error " + written);
                }
            }
        } catch (Exception | LinkageError error) {
            result = error.getMessage() == null ? error.getClass().getSimpleName() : error.getMessage();
            Log.w("Voracle", "Conversion stopped: " + result);
        } finally {
            if (routeProbe != null) routeProbe.close();
            if (mic != null) mic.release();
            if (privilegedMic != null) try { privilegedMic.close(); } catch (IOException ignored) {}
            if (speaker != null) speaker.release();
            if (engine != 0) releaseEngine(engine, engineRate);
            if (wakeLock.isHeld()) wakeLock.release();
            String message = result;
            main.post(() -> {
                worker = null;
                running = false;
                active = false;
                inputLevel = outputLevel = 0f;
                inputWave = new float[128];
                outputWave = new float[128];
                status = message;
                if (VirtualMicControls.active()) VirtualMicControls.finish(this, message, false);
                stopForeground(STOP_FOREGROUND_REMOVE);
                VirtualMicControls.show(this, null);
                stopSelf();
            });
        }
    }
}
