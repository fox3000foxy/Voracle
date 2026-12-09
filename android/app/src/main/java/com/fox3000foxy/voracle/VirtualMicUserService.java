package com.fox3000foxy.voracle;

import android.content.AttributionSource;
import android.content.Context;
import android.content.ContextWrapper;
import android.media.AudioAttributes;
import android.media.AudioFormat;
import android.media.AudioDeviceInfo;
import android.media.AudioManager;
import android.media.AudioTrack;
import android.media.AudioRecord;
import android.media.MediaRecorder;
import android.media.AudioRecordingConfiguration;
import android.os.ParcelFileDescriptor;
import android.util.Log;

import java.io.DataInputStream;
import java.io.IOException;
import java.lang.reflect.Method;
import java.util.concurrent.ArrayBlockingQueue;

public final class VirtualMicUserService extends IVirtualMicRoute.Stub {
    private final Context app;
    private ParcelFileDescriptor source;
    private volatile boolean running;
    private AudioManager manager;
    private int targetUid;
    private String routeAddress;

    public VirtualMicUserService(Context app) {
        this.app = app;
    }

    @Override public synchronized void arm(int uid, ParcelFileDescriptor input) {
        if (running) throw new IllegalStateException("Virtual microphone already armed");
        try {
            Context shell = app.createPackageContext("com.android.shell", 0);
            int shellUid = shell.getApplicationInfo().uid;
            if (shellUid != android.os.Process.myUid()) throw new IllegalStateException("Expected shell UID");
            Context context = new ContextWrapper(shell) {
                @Override public String getOpPackageName() {
                    return shell.getPackageName();
                }
                @Override public AttributionSource getAttributionSource() {
                    return new AttributionSource.Builder(shellUid).setPackageName(shell.getPackageName()).build();
                }
            };

            AudioManager manager = context.getSystemService(AudioManager.class);
            start(uid, input, context, manager);
            this.manager = manager;
            targetUid = uid;
        } catch (Exception failure) {
            close(input);
            Throwable root = failure;
            while (root.getCause() != null) root = root.getCause();
            Log.e("VoracleRoute", "Failed to arm global route", failure);
            throw new IllegalStateException(root.getClass().getSimpleName() + ": " + root.getMessage());
        }
    }

    @Override public synchronized boolean isTargetRecording() {
        if (!running || manager == null) return false;
        try {
            Method clientUid = AudioRecordingConfiguration.class.getMethod("getClientUid");
            for (AudioRecordingConfiguration config : manager.getActiveRecordingConfigurations()) {
                if ((Integer) clientUid.invoke(config) != targetUid) continue;
                AudioDeviceInfo device = config.getAudioDevice();
                if (device != null && device.getType() == AudioDeviceInfo.TYPE_REMOTE_SUBMIX &&
                        routeAddress.equals(device.getAddress())) {
                    Log.i("VoracleRoute", "Audio Recorder on virtual input; silenced " + config.isClientSilenced());
                    return true;
                }
            }
            Log.i("VoracleRoute", "Target UID " + targetUid + " not on virtual input " + routeAddress);
            for (AudioRecordingConfiguration config : manager.getActiveRecordingConfigurations()) {
                AudioDeviceInfo device = config.getAudioDevice();
                Log.i("VoracleRoute", "Recording UID=" + clientUid.invoke(config) +
                        " source=" + config.getClientAudioSource() +
                        " silenced=" + config.isClientSilenced() +
                        " device=" + (device == null ? "none" : device.getType() + ":" + device.getAddress()));
            }
            return false;
        } catch (Exception failure) {
            throw new IllegalStateException(failure.toString());
        }
    }

