package com.fox3000foxy.voracle.hook

import kotlin.math.PI
import kotlin.math.abs
import kotlin.math.cos
import kotlin.math.floor
import kotlin.math.min
import kotlin.math.sin

/**
 * Streaming band-limited resampler.
 *
 * [com.fox3000foxy.voracle.audio.RnNoise] (streaming variant of clip resampling) resamples a finished clip; this
 * variant carries the filter history and the fractional read position across
 * calls, so a stream is resampled without clicks at every chunk boundary.
 * The kernel is the same windowed sinc, evaluated for each output sample.
 */
class StreamResampler(private val from: Int, private val to: Int) {
    private val identity = from == to
    private fun gcd(a: Int,b: Int): Int = if(b==0) a else gcd(b,a%b)
    private val divisor = gcd(from,to)
    private val phases = to/divisor
    private val step = from/divisor
    private val cutoff = min(1.0, to.toDouble() / from)
    private val half = 12

    /** Unread input: [pos] is the fractional read position inside it. */
    private var buffer = FloatArray(0)
    private var buffered = 0
    private var pos = 0L
    private val kernels = Array(phases) { phase ->
        DoubleArray(half*2) { j ->
            val x = phase.toDouble()/phases - (j-half+1)
            if(abs(x)<1e-9) 1.0 else {
                val a=(x/half+1.0)*0.5
                sin(PI*x*cutoff)/(PI*x*cutoff) * (if(a<=0.0 || a>=1.0) 0.0 else 0.5-0.5*cos(2*PI*a))
            }
        }
    }

    fun reset() {
        buffered = 0
        pos = 0L
    }

    fun process(input: FloatArray): FloatArray {
        if (identity) return input
        if (input.isEmpty() && buffered == 0) return EMPTY

        val length = buffered + input.size
        if (buffer.size < length) buffer = buffer.copyOf(maxOf(length, buffer.size * 2, 64))
        System.arraycopy(input, 0, buffer, buffered, input.size)
        buffered = length

        var out = FloatArray(((length - pos.toDouble()/phases) * to / from).toInt().coerceAtLeast(1) + 1)
        var n = 0
        val last = length - 1
        while (pos + (half - 1L)*phases < last.toLong()*phases) {
            if (n == out.size) out = out.copyOf(out.size * 2 + 8)
            val base = (pos/phases).toInt()
            val kernel = kernels[(pos%phases).toInt()]
            var acc = 0.0
            var norm = 0.0
            for (k in -half + 1..half) {
                val idx = base + k
                if (idx < 0) continue
                if (idx > last) break
                val c = kernel[k+half-1]
                acc += buffer[idx] * c
                norm += c
            }
            out[n++] = if (norm != 0.0) (acc / norm).toFloat() else 0f
            pos += step
        }
        if (n == 0) {
            return EMPTY
        }

        // Keep just enough history for the next call's kernel.
        val keepFrom = ((pos/phases).toInt() - half).coerceIn(0, length)
        buffered = length - keepFrom
        System.arraycopy(buffer, keepFrom, buffer, 0, buffered)
        pos -= keepFrom.toLong()*phases
        return if (n == out.size) out else out.copyOf(n)
    }

    private companion object {
        val EMPTY = FloatArray(0)
    }
}
