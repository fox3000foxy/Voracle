package com.fox3000foxy.voracle.audio

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class GainSmootherTest {
    @Test
    fun firstBlockSnapsAndSteadyStateIsExact() {
        val s = GainSmoother()
        val x = floatArrayOf(0.5f, -0.5f)
        s.applyTo(x, 1f, 0.35f)
        assertEquals(0.5f, x[0], 0f)
        assertEquals(-0.5f, x[1], 0f)
        s.applyTo(x, 1f, 0.35f)
        assertEquals(0.5f, x[0], 0f)
    }

    @Test
    fun rampIsMonotonicWithoutOvershootAndClamps() {
        val s = GainSmoother()
        val x = FloatArray(10) { 0.9f }
        s.applyTo(x, 2f, 0.35f) // snap to 2, clamped to 1
        assertTrue(x.all { it == 1f })
        var prev = s.value()
        assertEquals(2f, prev, 0f)
        repeat(100) {
            s.applyTo(x, 0.25f, 0.35f)
            val v = s.value()
            assertTrue("gain must decrease monotonically: $prev -> $v", v <= prev)
            assertTrue(v >= 0.25f)
            prev = v
        }
        assertTrue(prev < 0.2500001f)
    }

    @Test
    fun emptyBlockIsNoOp() {
        val s = GainSmoother()
        s.applyTo(FloatArray(0), 0.5f, 0.35f)
        val x = floatArrayOf(0.25f)
        s.applyTo(x, 0.5f, 0.35f)
        assertEquals(0.125f, x[0], 1e-6f)
    }
}
