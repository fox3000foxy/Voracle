package com.fox3000foxy.voracle

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

/** Regression tests for the peak-picking waveform downsample (was ConversionService.waveform). */
class ConversionWaveformTest {

    @Test
    fun emptyInputYields128Zeros() {
        val points = ConversionService.waveform(FloatArray(0))
        assertEquals(128, points.size)
        assertTrue(points.all { it == 0f })
    }

    @Test
    fun singleSampleBroadcastsToAllPoints() {
        val points = ConversionService.waveform(floatArrayOf(-0.5f))
        assertTrue(points.all { it == -0.5f })
    }

    @Test
    fun peakKeepsSignOfLargestMagnitude() {
        // Each display point covers ~2 samples of this 256-sample signal.
        val samples = FloatArray(256)
        samples[0] = 0.25f
        samples[1] = -0.9f // dominant in point 0, negative wins
        samples[2] = 0.6f // dominant in point 1, positive wins
        val points = ConversionService.waveform(samples)
        assertEquals(-0.9f, points[0], 0f)
        assertEquals(0.6f, points[1], 0f)
    }

    @Test
    fun shortInputMapsMonotonically() {
        val samples = floatArrayOf(0.1f, -0.2f, 0.3f, -0.4f)
        val points = ConversionService.waveform(samples)
        assertEquals(128, points.size)
        // points cover overlapping ranges; the global peak magnitude -0.4 must appear.
        assertTrue(points.any { it == -0.4f })
        assertTrue(points.all { it in -0.4f..0.4f })
    }
}
