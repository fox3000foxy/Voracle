package com.fox3000foxy.voracle.audio

import com.fox3000foxy.voracle.hook.StreamResampler

/**
 * Post-Beatrice breath gate (optional, default OFF): delegates the DSP to the
 * shared C++ engine (effects/silero-vad) via JNI and feeds it the output
 * downsampled to 16 kHz. Mirrors the desktop gate exactly (hysteresis,
 * lookahead, hangover, adjustable floor).
 *
 * Bypass contract: while never enabled, [process] returns without touching
 * the samples or any native state, so disabled output is bit-exact. Once
 * enabled, disabling keeps feeding the native gate until its bypass ramp
 * settles (reported by [NativeGate.process]), then the native handle is
 * destroyed and bypass is pure again.
 *
 * The resampler and native VAD reset together on the rising enable edge;
 * a sample-rate change needs a new instance (see ConversionService).
 */
class BreathGate(
    private val rate: Int,
    private val native: NativeGate = BreathGateNative,
) : AutoCloseable {
    interface NativeGate {
        fun create(rate: Int): Long
        fun destroy(handle: Long)
        fun reset(handle: Long)
        /** Mutates [audio] in place; returns false once bypass has settled. */
        fun process(handle: Long, audio: FloatArray, vad16: FloatArray, enabled: Boolean, attenuationDb: Float): Boolean
    }

    private val resampler = StreamResampler(rate, 16000)
    private var handle = 0L
    private var wasEnabled = false

    fun process(audio: FloatArray, enabled: Boolean, attenuationDb: Float) {
        if (!enabled && handle == 0L) return
        if (enabled && !wasEnabled) {
            resampler.reset()
            native.reset(handle())
        }
        wasEnabled = enabled
        val vad16 = resampler.process(audio)
        val stillActive = native.process(handle(), audio, vad16, enabled, attenuationDb)
        if (!stillActive) {
            native.destroy(handle)
            handle = 0L
        }
    }

    private fun handle(): Long {
        if (handle == 0L) handle = native.create(rate)
        return handle
    }

    override fun close() {
        if (handle != 0L) {
            native.destroy(handle)
            handle = 0L
        }
        wasEnabled = false
    }
}

/**
 * Real native bridge (libvoracle_silero). The library is loaded lazily on
 * first create() so JVM unit tests with a fake never touch loadLibrary.
 */
internal object BreathGateNative : BreathGate.NativeGate {
    @Volatile private var loaded = false
    private fun load() {
        if (!loaded) {
            System.loadLibrary("voracle_silero")
            loaded = true
        }
    }
    private external fun nativeCreate(rate: Int): Long
    private external fun nativeDestroy(handle: Long)
    private external fun nativeReset(handle: Long)
    private external fun nativeProcess(
        handle: Long, audio: FloatArray, vad16: FloatArray, enabled: Boolean, attenuationDb: Float,
    ): Boolean

    override fun create(rate: Int): Long { load(); return nativeCreate(rate) }
    override fun destroy(handle: Long) = nativeDestroy(handle)
    override fun reset(handle: Long) = nativeReset(handle)
    override fun process(
        handle: Long, audio: FloatArray, vad16: FloatArray, enabled: Boolean, attenuationDb: Float,
    ): Boolean = nativeProcess(handle, audio, vad16, enabled, attenuationDb)
}
