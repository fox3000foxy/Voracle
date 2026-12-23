package com.fox3000foxy.voracle.audio

/** Fixed 10 ms frames at 16 or 24 kHz, with causal interpolation and FIR decimation. */
class RnNoise(private val rate: Int) : AutoCloseable {
    companion object { init { System.loadLibrary("voracle_noise") } }
    private external fun create(): Long
    private external fun destroy(p: Long)
    private external fun frame(p: Long, a: FloatArray)
    private var handle = 0L
    private val factor = 48000 / rate
    private val block = rate / 100
    private val buf = FloatArray(480)
    private val orig = FloatArray(block)
    private var prev = 0f
    private var active = false
    // Previous native-rate dry block. rnnoise_process_frame() returns
    // the denoised version of the *previous* frame, so the dry side of
    // a partial blend must be delayed by one block too -- blending the
    // current dry frame with the previous wet frame sounds like a
    // 10 ms double voice/echo (desktop fixed the same way).
    private val prevOrig = FloatArray(block)
    private var primed = false
    fun reset() {
        if (handle != 0L) destroy(handle)
        handle = 0L
        prev = 0f
        active = false
        prevOrig.fill(0f)
        primed = false
    }
    /**
     * [strength] blends like the desktop: out[k] =
     * dry[k-1]*(1-s) + rnnoise*s, the dry side delayed by one block to
     * match RNNoise's synthesis delay. The first block after a reset
     * passes through dry; strength 0 is always an immediate dry bypass.
     * Strength 1.0 is the original full-strength path, bit-identical.
     */
    fun process(a: FloatArray, enabled: Boolean, strength: Float = 1f) {
        val blend = strength.coerceIn(0f, 1f)
        if (!enabled || blend == 0f) { if (active) reset(); return }
        if (handle == 0L) { handle = create(); check(handle != 0L) }
        active = true
        var off = 0
        while (off < a.size) {
            val n = minOf(block, a.size - off)
            if (blend < 1f) {
                orig.fill(0f)
                for (i in 0 until n) orig[i] = a[off + i]
            }
            for (i in 0 until block) {
                val v = if (i < n) a[off+i] else 0f
                for (j in 0 until factor) buf[i*factor+j] = prev + (v-prev)*(j+1)/factor
                prev = v
            }
            frame(handle, buf)
            for (i in 0 until n) {
                var sum = 0f
                for (j in 0 until factor) sum += buf[i*factor+j]
                a[off+i] = sum/factor
            }
            if (blend < 1f) {
                // Wet block just computed is the denoised *previous*
                // dry block: blend it with prevOrig, not orig. The
                // first block after reset has no aligned wet frame
                // yet, so pass the current dry block through and just
                // prime the delay line.
                for (i in 0 until n) {
                    a[off+i] = if (primed) prevOrig[i]*(1f-blend)+a[off+i]*blend else orig[i]
                }
                for (i in 0 until block) prevOrig[i] = orig[i]
                primed = true
            }
            off += n
        }
    }
    override fun close() = reset()
}