    @Override public ParcelFileDescriptor openPhysicalMicrophone() {
        if (!running) throw new IllegalStateException("Arm virtual microphone first");
        try {
            Context shell = app.createPackageContext("com.android.shell", 0);
            int uid = android.os.Process.myUid();
            Context context = new ContextWrapper(shell) {
                @Override public String getOpPackageName() { return "com.android.shell"; }
                @Override public AttributionSource getAttributionSource() {
                    return new AttributionSource.Builder(uid).setPackageName("com.android.shell").build();
                }
            };
            ParcelFileDescriptor[] pipe = ParcelFileDescriptor.createPipe();
            Thread capture = new Thread(() -> {
                AudioRecord mic = null;
                try (ParcelFileDescriptor.AutoCloseOutputStream out =
                        new ParcelFileDescriptor.AutoCloseOutputStream(pipe[1])) {
                    mic = new AudioRecord.Builder().setContext(context)
                            .setAudioSource(MediaRecorder.AudioSource.MIC)
                            .setPrivacySensitive(false)
                            .setAudioFormat(new AudioFormat.Builder().setSampleRate(48000)
                                    .setChannelMask(AudioFormat.CHANNEL_IN_MONO)
                                    .setEncoding(AudioFormat.ENCODING_PCM_16BIT).build())
                            .setBufferSizeInBytes(19200).build();
                    if (mic.getState() != AudioRecord.STATE_INITIALIZED)
                        throw new IOException("Shell mic initialization failed");
                    Log.i("VoracleRoute", "Capture source=MIC privacySensitive=false");
                    mic.startRecording();
                    if (mic.getRecordingState() != AudioRecord.RECORDSTATE_RECORDING)
                        throw new IOException("Shell mic start failed");
                    byte[] pcm = new byte[1920];
                    short[] samples = new short[960];
                    int blocks = 0;
                    while (running && !Thread.currentThread().isInterrupted()) {
                        int n = mic.read(samples, 0, samples.length, AudioRecord.READ_BLOCKING);
                        if (n <= 0) throw new IOException("Shell mic read: " + n);
                        for (int i = 0; i < n; i++) {
                            pcm[i * 2] = (byte) samples[i];
                            pcm[i * 2 + 1] = (byte) (samples[i] >> 8);
                        }
                        out.write(pcm, 0, n * 2);
                        if (++blocks % 100 == 0) {
                            var config = mic.getActiveRecordingConfiguration();
                            Log.i("VoracleRoute", "Shell capture blocks=" + blocks +
                                    " silenced=" + (config != null && config.isClientSilenced()));
                        }
                    }
                } catch (Exception error) {
                    Log.e("VoracleRoute", "Shell microphone ended", error);
                } finally {
                    if (mic != null) mic.release();
                }
            }, "voracle-shell-microphone");
            capture.start();
            return pipe[0];
        } catch (Exception error) {
            throw new IllegalStateException("Shell microphone: " + error, error);
        }
    }

