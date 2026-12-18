package com.fox3000foxy.voracle

import android.Manifest
import android.app.Notification
import android.app.NotificationManager
import android.app.PendingIntent
import android.content.BroadcastReceiver
import android.content.ComponentName
import android.content.Context
import android.content.Intent
import android.content.ServiceConnection
import android.content.pm.PackageManager
import android.net.Uri
import android.os.Handler
import android.os.IBinder
import android.os.ParcelFileDescriptor
import android.provider.Settings
import android.util.Log
import rikka.shizuku.Shizuku

/**
 * Shizuku virtual-microphone route state (OFF → ARMING → PREPARED → ACTIVE), its
 * notification and the "arm"/"stop" broadcast actions. PCM pipe: [VirtualMicOutput].
 */
class VirtualMicControls : BroadcastReceiver() {

    override fun onReceive(context: Context, intent: Intent) {
        val app = context.applicationContext
        when (intent.action) {
            "arm" -> if (state == State.OFF) arm(app)
            "stop" -> finish(app, null, true)
        }
    }

    internal enum class State { OFF, ARMING, PREPARED, ACTIVE }

    companion object {
        const val TARGET = "com.dimowner.audiorecorder"
        private const val NOTICE = 1
        private const val FLAGS = PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT

        @Volatile private var state = State.OFF
        private var connection: ServiceConnection? = null
        private var arguments: Shizuku.UserServiceArgs? = null
        @Volatile private var output: VirtualMicOutput? = null
        private var route: IVirtualMicRoute? = null
        private var inputMuted = false
        private var missingTargetChecks = 0

        // Shizuku can be alive while this app is no longer an attached client; never leak Binder errors to main.
        @JvmStatic fun shizukuReady(): Boolean = try {
            Shizuku.pingBinder() && Shizuku.checkSelfPermission() == PackageManager.PERMISSION_GRANTED
        } catch (disconnected: RuntimeException) {
            Log.w("VoracleRoute", "Shizuku client detached", disconnected); false
        }

        @JvmStatic fun shizukuConnected(): Boolean = try { Shizuku.pingBinder() } catch (disconnected: RuntimeException) { false }

        @JvmStatic fun requestShizukuPermission(requestCode: Int): Boolean = try {
            if (shizukuConnected()) { Shizuku.requestPermission(requestCode); true } else false
        } catch (failed: RuntimeException) {
            Log.w("VoracleRoute", "Shizuku permission request failed", failed); false
        }

        @JvmStatic fun active(): Boolean = state == State.ACTIVE
        @JvmStatic fun prepared(): Boolean = state == State.PREPARED
        @JvmStatic fun arming(): Boolean = state == State.ARMING
        @JvmStatic fun hasRoute(): Boolean = state != State.OFF

        @JvmStatic fun send(samples: FloatArray, sampleRate: Int) {
            val sink = output
            if (sink != null && samples.isNotEmpty()) sink.send(samples, sampleRate)
        }

        @JvmStatic fun arm(app: Context) {
            if (ConversionState.active) {
                ConversionState.status = app.getString(R.string.status_stop_local_first)
                ConversionState.statusIsError = true
                show(app, app.getString(R.string.status_stop_session_first))
                return
            }
            if (!VoracleAccessibilityService.available()) {
                ConversionState.status = app.getString(R.string.status_enable_a11y_first)
                ConversionState.statusIsError = true
                show(app, app.getString(R.string.status_enable_a11y_first))
                openAccessibilitySettings(app)
                return
            }
            try {
                if (!shizukuReady()) {
                    ConversionState.status = app.getString(R.string.status_shizuku_unavailable)
                    ConversionState.statusIsError = true
                    show(app, app.getString(R.string.status_open_voracle_shizuku))
                    return
                }
                val uid = -1 // Global capture-preset routing
                state = State.ARMING
                show(app, null)
                val args = Shizuku.UserServiceArgs(ComponentName(app, VirtualMicUserService::class.java))
                    .processNameSuffix("virtual_mic").daemon(false).version(2)
                arguments = args
                val pending = object : ServiceConnection {
                    override fun onServiceConnected(name: ComponentName?, binder: IBinder?) {
                        if (connection !== this || state != State.ARMING) return
                        try {
                            val pipe = ParcelFileDescriptor.createPipe()
                            output = VirtualMicOutput(pipe[1])
                            pipe[0].use { input ->
                                val bound = IVirtualMicRoute.Stub.asInterface(binder)
                                route = bound; bound.arm(uid, input)
                            }
                            state = State.PREPARED
                            ConversionState.status = app.getString(R.string.status_virtual_ready)
                            ConversionState.statusIsError = false
                            show(app, null); begin(app)
                        } catch (error: Exception) {
                            finish(app, app.getString(R.string.status_could_not_arm, error.message), false)
                        }
                    }

                    override fun onServiceDisconnected(name: ComponentName?) {
                        if (connection === this) finish(app, app.getString(R.string.status_shizuku_disconnected_short), true)
                    }
                }
                connection = pending
                Shizuku.bindUserService(args, pending)
                Handler(app.mainLooper).postDelayed({
                    if (state == State.ARMING && connection === pending) {
                        finish(app, app.getString(R.string.status_shizuku_no_response), false)
                    }
                }, 10000)
            } catch (error: Exception) {
                finish(app, app.getString(R.string.status_could_not_arm, error.message), false)
            }
        }

        private fun openAccessibilitySettings(app: Context) {
            // No public deep link to one accessibility service; NEW_TASK is required from notifications.
            val settings = Intent("android.settings.ACCESSIBILITY_DETAILS_SETTINGS")
                .setData(Uri.parse("package:${app.packageName}")).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
            try {
                app.startActivity(settings)
            } catch (unavailable: RuntimeException) {
                try {
                    app.startActivity(Intent(Settings.ACTION_ACCESSIBILITY_SETTINGS).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
                } catch (ignored: RuntimeException) {
                    show(app, app.getString(R.string.status_open_settings_a11y))
                }
            }
        }

        @JvmStatic fun begin(app: Context) {
            try {
                app.startForegroundService(Intent(app, ConversionService::class.java).setAction(ConversionService.START_VIRTUAL))
            } catch (error: RuntimeException) {
                show(app, app.getString(R.string.status_open_voracle_start))
            }
        }

        @JvmStatic fun claimStart(app: Context): Boolean {
            if (state != State.PREPARED) return false
            if (app.checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
                show(app, app.getString(R.string.status_grant_mic)); return false
            }
            return try {
                if (route == null || !VoracleAccessibilityService.available()) {
                    show(app, app.getString(R.string.status_enable_a11y_first)); false
                } else {
                    state = State.ACTIVE
                    VoracleAccessibilityService.setCaptureEnabled(true)
                    inputMuted = false; missingTargetChecks = 0
                    show(app, null); true
                }
            } catch (error: Exception) {
                show(app, app.getString(R.string.status_recording_check_failed, error.message)); false
            }
        }

        @JvmStatic fun updateCapture(app: Context, muted: Boolean) {
            if (state != State.ACTIVE) return
            try {
                // Keep the virtual microphone armed between target recordings.
                missingTargetChecks = if (route?.isTargetRecording == true) 0 else missingTargetChecks + 1
            } catch (failure: Exception) {
                finish(app, app.getString(R.string.status_shizuku_recording_check_failed), true); return
            }
            if (inputMuted != muted) { inputMuted = muted; show(app, null) }
        }

        @JvmStatic fun finish(app: Context, reason: String?, stopCapture: Boolean) {
            val wasActive = state == State.ACTIVE
            state = State.OFF
            VoracleAccessibilityService.setCaptureEnabled(false)
            route = null
            output?.close(); output = null
            val oldConnection = connection; connection = null
            if (oldConnection != null && shizukuConnected()) {
                try { arguments?.let { Shizuku.unbindUserService(it, oldConnection, true) } } catch (ignored: RuntimeException) {}
            }
            if (wasActive && stopCapture) {
                app.startService(Intent(app, ConversionService::class.java).setAction(ConversionService.STOP))
            }
            if (reason != null) {
                ConversionState.status = reason; ConversionState.statusIsError = true
            } else if (!ConversionState.active) {
                ConversionState.status = app.getString(R.string.status_virtual_off); ConversionState.statusIsError = false
            }
            show(app, reason)
        }

        @JvmStatic fun show(app: Context, detail: String?) {
            val manager = app.getSystemService(NotificationManager::class.java)
            manager.cancel(24) // Remove legacy separate control notification on upgrade.
            if (!app.getSharedPreferences(ConversionService.PREFERENCES, Context.MODE_PRIVATE).getBoolean("virtualNotice", false)) {
                manager.cancel(NOTICE); return
            }
            ensureQuietChannel(app)
            val open = PendingIntent.getActivity(app, 24, Intent(app, MainActivity::class.java), FLAGS)
            val notification = Notification.Builder(app, ConversionService.CHANNEL)
                .setSmallIcon(R.drawable.voracle_notification)
                .setContentTitle(app.getString(R.string.virtual_mic_title))
                .setContentIntent(open).setOnlyAlertOnce(true).setOngoing(true)
            when (state) {
                State.OFF -> {
                    notification.setContentText(detail ?: app.getString(R.string.virtual_mic_off_recorder))
                    notification.addAction(action(app, "arm", app.getString(R.string.action_on), 25))
                }
                State.ARMING -> {
                    notification.setContentText(app.getString(R.string.virtual_mic_preparing))
                    notification.addAction(action(app, "stop", app.getString(R.string.action_cancel), 27))
                }
                State.PREPARED -> {
                    notification.setContentText(detail ?: app.getString(R.string.virtual_mic_starting))
                    notification.addAction(action(app, "stop", app.getString(R.string.action_off), 27))
                }
                State.ACTIVE -> {
                    notification.setContentText(
                        app.getString(if (inputMuted) R.string.virtual_mic_muted else R.string.virtual_mic_on_recorder)
                    )
                    notification.addAction(action(app, "stop", app.getString(R.string.action_off), 27))
                }
            }
            // The conversion service owns this same notification ID; updating replaces its content.
            manager.notify(NOTICE, notification.build())
        }

        private fun action(app: Context, verb: String, title: String, id: Int): Notification.Action {
            val press = PendingIntent.getBroadcast(app, id, Intent(app, VirtualMicControls::class.java).setAction(verb), FLAGS)
            return Notification.Action.Builder(null, title, press).build()
        }
    }
}
