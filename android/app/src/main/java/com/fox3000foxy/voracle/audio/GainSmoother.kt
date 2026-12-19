package com.fox3000foxy.voracle.audio

/**
 * Click-free gain for live volume changes: each block ramps linearly from
 * the previous block's end gain to a one-pole step toward the target, so a
 * slider drag never jumps sample-to-sample. The first block snaps to its
 * target (no startup ramp). Pure Kotlin, unit-tested on the JVM.
 */
class GainSmoother {
    private var current: Float = 0f
    private var initialized = false

    fun applyTo(samples: FloatArray, target: Float, coefPerBlock: Float, clamp: Float = 1f) {
        if (samples.isEmpty()) return
        if (!initialized) {
            current = target
            initialized = true
        }
        val end = current + (target - current) * coefPerBlock.coerceIn(0f, 1f)
        val start = current
        val step = (end - start) / samples.size
        var g = start
        for (i in samples.indices) {
            g += step
            samples[i] = (samples[i] * g).coerceIn(-clamp, clamp)
        }
        current = end
    }

    /** Current smoothed gain (end of the last applied block). */
    fun value(): Float = current
    fun reset() { initialized = false }
}
