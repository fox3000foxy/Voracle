package com.fox3000foxy.voracle

import android.content.AttributionSource
import android.content.Context
import android.content.ContextWrapper
import android.media.AudioAttributes
import android.media.AudioDeviceInfo
import android.media.AudioFormat
import android.media.AudioManager
import android.media.AudioRecord
import android.media.AudioTrack
import android.media.MediaRecorder
import android.os.ParcelFileDescriptor
import android.util.Log
import java.io.DataInputStream
import java.io.IOException
import java.lang.reflect.Method
import java.util.concurrent.ArrayBlockingQueue
import java.util.concurrent.atomic.AtomicLong
import kotlin.math.abs
import kotlin.math.min
import kotlin.math.roundToInt
import kotlin.system.exitProcess

/** Runs in the privileged Shizuku (shell) process; implements [IVirtualMicRoute]. */
class VirtualMicUserService(private val app: Context) : IVirtualMicRoute.Stub() {
    private var source: ParcelFileDescriptor? = null
    @Volatile private var running = false
    private var manager: AudioManager? = null
    private var targetUid = 0
    private var routeAddress: String? = null

    /** Shell-flavored context (op package / attribution) required by the hidden audio-policy APIs. */
    private fun shellContext(packageName: String, uid: Int): ContextWrapper {
        val shell = app.createPackageContext("com.android.shell", 0)
        return object : ContextWrapper(shell) {
            override fun getOpPackageName(): String = packageName
            override fun getAttributionSource(): AttributionSource =
                AttributionSource.Builder(uid).setPackageName(packageName).build()
        }
    }

    @Synchronized override fun arm(uid: Int, input: ParcelFileDescriptor) {
        if (running) throw IllegalStateException("Virtual microphone already armed")
        try {
            val shell = app.createPackageContext("com.android.shell", 0)
            val shellUid = shell.applicationInfo.uid
            if (shellUid != android.os.Process.myUid()) throw IllegalStateException("Expected shell UID")
            val context = shellContext(shell.packageName, shellUid)
            val audioManager = context.getSystemService(AudioManager::class.java)
            start(uid, input, context, audioManager)
            manager = audioManager; targetUid = uid
        } catch (failure: Exception) {
            closeFile(input)
            var root: Throwable = failure
            while (root.cause != null) root = root.cause!!
            Log.e(TAG, "Failed to arm global route", failure)
            throw IllegalStateException("${root.javaClass.simpleName}: ${root.message}")
        }
    }

    @Synchronized override fun isTargetRecording(): Boolean {
        val mgr = manager ?: return false
        if (!running) return false
        try {
            val clientUid = android.media.AudioRecordingConfiguration::class.java.getMethod("getClientUid")
            for (config in mgr.activeRecordingConfigurations) {
                if (clientUid.invoke(config) as Int != targetUid) continue
                val device: AudioDeviceInfo? = config.audioDevice
                if (device != null && device.type == AudioDeviceInfo.TYPE_REMOTE_SUBMIX && routeAddress == device.address) {
                    Log.i(TAG, "Audio Recorder on virtual input; silenced ${config.isClientSilenced}"); return true
                }
            }
            Log.i(TAG, "Target UID $targetUid not on virtual input $routeAddress")
            for (config in mgr.activeRecordingConfigurations) {
                val device: AudioDeviceInfo? = config.audioDevice
                Log.i(
                    TAG, "Recording UID=${clientUid.invoke(config)} source=${config.clientAudioSource}" +
                        " silenced=${config.isClientSilenced}" +
                        " device=${device?.let { "${it.type}:${it.address}" } ?: "none"}"
                )
            }
            return false
        } catch (failure: Exception) {
            throw IllegalStateException(failure.toString())
        }
    }

