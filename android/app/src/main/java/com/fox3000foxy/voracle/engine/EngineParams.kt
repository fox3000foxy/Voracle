// VoiceMaude — user-facing controls for the Beatrice 2.0.0-rc.0 backend.
// Ported from the reference EngineParams, trimmed to the fields the rc.0
// engine reads (RVC-specific fields removed: this app has no RVC backend).

package com.fox3000foxy.voracle.engine

data class EngineParams(
    // ---- shared ----
    val pitchShift: Double = 0.0,
    val inputGain: Double = 1.0,
    val outputGain: Double = 1.0,

    // ---- Beatrice rc.0 ----
    /**
     * Frames per inference: both the interval between emissions and the size of
     * each one (10 ms per frame). 12 / 8 / 4 give 120 / 80 / 40 ms blocks and
     * 262 / 182 / 102 ms of look-ahead. The graphs are built per value from the
     * same weights, so this trades CPU headroom for latency, not quality; it is
     * snapped to a multiple of four. Unlike the fields below, changing it needs
     * the engine rebuilt, so it takes effect on the next conversion.
     */
    val chunkFrames: Int = 8,
    val averageSourcePitch: Double = 52.0,
    val intonationIntensity: Double = 1.0,
    val pitchCorrection: Double = 0.0,
    val pitchCorrectionType: Int = 0,
    val formantShift: Double = 0.0,
    val speaker: Int = 0,
    val vqNeighbors: Int = 0,
    val minMidi: Double = 33.125,
    val maxMidi: Double = 80.875,

    /**
     * Input gate threshold in dBFS; >= 0 disables it. Frames below it never
     * reach the model, so a quiet room does not get synthesised into the
     * target voice.
     */
    val noiseGateDb: Float = -50f,
    val denoiseInput: Boolean = false,
    val denoiseOutput: Boolean = false,
)
