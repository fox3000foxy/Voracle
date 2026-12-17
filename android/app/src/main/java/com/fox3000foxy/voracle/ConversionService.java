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
    static volatile String status;
    static volatile boolean statusIsError;

    private static final Object engineLock = new Object();
    private static com.fox3000foxy.voracle.engine.BeatriceAdapter cachedEngine;
    private static boolean engineLoading;
    private static boolean discardPreload;
    static volatile String engineStatus;
    static void preload(android.content.Context context) {
        synchronized(engineLock) {
            if(active || cachedEngine != null || engineLoading) return;
            engineLoading = true;
            discardPreload = false;
        }
        new Thread(() -> {
            try {
                var prefs = context.getSharedPreferences(PREFERENCES, MODE_PRIVATE);
                var adapter = new com.fox3000foxy.voracle.engine.BeatriceAdapter(context.getApplicationContext(), prefs, prefs.getInt("outputRateHz",48000));
                boolean discard;
                synchronized(engineLock) {
                    discard = discardPreload && !active;
                    if (!discard) cachedEngine = adapter;
                }
                if (discard) adapter.close();
                else engineStatus = context.getString(R.string.status_beatrice_ready);
            } catch(Exception | LinkageError | OutOfMemoryError e) {
                engineStatus = context.getString(R.string.status_beatrice_failed, e.getClass().getSimpleName());
                Log.w("Voracle","Preload failed",e);
            } finally { synchronized(engineLock) { engineLoading=false; engineLock.notifyAll(); } }
        },"voracle-preload").start();
    }
    static void releaseIdlePreload(android.content.Context context) {
        com.fox3000foxy.voracle.engine.BeatriceAdapter idle;
        synchronized(engineLock) {
            if (active) return;
            discardPreload = true;
            idle = cachedEngine;
            cachedEngine = null;
        }
        if (idle != null) {
            try { idle.close(); } catch (Exception | LinkageError e) { Log.w("Voracle", "Idle engine cleanup", e); }
        }
        engineStatus = context.getString(R.string.status_ready);
    }
    private static com.fox3000foxy.voracle.engine.BeatriceAdapter acquireEngine(android.content.Context context,int rate) throws IOException {
        synchronized(engineLock) {
            while(engineLoading) try { engineLock.wait(); } catch(InterruptedException e) { Thread.currentThread().interrupt(); throw new IOException(e); }
            if(cachedEngine != null) {
                var result=cachedEngine;
                cachedEngine=null;
                try {
                    result.setRate(rate);
                    return result;
                } catch (RuntimeException | LinkageError | OutOfMemoryError e) {
                    try { result.close(); }
                    catch (Exception | LinkageError cleanup) { e.addSuppressed(cleanup); }
                    throw e;
                }
            }
        }
        return new com.fox3000foxy.voracle.engine.BeatriceAdapter(context,context.getSharedPreferences(PREFERENCES,MODE_PRIVATE),rate);
    }

    @Override public IBinder onBind(Intent intent) {
        return null;
    }

    @Override public int onStartCommand(Intent intent, int flags, int id) {
        if (intent != null && STOP.equals(intent.getAction())) {
            if (worker == null) stopSelf();
            else {
                status = getString(R.string.status_stopping); statusIsError = false;
                running = false;
            }
            return START_NOT_STICKY;
        }
        if (worker != null) return START_NOT_STICKY;
        // A foreground service must call startForeground even when the route is not ready.
        // Validate the Samsung recording only after the notification is established.

        NotificationManager notifications = getSystemService(NotificationManager.class);
        NotificationChannel quiet = new NotificationChannel(
                CHANNEL, getString(R.string.notification_channel_conversion), NotificationManager.IMPORTANCE_MIN);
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
                .setContentTitle(getString(R.string.notif_using_microphone))
                .setContentText(getString(R.string.notif_local_conversion))
                .setContentIntent(open)
                .addAction(new Notification.Action.Builder(null, getString(R.string.action_stop), stop).build())
                .setOngoing(true)
                .build();
        try {
            startForeground(1, notification);
        } catch (SecurityException unavailable) {
            VirtualMicControls.finish(this, getString(R.string.status_blocked_mic), false);
            status = getString(R.string.status_blocked_mic); statusIsError = true;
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
        synchronized (engineLock) { active = true; }
        status = getString(R.string.status_loading_beatrice); statusIsError = false;
        worker = new Thread(this::stream, "voracle-audio");
        worker.start();
        return START_NOT_STICKY;
    }

    @Override public void onDestroy() {
        running = false;
        super.onDestroy();
    }

    private AudioTrack createPlaybackTrack(int rate, int bufferMs) throws IOException {
        int minimum = AudioTrack.getMinBufferSize(rate,
                AudioFormat.CHANNEL_OUT_MONO, AudioFormat.ENCODING_PCM_FLOAT);
        if (minimum <= 0) throw new IOException(getString(R.string.error_unsupported_playback_rate, rate));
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
            throw new IOException(getString(R.string.error_audio_track_init, rate));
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
        com.fox3000foxy.voracle.engine.BeatriceAdapter engine = null;
        int engineRate = 48000;
        RouteProbeOutput routeProbe = null;
        EnvironmentalEffects environment = null;
        String result = getString(R.string.status_stopped);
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
            if (engine == null) throw new IOException(getString(R.string.error_beatrice_init));
            // Sound assets are opened and decoded by the separate native worker.
            // The converted voice is always produced at this session's outputRate;
            // the renderer supports the usual 48 kHz route plus 24 kHz output.
            if (outputRate == 24000 || outputRate == 48000) {
                try {
                    environment = EnvironmentalEffects.open(this,
                            settings.getString("environmentProfile", "off"), outputRate);
                } catch (Exception | LinkageError error) {
                    Log.w("VoracleEnv", "Environment disabled: " + error.getMessage(), error);
                }
            }
            if (!running) return;

            int micBuffer = AudioRecord.getMinBufferSize(RATE,
                    AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT);
            if (micBuffer <= 0) throw new IOException(getString(R.string.error_unsupported_mic));

            AudioRecord.Builder recorder = new AudioRecord.Builder()
                    .setAudioSource(MediaRecorder.AudioSource.VOICE_RECOGNITION)
                    .setAudioFormat(new AudioFormat.Builder().setSampleRate(RATE)
                            .setChannelMask(AudioFormat.CHANNEL_IN_MONO)
                            .setEncoding(AudioFormat.ENCODING_PCM_16BIT).build())
                    .setBufferSizeInBytes(Math.max(micBuffer, BLOCK * Short.BYTES * 8));
            if (virtual) {
                if (!VoracleAccessibilityService.available())
                    throw new IOException(getString(R.string.status_enable_a11y_first));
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
                throw new IOException(getString(R.string.error_audio_init));

            long started = System.nanoTime();
            Log.i("Voracle", "Playback configured at " + speaker.getSampleRate() + " Hz");
            if (mic != null) mic.startRecording();
            if (mic != null && mic.getRecordingState() != AudioRecord.RECORDSTATE_RECORDING)
                throw new IOException(getString(R.string.error_mic_not_started));
            long inferenceNanos = 0;
            int packets = 0;
            float inputPeak = 0;
            boolean firstOutput = true;
            if (running) { status = getString(R.string.status_converting); statusIsError = false; }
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
                    // Keep the microphone, injection route and Beatrice session running.
                    // Prepare playback before switching the native resampler.
                    try {
                        AudioTrack replacement = createPlaybackTrack(requestedRate,
                                settings.getInt("buffer", 350));
                        try {
                            engine.setRate(requestedRate);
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
                        if (environment != null) { environment.close(); environment = null; }
                        if (requestedRate == 24000 || requestedRate == 48000) {
                            try {
                                environment = EnvironmentalEffects.open(this,
                                        settings.getString("environmentProfile", "off"), requestedRate);
                            } catch (Exception | LinkageError error) {
                                Log.w("VoracleEnv", "Environment disabled after rate change", error);
                            }
                        }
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
                    short[] a11yBlock = VoracleAccessibilityService.nextBlock(this);
                    System.arraycopy(a11yBlock, 0, pcm, 0, BLOCK);
                    read = BLOCK;
                } else if (privilegedMic != null) {
                    privilegedMic.readFully(privilegedBytes);
                    for (int i = 0; i < BLOCK; i++)
                        pcm[i] = (short) ((privilegedBytes[i * 2] & 255) |
                                (privilegedBytes[i * 2 + 1] << 8));
                    read = BLOCK;
                } else read = mic.read(pcm, filled, BLOCK - filled);
                if (read < 0) throw new IOException(getString(R.string.error_mic_error, read));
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
                float[] output = engine.push(block, settings.getString("selectedVoiceId",null), pitch);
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
                // Experimental treatment is after Beatrice and before all output
                // routes (local monitor and virtual microphone). No Opus decode
                // or file I/O occurs in this loop.
                if (environment != null && output.length != 0)
                    environment.process(output, settings);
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
                        if (written <= 0) throw new IOException(getString(R.string.error_playback, written));
                        at += written;
                    }
                } else if (monitor) {
                    int written = speaker.write(output, 0, output.length, AudioTrack.WRITE_NON_BLOCKING);
                    if (written < 0) Log.w("Voracle", "Monitor playback error " + written);
                }
            }
        } catch (Exception | LinkageError | OutOfMemoryError error) {
            result = error.getMessage() == null ? error.getClass().getSimpleName() : error.getMessage();
            Log.w("Voracle", "Conversion stopped: " + result);
        } finally {
            if (routeProbe != null) try { routeProbe.close(); } catch (Exception | LinkageError e) { Log.w("Voracle", "Probe cleanup", e); }
            if (environment != null) {
                try { Log.i("VoracleEnv", "Ambient underruns: " + environment.underflows()); }
                catch (Exception | LinkageError e) { Log.w("Voracle", "Environment statistics", e); }
                try { environment.close(); } catch (Exception | LinkageError e) { Log.w("Voracle", "Environment cleanup", e); }
            }
            if (mic != null) try { mic.release(); } catch (Exception e) { Log.w("Voracle", "Microphone cleanup", e); }
            if (privilegedMic != null) try { privilegedMic.close(); } catch (IOException e) { Log.w("Voracle", "Virtual microphone cleanup", e); }
            if (speaker != null) try { speaker.release(); } catch (Exception e) { Log.w("Voracle", "Playback cleanup", e); }
            if (engine != null) try { engine.close(); } catch (Exception | LinkageError e) { Log.w("Voracle", "Engine cleanup", e); }
            try { if (wakeLock.isHeld()) wakeLock.release(); } catch (Exception e) { Log.w("Voracle", "Wake lock cleanup", e); }
            String message = result;
            main.post(() -> {
                worker = null;
                running = false;
                synchronized (engineLock) { active = false; }
                inputLevel = outputLevel = 0f;
                inputWave = new float[128];
                outputWave = new float[128];
                status = message; statusIsError = !message.equals(getString(R.string.status_stopped));
                if (VirtualMicControls.active()) VirtualMicControls.finish(this, message, false);
                stopForeground(STOP_FOREGROUND_REMOVE);
                VirtualMicControls.show(this, null);
                stopSelf();
            });
        }
    }
}
