package com.fox3000foxy.voracle

import android.app.NotificationChannel
import android.app.NotificationManager
import android.content.Context

/** Process-wide conversion status shared by the service, virtual-mic controls and UI (volatile snapshots). */
internal object ConversionState {
    @Volatile var status: String? = null
    @Volatile var statusIsError = false
    @Volatile var engineStatus: String? = null
    @Volatile var active = false
    @Volatile var inputLevel = 0f
    @Volatile var outputLevel = 0f
    @Volatile var inputWave: FloatArray = FloatArray(128)
    @Volatile var outputWave: FloatArray = FloatArray(128)
}

/** Failures treated as ordinary stop errors; anything else (e.g. ThreadDeath) must propagate. */
internal fun Throwable.isConversionFailure(): Boolean =
    this is Exception || this is LinkageError || this is OutOfMemoryError

/** The single quiet notification channel shared by the conversion service and virtual-mic notice. */
internal fun ensureQuietChannel(context: Context) {
    val channel = NotificationChannel(
        ConversionService.CHANNEL, context.getString(R.string.notification_channel_conversion),
        NotificationManager.IMPORTANCE_MIN,
    )
    channel.setSound(null, null)
    channel.enableVibration(false)
    channel.setShowBadge(false)
    context.getSystemService(NotificationManager::class.java).createNotificationChannel(channel)
}
