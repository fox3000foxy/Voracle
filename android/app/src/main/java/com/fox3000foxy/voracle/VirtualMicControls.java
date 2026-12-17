package com.fox3000foxy.voracle;

import android.Manifest;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.ServiceConnection;
import android.content.pm.PackageManager;
import android.provider.Settings;
import android.net.Uri;
import android.os.IBinder;
import android.os.ParcelFileDescriptor;

import java.io.IOException;
import java.util.concurrent.ArrayBlockingQueue;

import rikka.shizuku.Shizuku;

public final class VirtualMicControls extends BroadcastReceiver {
    static final String TARGET = "com.dimowner.audiorecorder";
    private static final String CHANNEL = "conversion_quiet_v2";
    private static final int NOTICE = 1;
    private static final int FLAGS = PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT;
    private enum State { OFF, ARMING, PREPARED, ACTIVE }
    private static volatile State state = State.OFF;
    private static ServiceConnection connection;
    private static Shizuku.UserServiceArgs arguments;
    private static volatile Output output;
    private static IVirtualMicRoute route;
    private static boolean inputMuted;
    private static int missingTargetChecks;

    // Shizuku can be alive while this app is no longer an attached client.
    // Never let its Binder exceptions escape onto Android's main thread.
    static boolean shizukuReady() {
        try {
            return Shizuku.pingBinder() &&
                    Shizuku.checkSelfPermission() == PackageManager.PERMISSION_GRANTED;
        } catch (RuntimeException disconnected) {
            android.util.Log.w("VoracleRoute", "Shizuku client detached", disconnected);
            return false;
        }
    }

    static boolean shizukuConnected() {
        try { return Shizuku.pingBinder(); }
        catch (RuntimeException disconnected) { return false; }
    }

    static boolean requestShizukuPermission(int requestCode) {
        try {
            if (!shizukuConnected()) return false;
            Shizuku.requestPermission(requestCode);
            return true;
        } catch (RuntimeException disconnected) {
            android.util.Log.w("VoracleRoute", "Shizuku permission request failed", disconnected);
            return false;
        }
    }

    @Override public void onReceive(Context context, Intent intent) {
        Context app = context.getApplicationContext();
        switch (intent.getAction()) {
            case "arm": if (state == State.OFF) arm(app); break;
            case "stop": finish(app, null, true); break;
        }
    }

    static boolean active() {
        return state == State.ACTIVE;
    }

    static boolean prepared() { return state == State.PREPARED; }
    static boolean arming() { return state == State.ARMING; }
    static boolean hasRoute() { return state != State.OFF; }

    static ParcelFileDescriptor openPhysicalMicrophone() throws Exception {
        if (state != State.ACTIVE || route == null) throw new IOException("Virtual route not active");
        return route.openPhysicalMicrophone();
    }

    static void send(float[] samples, int sampleRate) {
        Output sink = output;
        if (sink != null && samples.length > 0) sink.send(samples, sampleRate);
    }

    static void arm(Context app) {
        if (ConversionService.active) {
            ConversionService.status = app.getString(R.string.status_stop_local_first); ConversionService.statusIsError = true;
            show(app, app.getString(R.string.status_stop_session_first));
            return;
        }
        if (!VoracleAccessibilityService.available()) {
            ConversionService.status = app.getString(R.string.status_enable_a11y_first); ConversionService.statusIsError = true;
            show(app, app.getString(R.string.status_enable_a11y_first));
            openAccessibilitySettings(app);
            return;
        }
        try {
            if (!shizukuReady()) {
                ConversionService.status = app.getString(R.string.status_shizuku_unavailable); ConversionService.statusIsError = true;
                show(app, app.getString(R.string.status_open_voracle_shizuku));
                return;
            }
            int uid = -1; // Global capture-preset routing
            state = State.ARMING;
            show(app, null);
            arguments = new Shizuku.UserServiceArgs(new ComponentName(app, VirtualMicUserService.class))
                    .processNameSuffix("virtual_mic")
                    .daemon(false)
                    .version(2);
            connection = new ServiceConnection() {
                @Override public void onServiceConnected(ComponentName name, IBinder binder) {
                    if (connection != this || state != State.ARMING) return;
                    try {
                        ParcelFileDescriptor[] pipe = ParcelFileDescriptor.createPipe();
                        output = new Output(pipe[1]);
                        try (ParcelFileDescriptor input = pipe[0]) {
                            route = IVirtualMicRoute.Stub.asInterface(binder);
                            route.arm(uid, input);
                        }
                        state = State.PREPARED;
                        ConversionService.status = app.getString(R.string.status_virtual_ready); ConversionService.statusIsError = false;
                        show(app, null);
                        begin(app);
                    } catch (Exception error) {
                        finish(app, app.getString(R.string.status_could_not_arm, error.getMessage()), false);
                    }
                }

                @Override public void onServiceDisconnected(ComponentName name) {
                    if (connection == this) finish(app, app.getString(R.string.status_shizuku_disconnected_short), true);
                }
            };
            Shizuku.bindUserService(arguments, connection);
            ServiceConnection pending = connection;
            new android.os.Handler(app.getMainLooper()).postDelayed(() -> {
                if (state == State.ARMING && connection == pending)
                    finish(app, app.getString(R.string.status_shizuku_no_response), false);
            }, 10000);
        } catch (Exception error) {
            finish(app, app.getString(R.string.status_could_not_arm, error.getMessage()), false);
        }
    }

