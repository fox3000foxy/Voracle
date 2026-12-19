package com.fox3000foxy.voracle.audio

import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

/** Fake native gate: scales samples and scripts the still-active flag. */
class BreathGateTest {
    private class FakeNative : BreathGate.NativeGate {
        var created = 0
        var destroyed = 0
        var resets = 0
        var processes = 0
        var lastAttenuation = -1f
        var activeScript = ArrayDeque(listOf(true))
        override fun create(rate: Int): Long { created++; return 42L }
        override fun destroy(handle: Long) { destroyed++ }
        override fun reset(handle: Long) { resets++ }
        override fun process(
            handle: Long, audio: FloatArray, vad16: FloatArray, enabled: Boolean, attenuationDb: Float,
        ): Boolean {
            processes++
            lastAttenuation = attenuationDb
            for (i in audio.indices) audio[i] *= 0.5f
            return if (activeScript.isEmpty()) enabled else activeScript.removeFirst()
        }
    }

    @Test
    fun bypassedGateIsBitExactAndNeverTouchesNative() {
        val fake = FakeNative()
        val gate = BreathGate(48000, fake)
        val x = floatArrayOf(0.1f, -0.2f, 0.3f)
        val copy = x.copyOf()
        gate.process(x, enabled = false, attenuationDb = 16f)
        assertArrayEquals(copy, x, 0f)
        assertEquals(0, fake.created)
        assertEquals(0, fake.processes)
        gate.close()
    }

    @Test
    fun enableResetsOnceAndDisableSettlesToBypass() {
        val fake = FakeNative()
        fake.activeScript = ArrayDeque(listOf(true, true, false))
        val gate = BreathGate(48000, fake)
        val x = FloatArray(480) { 0.4f }
        gate.process(x, enabled = true, attenuationDb = 24f)
        assertEquals(1, fake.created)
        assertEquals(1, fake.resets)
        assertEquals(24f, fake.lastAttenuation, 0f)
        assertTrue(x.all { it == 0.2f })
        // Still enabled: no second reset.
        gate.process(x, enabled = true, attenuationDb = 24f)
        assertEquals(1, fake.resets)
        // Disable: ramp (script true), then settled (script false -> destroy).
        gate.process(x, enabled = false, attenuationDb = 24f)
        assertEquals(1, fake.destroyed)
        val settled = x.copyOf()
        gate.process(x, enabled = false, attenuationDb = 24f)
        assertArrayEquals(settled, x, 0f)
        assertEquals(3, fake.processes)
        gate.close()
        assertEquals(1, fake.destroyed)
    }
}
