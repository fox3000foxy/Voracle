package com.fox3000foxy.voracle

import android.app.Notification
import android.app.PendingIntent
import android.app.Service
import android.content.Intent
import android.content.SharedPreferences
import android.media.AudioAttributes
import android.media.AudioFormat
import android.media.AudioManager
import android.media.AudioRecord
import android.media.AudioTrack
import android.media.MediaRecorder
import android.os.Build
import android.os.Handler
import android.os.IBinder
import android.os.Looper
import android.os.PowerManager
import android.util.Log
import com.fox3000foxy.voracle.audio.BreathGate
import com.fox3000foxy.voracle.audio.GainSmoother
import com.fox3000foxy.voracle.engine.BeatriceAdapter
import java.io.IOException
import kotlin.math.abs
import kotlin.math.max
import kotlin.math.sign

/**
 * Foreground conversion service: owns microphone capture, Beatrice inference,
 * optional environmental treatment and playback / virtual-mic injection.
 * Shared status lives in [ConversionState]; the idle preload in [EnginePreload].
 */
class ConversionService : Service() {
    private val mainHandler = Handler(Looper.getMainLooper())
    private var worker: Thread? = null
    @Volatile private var running = false

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        if (intent != null && STOP == intent.action) {
            if (worker == null) stopSelf()
            else {
                ConversionState.status = getString(R.string.status_stopping)
                ConversionState.statusIsError = false
                running = false
            }
            return START_NOT_STICKY
        }
        if (worker != null) return START_NOT_STICKY
        // Foreground service must call startForeground even when the route is not ready.
        ensureQuietChannel(this)
        val pendingFlags = PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT
        val open = PendingIntent.getActivity(this, 1, Intent(this, MainActivity::class.java), pendingFlags)
        val stop = PendingIntent.getService(
            this, 2, Intent(this, ConversionService::class.java).setAction(STOP), pendingFlags,
        )
        val notification = Notification.Builder(this, CHANNEL)
            .setSmallIcon(R.drawable.voracle_notification)
            .setContentTitle(getString(R.string.notif_using_microphone))
            .setContentText(getString(R.string.notif_local_conversion))
            .setContentIntent(open)
            .addAction(Notification.Action.Builder(null, getString(R.string.action_stop), stop).build())
            .setOngoing(true).build()
        try {
            startForeground(1, notification)
        } catch (unavailable: SecurityException) {
            VirtualMicControls.finish(this, getString(R.string.status_blocked_mic), false)
            ConversionState.status = getString(R.string.status_blocked_mic)
            ConversionState.statusIsError = true
            stopSelf()
            return START_NOT_STICKY
        }
        if (intent != null && START_VIRTUAL == intent.action && !VirtualMicControls.claimStart(this)) {
            stopForeground(STOP_FOREGROUND_REMOVE); stopSelf(); return START_NOT_STICKY
        }
        running = true
        EnginePreload.markActive()
        ConversionState.status = getString(R.string.status_loading_beatrice)
        ConversionState.statusIsError = false
        worker = Thread({ stream() }, "voracle-audio").also { it.start() }
        return START_NOT_STICKY
    }

    override fun onDestroy() { running = false; super.onDestroy() }

    @Throws(IOException::class)
    private fun createPlaybackTrack(rate: Int, bufferMs: Int): AudioTrack {
        val minimum = AudioTrack.getMinBufferSize(rate, AudioFormat.CHANNEL_OUT_MONO, AudioFormat.ENCODING_PCM_FLOAT)
        if (minimum <= 0) throw IOException(getString(R.string.error_unsupported_playback_rate, rate))
        val track = AudioTrack.Builder()
            .setAudioAttributes(
                AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_MEDIA)
                    .setContentType(AudioAttributes.CONTENT_TYPE_SPEECH).build()
            )
            .setAudioFormat(
                AudioFormat.Builder().setSampleRate(rate)
                    .setChannelMask(AudioFormat.CHANNEL_OUT_MONO).setEncoding(AudioFormat.ENCODING_PCM_FLOAT).build()
            )
            .setBufferSizeInBytes(maxOf(minimum, rate * Float.SIZE_BYTES * 400 / 1000)).build()
        if (track.state != AudioTrack.STATE_INITIALIZED) {
            track.release(); throw IOException(getString(R.string.error_audio_track_init, rate))
        }
        if (Build.VERSION.SDK_INT >= 31) {
            track.setStartThresholdInFrames(minOf(track.bufferSizeInFrames, rate * bufferMs / 1000))
        }
        return track
    }

    /** Environmental renderer for 24/48 kHz routes only; failures disable it (logged), never the conversion. */
    private fun openEnvironment(settings: SharedPreferences, rate: Int): EnvironmentalEffects? {
        if (rate != 24000 && rate != 48000) return null
        return try {
            EnvironmentalEffects.open(this, settings.getString("environmentProfile", "off"), rate)
        } catch (failure: Throwable) {
            if (failure.isConversionFailure()) {
                Log.w("VoracleEnv", "Environment disabled: ${failure.message}", failure); null
            } else throw failure
        }
    }

    private fun stream() {
        var mic: AudioRecord? = null
        var speaker: AudioTrack? = null
        var engine: BeatriceAdapter? = null
        var routeProbe: RouteProbeOutput? = null
        var environment: EnvironmentalEffects? = null
        var breathGate: BreathGate? = null
        var outputRate = 48000
        var resultStatus = getString(R.string.status_stopped)
        val wakeLock = getSystemService(PowerManager::class.java)
            .newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "Voracle:Conversion")
        try {
            wakeLock.acquire()
            val settings = getSharedPreferences(PREFERENCES, MODE_PRIVATE)
            val virtual = VirtualMicControls.active()
            outputRate = settings.getInt("outputRateHz", settings.getInt("outputRateKhz", 48) * 1000)
            if (BuildConfig.DEBUG) routeProbe = RouteProbeOutput.open(filesDir, outputRate)
            val acquired = EnginePreload.acquire(this, outputRate).also { engine = it }
            environment = openEnvironment(settings, outputRate)
            breathGate = BreathGate(outputRate)
            val inputGainSmoother = GainSmoother()
            val outputGainSmoother = GainSmoother()
            if (!running) return

            val micBuffer = AudioRecord.getMinBufferSize(RATE, AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT)
            if (micBuffer <= 0) throw IOException(getString(R.string.error_unsupported_mic))
            val recorder = AudioRecord.Builder()
                .setAudioSource(MediaRecorder.AudioSource.VOICE_RECOGNITION)
                .setAudioFormat(
                    AudioFormat.Builder().setSampleRate(RATE)
                        .setChannelMask(AudioFormat.CHANNEL_IN_MONO).setEncoding(AudioFormat.ENCODING_PCM_16BIT).build()
                )
                .setBufferSizeInBytes(maxOf(micBuffer, BLOCK * Short.SIZE_BYTES * 8))
            if (virtual) {
                if (!VoracleAccessibilityService.available()) throw IOException(getString(R.string.status_enable_a11y_first))
            } else {
                mic = recorder.build()
                val deviceId = settings.getInt("inputDeviceId", -1)
                if (deviceId != -1) {
                    val audio = getSystemService(AudioManager::class.java)
                    audio.getDevices(AudioManager.GET_DEVICES_INPUTS)
                        .firstOrNull { it.id == deviceId }?.let { mic?.setPreferredDevice(it) }
                }
            }
            speaker = createPlaybackTrack(outputRate, settings.getInt("buffer", 350))
            if ((mic != null && mic.state != AudioRecord.STATE_INITIALIZED) ||
                speaker!!.state != AudioTrack.STATE_INITIALIZED
            ) throw IOException(getString(R.string.error_audio_init))

            val started = System.nanoTime()
            Log.i("Voracle", "Playback configured at ${speaker.sampleRate} Hz")
            mic?.startRecording()
            if (mic != null && mic.recordingState != AudioRecord.RECORDSTATE_RECORDING) {
                throw IOException(getString(R.string.error_mic_not_started))
            }
            var inferenceNanos = 0L
            var packets = 0
            var inputPeak = 0f
            var firstOutput = true
            if (running) {
                ConversionState.status = getString(R.string.status_converting)
                ConversionState.statusIsError = false
            }
            var volume = -1
            var lastPitch = Int.MIN_VALUE
            val pcm = ShortArray(BLOCK)
            val block = FloatArray(BLOCK)
            var filled = 0
            while (running) {
                val requestedRate = settings.getInt("outputRateHz", settings.getInt("outputRateKhz", 48) * 1000)
                if (requestedRate != outputRate) {
                    // Keep mic, injection route and Beatrice session; prepare playback before switching resampler.
                    try {
                        val replacement = createPlaybackTrack(requestedRate, settings.getInt("buffer", 350))
                        try {
                            acquired.setRate(requestedRate)
                        } catch (failure: Throwable) { replacement.release(); throw failure }
                        speaker!!.pause(); speaker.flush(); speaker.release()
                        speaker = replacement
                        outputRate = requestedRate
                        environment?.close(); environment = null
                        environment = openEnvironment(settings, requestedRate)
                        breathGate?.close(); breathGate = BreathGate(requestedRate)
                        volume = -1; firstOutput = true
                        routeProbe?.close(); routeProbe = null
                        Log.i("Voracle", "Live output rate changed to $outputRate Hz")
                    } catch (failure: Throwable) {
                        if (failure.isConversionFailure()) {
                            Log.w("Voracle", "Live rate change rejected; keeping $outputRate Hz", failure)
                            settings.edit().putInt("outputRateHz", outputRate).apply()
                        } else throw failure
                    }
                }
                val read: Int = if (virtual) {
                    System.arraycopy(VoracleAccessibilityService.nextBlock(this), 0, pcm, 0, BLOCK); BLOCK
                } else mic!!.read(pcm, filled, BLOCK - filled)
                if (read < 0) throw IOException(getString(R.string.error_mic_error, read))
                filled += read
                if (filled < BLOCK) continue
                filled = 0
                for (i in 0 until BLOCK) {
                    block[i] = pcm[i] / 32768f
                    if (virtual) inputPeak = max(inputPeak, abs(block[i]))
                }
                // Software input gain applies to both local and virtual capture.
                // Smoothed so slider drags cannot click (steady state unchanged).
                val inputGain = settings.getInt("inputGain", 100) / 100f
                inputGainSmoother.applyTo(block, inputGain, 0.35f)
                var inPeak = 0f
                for (sample in block) inPeak = max(inPeak, abs(sample))
                ConversionState.inputLevel = ConversionState.inputLevel * 0.65f + inPeak * 0.35f
                ConversionState.inputWave = waveform(block)
                val inferenceStart = System.nanoTime()
                val monitor = virtual && VirtualMicControls.active() && settings.getBoolean("monitor", false)
                // Monitor stays at unity: converted PCM already receives the shared output gain below.
                val newVolume = if (monitor) 100 else 0
                val pitch = settings.getInt("pitch", 0)
                if (pitch != lastPitch) { Log.i("Voracle", "Pitch shift $pitch st"); lastPitch = pitch }
                if (volume != newVolume) {
                    volume = newVolume; speaker!!.setVolume(volume / 100f); Log.i("Voracle", "Monitor gain $volume%")
                }
                val output = acquired.push(block, settings.getString("selectedVoiceId", null), pitch)
                inferenceNanos += System.nanoTime() - inferenceStart
                packets++
                if (firstOutput && output.isNotEmpty()) {
                    firstOutput = false; speaker!!.play()
                    Log.i("Voracle", "First converted PCM after ${(System.nanoTime() - started) / 1_000_000} ms")
                }
                if (packets % 50 == 0) {
                    Log.i("Voracle", "Inference RTF ${inferenceNanos / 1_000_000_000.0}, playback underruns ${speaker!!.underrunCount}")
                    if (virtual && Build.VERSION.SDK_INT >= 29) {
                        val silenced = mic?.activeRecordingConfiguration?.isClientSilenced == true
                        Log.i("Voracle", "Virtual mic input peak $inputPeak, silenced $silenced")
                        mainHandler.post { VirtualMicControls.updateCapture(this, silenced) }
                        inputPeak = 0f
                    }
                    inferenceNanos = 0
                }
                // Optional breath gate runs post-Beatrice, before the environment
                // renderer (same placement as desktop); bypass is bit-exact when off.
                breathGate?.process(
                    output,
                    settings.getBoolean("breathGate", false),
                    settings.getInt("breathAttenuation", 16).toFloat(),
                )
                // Environmental treatment runs after Beatrice, before every output route; no decode or I/O here.
                if (environment != null && output.isNotEmpty()) environment!!.process(output, settings)
                val outputGain = settings.getInt("volume", 80) / 100f
                outputGainSmoother.applyTo(output, outputGain, 0.35f)
                var outPeak = 0f
                for (sample in output) outPeak = max(outPeak, abs(sample))
                ConversionState.outputLevel = ConversionState.outputLevel * 0.65f + outPeak * 0.35f
                if (output.isNotEmpty()) ConversionState.outputWave = waveform(output)
                if (packets % 50 == 0) Log.i("VoracleWave", "in=$inPeak out=$outPeak outputSamples=${output.size}")
                routeProbe?.send(output)
                if (virtual) VirtualMicControls.send(output, outputRate)
                // Monitoring must never block the injection pipeline; the virtual mic is the primary output.
                if (!virtual) {
                    var at = 0
                    val out = speaker!!
                    while (running && at < output.size) {
                        val written = out.write(output, at, output.size - at, AudioTrack.WRITE_BLOCKING)
                        if (written <= 0) throw IOException(getString(R.string.error_playback, written))
                        at += written
                    }
                } else if (monitor) {
                    val written = speaker!!.write(output, 0, output.size, AudioTrack.WRITE_NON_BLOCKING)
                    if (written < 0) Log.w("Voracle", "Monitor playback error $written")
                }
            }
        } catch (failure: Throwable) {
            if (failure.isConversionFailure()) {
                resultStatus = failure.message ?: failure.javaClass.simpleName
                Log.w("Voracle", "Conversion stopped: $resultStatus")
            } else throw failure
        } finally {
            quietClose("Probe cleanup") { routeProbe?.close() }
            environment?.let { env ->
                try {
                    Log.i("VoracleEnv", "Ambient underruns: ${env.underflows()}")
                } catch (failure: Throwable) {
                    if (failure.isConversionFailure()) Log.w("Voracle", "Environment statistics", failure) else throw failure
                }
                quietClose("Environment cleanup") { env.close() }
            }
            quietClose("Breath gate cleanup") { breathGate?.close() }
            quietClose("Microphone cleanup") { mic?.release() }
            quietClose("Playback cleanup") { speaker?.release() }
            quietClose("Engine cleanup") { engine?.close() }
            quietClose("Wake lock cleanup") { if (wakeLock.isHeld) wakeLock.release() }
            val message = resultStatus
            mainHandler.post {
                worker = null; running = false
                EnginePreload.markStopped()
                ConversionState.inputLevel = 0f; ConversionState.outputLevel = 0f
                ConversionState.inputWave = FloatArray(WAVE_POINTS); ConversionState.outputWave = FloatArray(WAVE_POINTS)
                ConversionState.status = message
                ConversionState.statusIsError = message != getString(R.string.status_stopped)
                if (VirtualMicControls.active()) VirtualMicControls.finish(this, message, false)
                stopForeground(STOP_FOREGROUND_REMOVE)
                VirtualMicControls.show(this, null)
                stopSelf()
            }
        }
    }

    private fun quietClose(label: String, close: () -> Unit) {
        try { close() } catch (failure: Throwable) {
            if (failure.isConversionFailure()) Log.w("Voracle", label, failure) else throw failure
        }
    }

    companion object {
        const val PREFERENCES = "conversion"
        const val START_VIRTUAL = "com.fox3000foxy.voracle.START_VIRTUAL"
        const val STOP = "com.fox3000foxy.voracle.STOP"
        internal const val CHANNEL = "conversion_quiet_v2"
        private const val RATE = 48000
        private const val BLOCK = 960
        private const val WAVE_POINTS = 128

        /** Peak-picking downsample to [WAVE_POINTS] display points; pure, unit-tested. */
        internal fun waveform(samples: FloatArray): FloatArray {
            val points = FloatArray(WAVE_POINTS)
            if (samples.isEmpty()) return points
            for (i in points.indices) {
                val start = i * samples.size / points.size
                val end = maxOf(start + 1, (i + 1) * samples.size / points.size)
                var peak = 0f; var sampleSign = 1f
                for (j in start until minOf(end, samples.size)) {
                    val magnitude = abs(samples[j])
                    if (magnitude > peak) { peak = magnitude; sampleSign = samples[j].sign }
                }
                points[i] = peak * sampleSign
            }
            return points
        }
    }
}