    override fun openPhysicalMicrophone(): ParcelFileDescriptor {
        if (!running) throw IllegalStateException("Arm virtual microphone first")
        try {
            val context = shellContext("com.android.shell", android.os.Process.myUid())
            val pipe = ParcelFileDescriptor.createPipe()
            Thread({
                var mic: AudioRecord? = null
                try {
                    ParcelFileDescriptor.AutoCloseOutputStream(pipe[1]).use { out ->
                        mic = AudioRecord.Builder().setContext(context)
                            .setAudioSource(MediaRecorder.AudioSource.MIC).setPrivacySensitive(false)
                            .setAudioFormat(
                                AudioFormat.Builder().setSampleRate(48000)
                                    .setChannelMask(AudioFormat.CHANNEL_IN_MONO).setEncoding(AudioFormat.ENCODING_PCM_16BIT).build()
                            ).setBufferSizeInBytes(19200).build()
                        if (mic!!.state != AudioRecord.STATE_INITIALIZED) throw IOException("Shell mic initialization failed")
                        Log.i(TAG, "Capture source=MIC privacySensitive=false")
                        mic!!.startRecording()
                        if (mic!!.recordingState != AudioRecord.RECORDSTATE_RECORDING) throw IOException("Shell mic start failed")
                        val pcm = ByteArray(1920); val samples = ShortArray(960); var blocks = 0
                        while (running && !Thread.currentThread().isInterrupted) {
                            val n = mic!!.read(samples, 0, samples.size, AudioRecord.READ_BLOCKING)
                            if (n <= 0) throw IOException("Shell mic read: $n")
                            for (i in 0 until n) {
                                pcm[i * 2] = samples[i].toByte()
                                pcm[i * 2 + 1] = (samples[i].toInt() shr 8).toByte()
                            }
                            out.write(pcm, 0, n * 2)
                            if (++blocks % 100 == 0) {
                                val config = mic!!.activeRecordingConfiguration
                                Log.i(TAG, "Shell capture blocks=$blocks silenced=${config != null && config.isClientSilenced}")
                            }
                        }
                    }
                } catch (error: Exception) {
                    Log.e(TAG, "Shell microphone ended", error)
                } finally { mic?.release() }
            }, "voracle-shell-microphone").start()
            return pipe[0]
        } catch (error: Exception) {
            throw IllegalStateException("Shell microphone: $error", error)
        }
    }