    private void start(int uid, ParcelFileDescriptor input, Context context, AudioManager manager)
            throws Exception {
        Class<?> rule = Class.forName("android.media.audiopolicy.AudioMixingRule");
        Class<?> ruleBuilder = Class.forName(rule.getName() + "$Builder");
        Object rules = ruleBuilder.getConstructor().newInstance();
        ruleBuilder.getMethod("setTargetMixRole", int.class).invoke(rules,
                rule.getField("MIX_ROLE_INJECTOR").getInt(null));
        // Match microphone capture presets across apps rather than a single UID.
        int captureRule = rule.getField("RULE_MATCH_ATTRIBUTE_CAPTURE_PRESET").getInt(null);
        for (int preset : new int[] { MediaRecorder.AudioSource.MIC,
                MediaRecorder.AudioSource.CAMCORDER, MediaRecorder.AudioSource.VOICE_RECOGNITION,
                MediaRecorder.AudioSource.VOICE_COMMUNICATION,
                MediaRecorder.AudioSource.UNPROCESSED }) {
            AudioAttributes.Builder captureBuilder = new AudioAttributes.Builder();
            AudioAttributes.Builder.class.getMethod("setInternalCapturePreset", int.class)
                    .invoke(captureBuilder, preset);
            AudioAttributes captureAttributes = captureBuilder.build();
            ruleBuilder.getMethod("addMixRule", int.class, Object.class).invoke(rules,
                    captureRule, captureAttributes);
        }
        // Exclude Voracle itself: its physical AudioRecord must never be routed
        // to the injected virtual microphone (feedback / silence loop).
        int ownUid = app.getPackageManager().getApplicationInfo(
                BuildConfig.APPLICATION_ID, 0).uid;
        ruleBuilder.getMethod("excludeMixRule", int.class, Object.class).invoke(rules,
                rule.getField("RULE_MATCH_UID").getInt(null), ownUid);
        Object builtRules = ruleBuilder.getMethod("build").invoke(rules);

        Class<?> mix = Class.forName("android.media.audiopolicy.AudioMix");
        Class<?> mixBuilder = Class.forName(mix.getName() + "$Builder");
        Object mixes = mixBuilder.getConstructor(rule).newInstance(builtRules);
        mixBuilder.getMethod("setRouteFlags", int.class).invoke(mixes,
                mix.getField("ROUTE_FLAG_LOOP_BACK").getInt(null));
        AudioFormat format = new AudioFormat.Builder().setSampleRate(48000)
                .setChannelMask(AudioFormat.CHANNEL_OUT_STEREO)
                .setEncoding(AudioFormat.ENCODING_PCM_16BIT).build();
        mixBuilder.getMethod("setFormat", AudioFormat.class).invoke(mixes, format);
        Object builtMix = mixBuilder.getMethod("build").invoke(mixes);

        Class<?> policy = Class.forName("android.media.audiopolicy.AudioPolicy");
        Class<?> policyBuilder = Class.forName(policy.getName() + "$Builder");
        Object policies = policyBuilder.getConstructor(Context.class).newInstance(context);
        policyBuilder.getMethod("addMix", mix).invoke(policies, builtMix);
        Object builtPolicy = policyBuilder.getMethod("build").invoke(policies);
        Method unregister = AudioManager.class.getMethod("unregisterAudioPolicyAsync", policy);
        int result = (Integer) AudioManager.class.getMethod("registerAudioPolicy", policy)
                .invoke(manager, builtPolicy);
        if (result != 0) throw new IllegalStateException("registerAudioPolicy: " + result);


        AudioTrack track = null;
        try {
            Method registration = mix.getDeclaredMethod("getRegistration");
            registration.setAccessible(true);
            routeAddress = (String) registration.invoke(builtMix);
            AudioAttributes.Builder attrs = new AudioAttributes.Builder().setUsage(
                    AudioAttributes.class.getField("USAGE_VIRTUAL_SOURCE").getInt(null));
            AudioAttributes.Builder.class.getMethod("addTag", String.class).invoke(attrs, "addr=" + routeAddress);
            AudioTrack.Builder output = new AudioTrack.Builder()
                    .setAudioFormat(format)
                    .setAudioAttributes(attrs.build())
                    .setBufferSizeInBytes(48000 * 4 / 10);
            AudioTrack.Builder.class.getMethod("setContext", Context.class).invoke(output, context);
            track = output.build();
            if (track == null || track.getState() != AudioTrack.STATE_INITIALIZED)
                throw new IllegalStateException("Virtual track not initialized");

            track.play();
            Log.i("VoracleRoute", "Virtual injector started uid=" + uid +
                    " address=" + routeAddress + " trackState=" + track.getPlayState());
            source = input;
            running = true;
            AudioTrack sink = track;
            new Thread(() -> write(sink, input, manager, unregister, builtPolicy), "virtual-mic").start();
        } catch (Exception error) {
            if (track != null) track.release();
            unregister.invoke(manager, builtPolicy);
            throw error;
        }
    }

    private static boolean isQuietPcm(byte[] packet) {
        for (int i = 0; i + 1 < packet.length; i += 2) {
            int value = (short) ((packet[i] & 255) | (packet[i + 1] << 8));
            if (Math.abs(value) > 160) return false;
        }
        return true;
    }

