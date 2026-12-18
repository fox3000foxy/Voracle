package com.fox3000foxy.voracle

import android.accessibilityservice.AccessibilityService
import android.content.Context
import android.media.AudioDeviceInfo
import android.media.AudioFormat
import android.media.AudioManager
import android.media.AudioRecord
import android.media.MediaRecorder
import android.util.Log
import android.view.accessibility.AccessibilityEvent
import java.io.DataInputStream
import java.io.EOFException
import java.io.File
import java.io.FileInputStream
import java.util.concurrent.ArrayBlockingQueue
import java.util.concurrent.TimeUnit

class VoracleAccessibilityService : AccessibilityService() {
    @Volatile private var running = false
    private var capture: Thread? = null
    private val lifecycleLock = Any()

    override fun onServiceConnected() {
        super.onServiceConnected()
        Log.i(TAG, "Accessibility service connected; uid=${android.os.Process.myUid()}")
        synchronized(lifecycleLock) {
            // Samsung may duplicate callbacks: never start a second capture thread over a live one.
            val existing = capture
            if (running && existing != null && existing.isAlive) {
                connected = true; Log.w(TAG, "Duplicate accessibility connection ignored"); return
            }
            running = true; connected = true; captureRequested = false; pcmQueue.clear()
            capture = Thread({ probe() }, "voracle-a11y-probe").also { it.start() }
        }
    }

    private fun offer(copy: ShortArray) { if (!pcmQueue.offer(copy)) { pcmQueue.poll(); pcmQueue.offer(copy) } }

    private fun probe() {
        var mic: AudioRecord? = null
        try {
            mic = AudioRecord.Builder()
                .setAudioSource(MediaRecorder.AudioSource.VOICE_RECOGNITION).setPrivacySensitive(false)
                .setAudioFormat(
                    AudioFormat.Builder().setSampleRate(48000)
                        .setChannelMask(AudioFormat.CHANNEL_IN_MONO).setEncoding(AudioFormat.ENCODING_PCM_16BIT).build()
                ).setBufferSizeInBytes(19200).build()
            if (mic.state != AudioRecord.STATE_INITIALIZED) throw IllegalStateException("mic not initialized")
            Log.i(TAG, "Accessibility capture ready (idle until enabled)")
            var selectedDevice = Int.MIN_VALUE
            val samples = ShortArray(960)
            var blocks = 0; var nonzero = 0; var peak = 0
            while (running) {
                if (!captureRequested) {
                    if (mic.recordingState == AudioRecord.RECORDSTATE_RECORDING) {
                        mic.stop(); pcmQueue.clear(); Log.i(TAG, "Microphone stopped (Voracle off)")
                    }
                    Thread.sleep(100); continue
                }
                // Debug-only paced PCM fixture bypasses the physical microphone.
                val fixture = File(filesDir, "debug-input-48k-s16le.pcm")
                if (BuildConfig.DEBUG && fixture.isFile) {
                    if (mic.recordingState == AudioRecord.RECORDSTATE_RECORDING) mic.stop()
                    Log.i(TAG, "Using synthetic PCM fixture ${fixture.length()} bytes")
                    var next = System.nanoTime()
                    DataInputStream(FileInputStream(fixture)).use { fixtureInput ->
                        var syntheticBlocks = 0
                        while (running && captureRequested && fixture.isFile) {
                            try {
                                for (i in samples.indices) samples[i] = java.lang.Short.reverseBytes(fixtureInput.readShort())
                            } catch (done: EOFException) { break }
                            offer(samples.copyOf(samples.size))
                            if (++syntheticBlocks % 100 == 0) Log.i(TAG, "Synthetic PCM blocks=$syntheticBlocks queued=${pcmQueue.size}")
                            next += 20_000_000L
                            val remaining = next - System.nanoTime()
                            if (remaining > 0) TimeUnit.NANOSECONDS.sleep(remaining)
                        }
                    }
                    fixture.delete(); Log.i(TAG, "Synthetic PCM completed; fixture removed")
                    while (running && captureRequested) Thread.sleep(100) // never fall through to the physical mic
                    continue
                }
                val wantedDevice = getSharedPreferences(ConversionService.PREFERENCES, MODE_PRIVATE).getInt("inputDeviceId", -1)
                if (wantedDevice != selectedDevice) {
                    var preferred: AudioDeviceInfo? = null
                    if (wantedDevice != -1) {
                        val audio = getSystemService(AudioManager::class.java)
                        for (device in audio.getDevices(AudioManager.GET_DEVICES_INPUTS)) if (device.id == wantedDevice) preferred = device
                    }
                    mic.setPreferredDevice(preferred); selectedDevice = wantedDevice
                    Log.i(TAG, "Requested input device=$wantedDevice")
                }
                if (mic.recordingState != AudioRecord.RECORDSTATE_RECORDING) {
                    mic.startRecording(); Log.i(TAG, "Microphone started (Voracle on)")
                }
                val n = mic.read(samples, 0, samples.size, AudioRecord.READ_BLOCKING)
                if (n <= 0) { Log.e(TAG, "read=$n"); break }
                if (n == samples.size) offer(samples.copyOf(n))
                for (i in 0 until n) {
                    val v = kotlin.math.abs(samples[i].toInt())
                    if (v > 0) nonzero++
                    if (v > peak) peak = v
                }
                if (++blocks % 100 == 0) {
                    Log.i(TAG, "probe blocks=$blocks nonzero=$nonzero peak=$peak"); nonzero = 0; peak = 0
                }
            }
        } catch (error: Exception) {
            Log.e(TAG, "Capture failed", error)
        } finally {
            if (mic != null) { try { mic.stop() } catch (ignored: Exception) {}; mic.release() }
            Log.i(TAG, "Capture ended")
        }
    }

    override fun onAccessibilityEvent(event: AccessibilityEvent?) {}
    override fun onInterrupt() {}

    override fun onDestroy() {
        synchronized(lifecycleLock) {
            connected = false; captureRequested = false; running = false; pcmQueue.clear()
            capture?.interrupt() // Do not block the system accessibility manager during teardown.
        }
        super.onDestroy()
    }

    companion object {
        private const val TAG = "VoracleA11y"
        private val pcmQueue = ArrayBlockingQueue<ShortArray>(8)
        @Volatile private var connected = false
        @Volatile private var captureRequested = false

        @JvmStatic fun setCaptureEnabled(enabled: Boolean) {
            captureRequested = enabled
            if (!enabled) pcmQueue.clear()
        }

        @JvmStatic fun available(): Boolean = connected

        @JvmStatic @Throws(InterruptedException::class)
        fun nextBlock(context: Context): ShortArray =
            pcmQueue.poll(3, TimeUnit.SECONDS) ?: throw IllegalStateException(context.getString(R.string.error_a11y_timeout))
    }
}