    private static void openAccessibilitySettings(Context app) {
        // Android does not expose a public deep link to one accessibility service.
        // Open the app's accessibility settings when supported, otherwise the
        // system accessibility settings. NEW_TASK is required from notifications.
        Intent settings = new Intent("android.settings.ACCESSIBILITY_DETAILS_SETTINGS")
                .setData(Uri.parse("package:" + app.getPackageName()))
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        try {
            app.startActivity(settings);
        } catch (RuntimeException unavailable) {
            try {
                app.startActivity(new Intent(Settings.ACTION_ACCESSIBILITY_SETTINGS)
                        .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
            } catch (RuntimeException ignored) {
                show(app, app.getString(R.string.status_open_settings_a11y));
            }
        }
    }

    static void begin(Context app) {
        try {
            app.startForegroundService(new Intent(app, ConversionService.class)
                    .setAction(ConversionService.START_VIRTUAL));
        } catch (RuntimeException error) {
            show(app, app.getString(R.string.status_open_voracle_start));
        }
    }

    static boolean claimStart(Context app) {
        if (state != State.PREPARED) return false;
        if (app.checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
            show(app, app.getString(R.string.status_grant_mic));
            return false;
        }
        try {
            if (route == null || !VoracleAccessibilityService.available()) {
                show(app, app.getString(R.string.status_enable_a11y_first));
                return false;
            }
            state = State.ACTIVE;
            VoracleAccessibilityService.setCaptureEnabled(true);
            inputMuted = false;
            missingTargetChecks = 0;
            show(app, null);
            return true;
        } catch (Exception error) {
            show(app, app.getString(R.string.status_recording_check_failed, error.getMessage()));
            return false;
        }
    }

    static void updateCapture(Context app, boolean muted) {
        if (state != State.ACTIVE) return;
        try {
            missingTargetChecks = route != null && route.isTargetRecording() ? 0 : missingTargetChecks + 1;
            // Keep the virtual microphone armed between target recordings.
        } catch (Exception failure) {
            finish(app, app.getString(R.string.status_shizuku_recording_check_failed), true);
            return;
        }
        if (inputMuted != muted) {
            inputMuted = muted;
            show(app, null);
        }
    }

    static void finish(Context app, String reason, boolean stopCapture) {
        boolean wasActive = state == State.ACTIVE;
        state = State.OFF;
        VoracleAccessibilityService.setCaptureEnabled(false);
        route = null;
        Output oldOutput = output;
        output = null;
        if (oldOutput != null) oldOutput.close();
        ServiceConnection oldConnection = connection;
        connection = null;
        if (oldConnection != null && shizukuConnected()) {
            try { Shizuku.unbindUserService(arguments, oldConnection, true); }
            catch (RuntimeException ignored) {}
        }
        if (wasActive && stopCapture) {
            app.startService(new Intent(app, ConversionService.class).setAction(ConversionService.STOP));
        }
        if (reason != null) { ConversionService.status = reason; ConversionService.statusIsError = true; }
        else if (!ConversionService.active) { ConversionService.status = app.getString(R.string.status_virtual_off); ConversionService.statusIsError = false; }
        show(app, reason);
    }

    static void show(Context app, String detail) {
        NotificationManager manager = app.getSystemService(NotificationManager.class);
        manager.cancel(24); // Remove legacy separate control notification on upgrade.
        if (!app.getSharedPreferences(ConversionService.PREFERENCES, Context.MODE_PRIVATE)
                .getBoolean("virtualNotice", false)) {
            manager.cancel(NOTICE);
            return;
        }
        NotificationChannel quiet = new NotificationChannel(
                CHANNEL, app.getString(R.string.notification_channel_conversion), NotificationManager.IMPORTANCE_MIN);
        quiet.setSound(null, null);
        quiet.enableVibration(false);
        quiet.setShowBadge(false);
        manager.createNotificationChannel(quiet);
        PendingIntent open = PendingIntent.getActivity(app, 24, new Intent(app, MainActivity.class), FLAGS);
        Notification.Builder notification = new Notification.Builder(app, CHANNEL)
                .setSmallIcon(R.drawable.voracle_notification)
                .setContentTitle(app.getString(R.string.virtual_mic_title))
                .setContentIntent(open)
                .setOnlyAlertOnce(true)
                .setOngoing(true);
        switch (state) {
            case OFF:
                notification.setContentText(detail == null ? app.getString(R.string.virtual_mic_off_recorder) : detail);
                notification.addAction(action(app, "arm", app.getString(R.string.action_on), 25));
                break;
            case ARMING:
                notification.setContentText(app.getString(R.string.virtual_mic_preparing));
                notification.addAction(action(app, "stop", app.getString(R.string.action_cancel), 27));
                break;
            case PREPARED:
                notification.setContentText(detail == null ? app.getString(R.string.virtual_mic_starting) : detail);
                notification.addAction(action(app, "stop", app.getString(R.string.action_off), 27));
                break;
            case ACTIVE:
                notification.setContentText(inputMuted
                        ? app.getString(R.string.virtual_mic_muted)
                        : app.getString(R.string.virtual_mic_on_recorder));
                notification.addAction(action(app, "stop", app.getString(R.string.action_off), 27));
                break;
        }
        // The foreground conversion service owns this same notification ID.
        // Updating it replaces the previous content instead of creating a second card.
        manager.notify(NOTICE, notification.build());
    }

    private static Notification.Action action(Context app, String verb, String title, int id) {
        PendingIntent press = PendingIntent.getBroadcast(app, id,
                new Intent(app, VirtualMicControls.class).setAction(verb), FLAGS);
        return new Notification.Action.Builder(null, title, press).build();
    }

    private static final class Output {
        private final ParcelFileDescriptor.AutoCloseOutputStream pipe;
        private final ArrayBlockingQueue<byte[]> queue = new ArrayBlockingQueue<>(5);
        private final Thread worker;

        Output(ParcelFileDescriptor file) {
            pipe = new ParcelFileDescriptor.AutoCloseOutputStream(file);
            worker = new Thread(() -> {
                long forwarded = 0, bytes = 0;
                try {
                    while (!Thread.currentThread().isInterrupted()) {
                        byte[] packet = queue.take();
                        pipe.write(packet);
                        bytes += packet.length;
                        if (++forwarded % 100 == 0)
                            android.util.Log.i("VoracleRoute", "PCM pipe forwarded=" + forwarded +
                                    " bytes=" + bytes + " queued=" + queue.size());
                    }
                } catch (IOException ignored) {
                } catch (InterruptedException stopped) {
                    Thread.currentThread().interrupt();
                }
            }, "voracle-virtual-pcm");
            worker.start();
        }

        private double nextOutputPosition;
        private long inputPosition;
        private float previousSample;
        private boolean hasPrevious;
        private long packets, samplesSent, queuePressure, blockedNanos, droppedPackets;

        void send(float[] samples, int sampleRate) {
            if (sampleRate <= 0) return;
            // Stateful linear resampling to the injector's fixed 48 kHz format.
            // Keep the fractional position between blocks to avoid drift.
            double step = sampleRate / 48000.0;
            byte[] pcm = new byte[(int) Math.ceil((samples.length + 2) * 48000.0 / sampleRate) * 2 + 8];
            int written = 0;
            for (float current : samples) {
                long index = inputPosition++;
                if (!hasPrevious) {
                    previousSample = current;
                    hasPrevious = true;
                }
                while (nextOutputPosition <= index) {
                    double fraction = Math.max(0.0, nextOutputPosition - (index - 1));
                    float value = (float) (previousSample + (current - previousSample) * Math.min(1.0, fraction));
                    int sample = Math.round(Math.max(-1f, Math.min(1f, value)) * 32767);
                    pcm[written++] = (byte) sample;
                    pcm[written++] = (byte) (sample >> 8);
                    nextOutputPosition += step;
                }
                previousSample = current;
            }
            if (written == 0) return;
            pcm = java.util.Arrays.copyOf(pcm, written);
            {
                // Real-time policy: do not stall the inference thread behind a full pipe.
                // Prefer fresh audio to an ever-growing latency backlog.
                if (!queue.offer(pcm)) {
                    queuePressure++;
                    if (queue.poll() != null) droppedPackets++;
                    if (!queue.offer(pcm)) droppedPackets++;
                }
                samplesSent += written / 2;
                if (++packets % 5 == 0)
                    android.util.Log.i("VoracleRoute", "PCM producer tNs=" + android.os.SystemClock.elapsedRealtimeNanos() + " packets=" + packets +
                            " samples=" + samplesSent + " queued=" + queue.size() +
                            " full=" + queuePressure + " dropped=" + droppedPackets + " blockedMs=" + blockedNanos / 1_000_000);
            }
        }

        void close() {
            worker.interrupt();
            try { pipe.close(); } catch (IOException ignored) {}
        }
    }
}