    private void write(AudioTrack track, ParcelFileDescriptor input, AudioManager manager,
                       Method unregister, Object policy) {
        // Quality-first: retain speech instead of truncating bursts.
        // 2 seconds of 20 ms PCM packets, with bounded producer backpressure.
        ArrayBlockingQueue<byte[]> audio = new ArrayBlockingQueue<>(24);
        final java.util.concurrent.atomic.AtomicLong discarded = new java.util.concurrent.atomic.AtomicLong();
        Thread reader = new Thread(() -> {
            try (DataInputStream data = new DataInputStream(new ParcelFileDescriptor.AutoCloseInputStream(input))) {
                while (running) {
                    byte[] packet = new byte[1920];
                    data.readFully(packet);
                    // Prefer dropping quiet packets without deleting voiced packets.
                    if (!audio.offer(packet)) {
                        byte[] silent = null;
                        for (byte[] pending : audio) {
                            if (isQuietPcm(pending)) { silent = pending; break; }
                        }
                        if (silent != null && audio.remove(silent)) {
                            discarded.incrementAndGet();
                            audio.offer(packet);
                        } else if (isQuietPcm(packet)) {
                            discarded.incrementAndGet();
                        } else {
                            // Hard latency bound: never allow unbounded speech backlog.
                            if (audio.poll() != null) discarded.incrementAndGet();
                            audio.offer(packet);
                        }
                    }
                }
            } catch (IOException ended) {
                running = false;
            }
        }, "virtual-mic-source");
        reader.start();
        short[] stereo = new short[1920];
        // Conversion startup includes model warm-up. Do not output silence while
        // waiting for the first converted PCM: that silence becomes a recording.
        int received = 0;
        int nonzero = 0;
        int blocks = 0;
        long missing = 0, queueHigh = 0, receivedSamples = 0;
        short previousEnd = 0;
        boolean hadPrevious = false;
        boolean playing = false;
        int fade = 0;
        int gaps = 0;
        try {
            long startup = System.nanoTime();
            long waitUntil = startup + 5_000_000_000L;
            while (running && audio.size() < 12 && System.nanoTime() < waitUntil)
                Thread.sleep(5);
            if (!running) return;
            if (audio.isEmpty()) throw new IllegalStateException("No converted PCM within 5 seconds");
            Log.i("VoracleRoute", "Injector initial prebuffer=" + audio.size() +
                    " startupWaitMs=" + (System.nanoTime() - startup) / 1_000_000);
            while (running) {
                if (!playing && audio.size() >= 12) playing = true;
                byte[] packet = playing ? audio.poll() : null;
                if (packet != null) { received++; receivedSamples += packet.length / 2; }
                else {
                    missing++;
                    if (playing) { playing = false; gaps++; }
                }
                if (audio.size() >= 20) queueHigh++;
                boolean hasSignal = false;
                for (int i = 0; i < 960; i++) {
                    short value = packet == null ? 0 :
                        (short) ((packet[2 * i] & 255) | packet[2 * i + 1] << 8);
                    stereo[2 * i] = stereo[2 * i + 1] = value;
                    hasSignal |= value != 0;
                }
                // Smooth discontinuities at PCM block boundaries (including
                // dropped or missing blocks) without attenuating every block.
                int first = stereo[0];
                if (hadPrevious && Math.abs(first - previousEnd) > 1024) {
                    final int fadeFrames = 240; // 5 ms at 48 kHz
                    for (int i = 0; i < fadeFrames; i++) {
                        float t = (i + 1f) / fadeFrames;
                        float blend = t * t * (3f - 2f * t);
                        int raw = stereo[i * 2];
                        short smooth = (short) Math.round(previousEnd * (1f - blend) + raw * blend);
                        stereo[i * 2] = stereo[i * 2 + 1] = smooth;
                    }
                }
                // Match the extension's 5 ms fade-in/fade-out on underruns.
                for (int i = 0; i < 960; i++) {
                    fade = packet != null ? Math.min(240, fade + 1) : Math.max(0, fade - 1);
                    float gain = fade / 240f;
                    short value = (short) Math.round(stereo[2 * i] * gain);
                    stereo[2 * i] = stereo[2 * i + 1] = value;
                }
                previousEnd = stereo[stereo.length - 2];
                hadPrevious = true;
                if (track.write(stereo, 0, stereo.length, AudioTrack.WRITE_BLOCKING) < 0) break;
                if (hasSignal) nonzero++;
                if (++blocks % 25 == 0 && received != 0) {
                    Log.i("VoracleRoute", "PCM consumer tNs=" + android.os.SystemClock.elapsedRealtimeNanos() + " received=" + received + " blocks=" + blocks + " nonzero=" + nonzero +
                            " nonzero, playbackHead=" + track.getPlaybackHeadPosition() +
                            " underruns=" + track.getUnderrunCount() +
                            " missingBlocks=" + missing + " receivedSamples=" + receivedSamples +
                            " queue=" + audio.size() + " queueHigh=" + queueHigh +
                            " discarded=" + discarded.get() + " gaps=" + gaps);
                }
                // Blocking AudioTrack writes provide playback pacing.
            }
        } catch (InterruptedException stopped) {
            Thread.currentThread().interrupt();
        } finally {
            running = false;
            close(input);
            track.release();
            try { unregister.invoke(manager, policy); } catch (Exception ignored) {}
        }
    }

    private static void close(ParcelFileDescriptor file) {
        if (file != null) try { file.close(); } catch (IOException ignored) {}
    }

    @Override public synchronized void destroy() {
        running = false;
        close(source);
        System.exit(0);
    }
}