    @Throws(Exception::class)
    private fun start(uid: Int, input: ParcelFileDescriptor, context: Context, manager: AudioManager) {
        val rule = Class.forName("android.media.audiopolicy.AudioMixingRule")
        val ruleBuilder = Class.forName(rule.name + "\$Builder")
        val rules = ruleBuilder.getConstructor().newInstance()
        ruleBuilder.getMethod("setTargetMixRole", Int::class.javaPrimitiveType)
            .invoke(rules, rule.getField("MIX_ROLE_INJECTOR").getInt(null))
        // Match microphone capture presets across apps rather than a single UID.
        val captureRule = rule.getField("RULE_MATCH_ATTRIBUTE_CAPTURE_PRESET").getInt(null)
        for (preset in intArrayOf(
            MediaRecorder.AudioSource.MIC, MediaRecorder.AudioSource.CAMCORDER,
            MediaRecorder.AudioSource.VOICE_RECOGNITION, MediaRecorder.AudioSource.VOICE_COMMUNICATION,
            MediaRecorder.AudioSource.UNPROCESSED,
        )) {
            val captureBuilder = AudioAttributes.Builder()
            AudioAttributes.Builder::class.java.getMethod("setInternalCapturePreset", Int::class.javaPrimitiveType)
                .invoke(captureBuilder, preset)
            val captureAttributes = captureBuilder.build()
            ruleBuilder.getMethod("addMixRule", Int::class.javaPrimitiveType, Any::class.java)
                .invoke(rules, captureRule, captureAttributes)
        }
        // Exclude Voracle itself: its physical AudioRecord must never be routed to the injected mic.
        val ownUid = app.packageManager.getApplicationInfo(BuildConfig.APPLICATION_ID, 0).uid
        ruleBuilder.getMethod("excludeMixRule", Int::class.javaPrimitiveType, Any::class.java)
            .invoke(rules, rule.getField("RULE_MATCH_UID").getInt(null), ownUid)
        val builtRules = ruleBuilder.getMethod("build").invoke(rules)

        val mix = Class.forName("android.media.audiopolicy.AudioMix")
        val mixBuilder = Class.forName(mix.name + "\$Builder")
        val mixes = mixBuilder.getConstructor(rule).newInstance(builtRules)
        mixBuilder.getMethod("setRouteFlags", Int::class.javaPrimitiveType)
            .invoke(mixes, mix.getField("ROUTE_FLAG_LOOP_BACK").getInt(null))
        val format = AudioFormat.Builder().setSampleRate(48000)
            .setChannelMask(AudioFormat.CHANNEL_OUT_STEREO).setEncoding(AudioFormat.ENCODING_PCM_16BIT).build()
        mixBuilder.getMethod("setFormat", AudioFormat::class.java).invoke(mixes, format)
        val builtMix = mixBuilder.getMethod("build").invoke(mixes)

        val policy = Class.forName("android.media.audiopolicy.AudioPolicy")
        val policyBuilder = Class.forName(policy.name + "\$Builder")
        val policies = policyBuilder.getConstructor(Context::class.java).newInstance(context)
        policyBuilder.getMethod("addMix", policy).invoke(policies, builtMix)
        val builtPolicy = policyBuilder.getMethod("build").invoke(policies)
        val unregister = AudioManager::class.java.getMethod("unregisterAudioPolicyAsync", policy)
        val result = AudioManager::class.java.getMethod("registerAudioPolicy", policy).invoke(manager, builtPolicy) as Int
        if (result != 0) throw IllegalStateException("registerAudioPolicy: $result")

        var track: AudioTrack? = null
        try {
            val registration = mix.getDeclaredMethod("getRegistration"); registration.isAccessible = true
            routeAddress = registration.invoke(builtMix) as String
            val attrs = AudioAttributes.Builder().setUsage(
                AudioAttributes::class.java.getField("USAGE_VIRTUAL_SOURCE").getInt(null)
            )
            AudioAttributes.Builder::class.java.getMethod("addTag", String::class.java).invoke(attrs, "addr=$routeAddress")
            val output = AudioTrack.Builder().setAudioFormat(format)
                .setAudioAttributes(attrs.build()).setBufferSizeInBytes(48000 * 4 / 10)
            AudioTrack.Builder::class.java.getMethod("setContext", Context::class.java).invoke(output, context)
            track = output.build()
            if (track.state != AudioTrack.STATE_INITIALIZED) throw IllegalStateException("Virtual track not initialized")
            track.play()
            Log.i(TAG, "Virtual injector started uid=$uid address=$routeAddress trackState=${track.playState}")
            source = input; running = true
            Thread({ write(track, input, manager, unregister, builtPolicy!!) }, "virtual-mic").start()
        } catch (error: Exception) {
            track?.release(); unregister.invoke(manager, builtPolicy); throw error
        }
    }

