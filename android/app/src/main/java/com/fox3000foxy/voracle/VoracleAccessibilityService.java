package com.fox3000foxy.voracle;

import android.accessibilityservice.AccessibilityService;
import android.media.AudioFormat;
import android.media.AudioRecord;
import android.media.AudioManager;
import android.media.AudioDeviceInfo;
import android.media.MediaRecorder;
import android.util.Log;
import android.view.accessibility.AccessibilityEvent;
import java.util.concurrent.ArrayBlockingQueue;
import java.util.Arrays;
import java.io.DataInputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.EOFException;
import java.util.concurrent.TimeUnit;

public final class VoracleAccessibilityService extends AccessibilityService {
    private static final String TAG = "VoracleA11y";
    private static final ArrayBlockingQueue<short[]> pcmQueue = new ArrayBlockingQueue<>(8);
    private static volatile boolean connected;
    private static volatile boolean captureRequested;
    static void setCaptureEnabled(boolean enabled) {
        captureRequested = enabled;
        if (!enabled) pcmQueue.clear();
    }
    static boolean available() { return connected; }
    static short[] nextBlock(android.content.Context context) throws InterruptedException {
        short[] block = pcmQueue.poll(3, TimeUnit.SECONDS);
        if (block == null) throw new IllegalStateException(context.getString(R.string.error_a11y_timeout));
        return block;
    }
    private volatile boolean running;
    private Thread capture;
    private final Object lifecycleLock = new Object();

    @Override protected void onServiceConnected() {
        super.onServiceConnected();
        Log.i(TAG, "Accessibility service connected; uid=" + android.os.Process.myUid());
        synchronized (lifecycleLock) {
            // Samsung may deliver duplicate connection callbacks. Do not start a
            // second AudioRecord thread or replace the live capture thread.
            if (running && capture != null && capture.isAlive()) {
                connected = true;
                Log.w(TAG, "Duplicate accessibility connection ignored");
                return;
            }
            running = true;
            connected = true;
            captureRequested = false;
            pcmQueue.clear();
            capture = new Thread(this::probe, "voracle-a11y-probe");
            capture.start();
        }
    }

    private void probe() {
        AudioRecord mic = null;
        try {
            mic = new AudioRecord.Builder().setAudioSource(MediaRecorder.AudioSource.VOICE_RECOGNITION)
                .setPrivacySensitive(false)
                .setAudioFormat(new AudioFormat.Builder().setSampleRate(48000)
                    .setChannelMask(AudioFormat.CHANNEL_IN_MONO)
                    .setEncoding(AudioFormat.ENCODING_PCM_16BIT).build())
                .setBufferSizeInBytes(19200).build();
            if (mic.getState() != AudioRecord.STATE_INITIALIZED) throw new IllegalStateException("mic not initialized");
            Log.i(TAG, "Accessibility capture ready (idle until enabled)");
            int selectedDevice = Integer.MIN_VALUE;
            short[] samples = new short[960];
            int blocks = 0, nonzero = 0, peak = 0;
            while (running) {
                if (!captureRequested) {
                    if (mic.getRecordingState() == AudioRecord.RECORDSTATE_RECORDING) {
                        mic.stop();
                        pcmQueue.clear();
                        Log.i(TAG, "Microphone stopped (Voracle off)");
                    }
                    Thread.sleep(100);
                    continue;
                }
                // Debug-only, paced PCM fixture: bypasses the physical microphone.
                File fixture = new File(getFilesDir(), "debug-input-48k-s16le.pcm");
                if (BuildConfig.DEBUG && fixture.isFile()) {
                    if (mic.getRecordingState() == AudioRecord.RECORDSTATE_RECORDING) mic.stop();
                    Log.i(TAG, "Using synthetic PCM fixture " + fixture.length() + " bytes");
                    long next = System.nanoTime();
                    try (DataInputStream fixtureInput = new DataInputStream(new FileInputStream(fixture))) {
                        int syntheticBlocks = 0;
                        while (running && captureRequested && fixture.isFile()) {
                            try {
                                for (int i = 0; i < samples.length; i++)
                                    samples[i] = Short.reverseBytes(fixtureInput.readShort());
                            } catch (EOFException done) { break; }
                            short[] copy = Arrays.copyOf(samples, samples.length);
                            if (!pcmQueue.offer(copy)) { pcmQueue.poll(); pcmQueue.offer(copy); }
                            if (++syntheticBlocks % 100 == 0)
                                Log.i(TAG, "Synthetic PCM blocks=" + syntheticBlocks + " queued=" + pcmQueue.size());
                            next += 20_000_000L;
                            long remaining = next - System.nanoTime();
                            if (remaining > 0) TimeUnit.NANOSECONDS.sleep(remaining);
                        }
                    }
                    fixture.delete();
                    Log.i(TAG, "Synthetic PCM completed; fixture removed");
                    // Do not fall through to the physical microphone after a test.
                    while (running && captureRequested) Thread.sleep(100);
                    continue;
                }
                int wantedDevice = getSharedPreferences(ConversionService.PREFERENCES, MODE_PRIVATE)
                        .getInt("inputDeviceId", -1);
                if (wantedDevice != selectedDevice) {
                    AudioDeviceInfo preferred = null;
                    if (wantedDevice != -1) {
                        AudioManager audio = getSystemService(AudioManager.class);
                        for (AudioDeviceInfo device : audio.getDevices(AudioManager.GET_DEVICES_INPUTS))
                            if (device.getId() == wantedDevice) preferred = device;
                    }
                    mic.setPreferredDevice(preferred);
                    selectedDevice = wantedDevice;
                    Log.i(TAG, "Requested input device=" + wantedDevice);
                }
                if (mic.getRecordingState() != AudioRecord.RECORDSTATE_RECORDING) {
                    mic.startRecording();
                    Log.i(TAG, "Microphone started (Voracle on)");
                }
                int n = mic.read(samples, 0, samples.length, AudioRecord.READ_BLOCKING);
                if (n <= 0) { Log.e(TAG, "read=" + n); break; }
                if (n == samples.length) {
                    short[] copy = Arrays.copyOf(samples, n);
                    if (!pcmQueue.offer(copy)) { pcmQueue.poll(); pcmQueue.offer(copy); }
                }
                for (int i = 0; i < n; i++) {
                    int v = Math.abs((int)samples[i]);
                    if (v > 0) nonzero++;
                    if (v > peak) peak = v;
                }
                if (++blocks % 100 == 0) {
                    Log.i(TAG, "probe blocks=" + blocks + " nonzero=" + nonzero + " peak=" + peak);
                    nonzero = 0; peak = 0;
                }
            }
        } catch (Exception e) {
            Log.e(TAG, "Capture failed", e);
        } finally {
            if (mic != null) { try { mic.stop(); } catch (Exception ignored) {} mic.release(); }
            Log.i(TAG, "Capture ended");
        }
    }

    @Override public void onAccessibilityEvent(AccessibilityEvent event) {}
    @Override public void onInterrupt() {}
    @Override public void onDestroy() {
        synchronized (lifecycleLock) {
            connected = false;
            captureRequested = false;
            running = false;
            pcmQueue.clear();
            if (capture != null) capture.interrupt();
            // Do not block the system accessibility manager during teardown.
        }
        super.onDestroy();
    }
}
