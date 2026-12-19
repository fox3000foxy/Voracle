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
    fun reset() {
        if (handle != 0L) destroy(handle)
        handle = 0L
        prev = 0f
        active = false
    }
    /**
     * [strength] blends like the desktop: out = dry*(1-s) + rnnoise*s.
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
            if (blend < 1f) for (i in 0 until n) orig[i] = a[off + i]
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
            if (blend < 1f) for (i in 0 until n) a[off+i] = orig[i]*(1f-blend)+a[off+i]*blend
            off += n
        }
    }
    override fun close() = reset()
}