    private fun write(track: AudioTrack, input: ParcelFileDescriptor, manager: AudioManager, unregister: Method, policy: Any) {
        // Quality-first: 2 s of 20 ms packets; quiet packets dropped before voiced ones, backlog strictly bounded.
        val audio = ArrayBlockingQueue<ByteArray>(24)
        val discarded = AtomicLong()
        Thread({
            try {
                DataInputStream(ParcelFileDescriptor.AutoCloseInputStream(input)).use { data ->
                    while (running) {
                        val packet = ByteArray(1920)
                        data.readFully(packet)
                        if (!audio.offer(packet)) {
                            val silent = audio.firstOrNull { isQuietPcm(it) }
                            if (silent != null && audio.remove(silent)) {
                                discarded.incrementAndGet(); audio.offer(packet)
                            } else if (isQuietPcm(packet)) {
                                discarded.incrementAndGet()
                            } else {
                                if (audio.poll() != null) discarded.incrementAndGet()
                                audio.offer(packet)
                            }
                        }
                    }
                }
            } catch (ended: IOException) { running = false }
        }, "virtual-mic-source").start()
        val stereo = ShortArray(1920)
        // Do not output silence during conversion warm-up: that silence becomes a recording. Wait for prebuffer.
        var received = 0; var nonzero = 0; var blocks = 0; var missing = 0L; var queueHigh = 0L; var receivedSamples = 0L
        var previousEnd: Short = 0; var hadPrevious = false; var playing = false; var fade = 0; var gaps = 0
        try {
            val startup = System.nanoTime(); val waitUntil = startup + 5_000_000_000L
            while (running && audio.size < 12 && System.nanoTime() < waitUntil) Thread.sleep(5)
            if (!running) return
            if (audio.isEmpty()) throw IllegalStateException("No converted PCM within 5 seconds")
            Log.i(TAG, "Injector initial prebuffer=${audio.size} startupWaitMs=${(System.nanoTime() - startup) / 1_000_000}")
            while (running) {
                if (!playing && audio.size >= 12) playing = true
                val packet = if (playing) audio.poll() else null
                if (packet != null) { received++; receivedSamples += (packet.size / 2).toLong() }
                else { missing++; if (playing) { playing = false; gaps++ } }
                if (audio.size >= 20) queueHigh++
                var hasSignal = false
                for (i in 0 until 960) {
                    val value: Short = if (packet == null) 0 else
                        ((packet[2 * i].toInt() and 255) or (packet[2 * i + 1].toInt() shl 8)).toShort()
                    stereo[2 * i] = value; stereo[2 * i + 1] = value
                    hasSignal = hasSignal or (value.toInt() != 0)
                }
                // Smooth discontinuities at block boundaries without attenuating every block. 240 frames = 5 ms.
                if (hadPrevious && abs(stereo[0].toInt() - previousEnd) > 1024) {
                    for (i in 0 until 240) {
                        val t = (i + 1f) / 240; val blend = t * t * (3f - 2f * t)
                        val smooth = (previousEnd * (1f - blend) + stereo[i * 2] * blend).roundToInt().toShort()
                        stereo[i * 2] = smooth; stereo[i * 2 + 1] = smooth
                    }
                }
                for (i in 0 until 960) { // 5 ms fade in/out on underruns
                    fade = if (packet != null) min(240, fade + 1) else maxOf(0, fade - 1)
                    val value = (stereo[2 * i] * (fade / 240f)).roundToInt().toShort()
                    stereo[2 * i] = value; stereo[2 * i + 1] = value
                }
                previousEnd = stereo[stereo.size - 2]; hadPrevious = true
                if (track.write(stereo, 0, stereo.size, AudioTrack.WRITE_BLOCKING) < 0) break
                if (hasSignal) nonzero++
                if (++blocks % 25 == 0 && received != 0) {
                    Log.i(
                        TAG, "PCM consumer tNs=${android.os.SystemClock.elapsedRealtimeNanos()} received=$received blocks=$blocks" +
                            " nonzero=$nonzero nonzero, playbackHead=${track.playbackHeadPosition} underruns=${track.underrunCount}" +
                            " missingBlocks=$missing receivedSamples=$receivedSamples queue=${audio.size} queueHigh=$queueHigh" +
                            " discarded=${discarded.get()} gaps=$gaps"
                    )
                }
            }
        } catch (stopped: InterruptedException) {
            Thread.currentThread().interrupt()
        } finally {
            running = false; closeFile(input); track.release()
            try { unregister.invoke(manager, policy) } catch (ignored: Exception) {}
        }
    }

    @Synchronized override fun destroy() { running = false; closeFile(source); exitProcess(0) }

    private fun closeFile(file: ParcelFileDescriptor?) {
        if (file != null) try { file.close() } catch (ignored: IOException) {}
    }

    companion object {
        private const val TAG = "VoracleRoute"

        private fun isQuietPcm(packet: ByteArray): Boolean {
            var i = 0
            while (i + 1 < packet.size) {
                val value = ((packet[i].toInt() and 255) or (packet[i + 1].toInt() shl 8)).toShort().toInt()
                if (abs(value) > 160) return false
                i += 2
            }
            return true
        }
    }
}
