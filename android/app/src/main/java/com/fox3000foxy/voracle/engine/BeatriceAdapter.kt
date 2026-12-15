// VoiceMaude — Beatrice 2.0.0-rc.0 live adapter.
//
// Owns the Rc0Processor (ORT sessions), the streaming resamplers and the
// per-voice additive pitch rules. Read-only against the shared engine:
// this file lives in android/ and never touches engine/.
//
// Audio path (mirrors ~/voracle-public BeatriceAdapter + origin/main audio
// optimisations):
//   48 kHz in -> StreamResampler 48k->16k -> frame into 160-sample hops ->
//   optional RNNoise pre (16 kHz) -> Rc0Processor.next (2 frames look-ahead,
//   10 ms/frame) -> optional RNNoise post (24 kHz) -> StreamResampler
//   24k->outputRate -> caller applies output gain.
// Pitch: targetBin = officialTargetPitch(bin, pitchShift = userPitch +
// perVoiceDefault). No formant shift (formantShift forced to 0.0).
// Voice index: position of the engineVoiceId in beatrice20k/*.toml
// voice.N order (0..14, axel..zoe), NOT the catalogue order.

package com.fox3000foxy.voracle.engine

import android.content.Context
import android.content.SharedPreferences
import ai.onnxruntime.OrtEnvironment
import com.fox3000foxy.voracle.audio.RnNoise
import com.fox3000foxy.voracle.hook.StreamResampler
import org.json.JSONObject
import java.io.File

class BeatriceAdapter(context: Context, private val settings: SharedPreferences, rate: Int) : AutoCloseable {
    companion object {
        const val ASSET_DIR = "beatrice20k"
        const val MIN_PITCH = -12
        const val MAX_PITCH = 12
        /** Speaker order = voice.N order in beatrice_paraphernalia_*.toml. */
        val SPEAKER_ORDER: List<String> = listOf(
            "axel", "harper", "justus", "lina", "maelle",
            "malo", "noe", "quinn", "sebastien", "siwis",
            "skye", "solara", "tom", "tristan", "zoe",
        )

        /** engineVoiceId -> speaker index; null when unknown (caller falls back). */
        fun speakerIndex(voiceId: String): Int? {
            val i = SPEAKER_ORDER.indexOf(voiceId)
            return if (i >= 0) i else null
        }

        /** voiceId -> default additive pitch from the bundled pitch manifest. */
        fun loadPitchDefaults(context: Context): Map<String, Int> = runCatching {
            val text = context.assets.open("$ASSET_DIR/pitch-manifest.json")
                .bufferedReader().use { it.readText() }
            val voices = JSONObject(text).getJSONObject("voices")
            buildMap {
                for (id in SPEAKER_ORDER) {
                    if (voices.has(id)) put(
                        id,
                        voices.getJSONObject(id).optInt("default_pitch_semitones", 0)
                            .coerceIn(MIN_PITCH, MAX_PITCH),
                    )
                }
            }
        }.getOrDefault(emptyMap())
    }

    private val env: OrtEnvironment = OrtEnvironment.getEnvironment()
    private val params = EngineParams()
    private val processor: Rc0Processor
    private val input = StreamResampler(48000, 16000)
    private var output = StreamResampler(24000, rate)
    private val ring = FloatArray(65536)
    private var received = 0
    private val pitchDefaults: Map<String, Int> = loadPitchDefaults(context)

    init {
        val dir = File(context.filesDir, ASSET_DIR)
        dir.mkdirs()
        for (name in context.assets.list(ASSET_DIR).orEmpty()) {
            if (name == "pitch-manifest.json") continue
            val file = File(dir, name)
            if (!file.exists()) context.assets.open("$ASSET_DIR/$name").use { src ->
                val tmp = File(dir, "$name.tmp")
                tmp.outputStream().use { src.copyTo(it) }
                check(tmp.renameTo(file))
            }
        }
        processor = Rc0Processor.create(env, ModelLoader.load(dir), 8, 16, params)
    }

    fun setRate(rate: Int) {
        output = StreamResampler(24000, rate)
    }

    fun setSpeaker(voiceId: String) {
        val index = speakerIndex(voiceId) ?: return
        processor.setParams(params.copy(speaker = index))
    }

    /** Effective pitch = user slider + per-voice default, clamped to ±12. */
    fun effectivePitch(voiceId: String, userPitch: Int): Int {
        val def = pitchDefaults[voiceId] ?: 0
        return (userPitch + def).coerceIn(MIN_PITCH, MAX_PITCH)
    }

    fun push(pcm: FloatArray, voiceId: String, userPitch: Int): FloatArray {
        // Shared keys with the MeanVC2 path: the pre/post toggles apply live
        // on both backends; strengths only affect MeanVC2.
        processor.setParams(
            params.copy(
                speaker = speakerIndex(voiceId) ?: 0,
                pitchShift = effectivePitch(voiceId, userPitch).toDouble(),
                denoiseInput = settings.getBoolean("pre", false),
                denoiseOutput = settings.getBoolean("post", true),
            ),
        )
        for (v in input.process(pcm)) {
            ring[received % ring.size] = v
            received++
        }
        val parts = ArrayList<FloatArray>()
        while (received >= processor.requiredSamples) {
            val part = processor.next(
                PcmSource { i ->
                    if (i < 0 || i >= received || i < received - ring.size) 0f
                    else ring[i % ring.size]
                },
            )
            if (part.audio.isNotEmpty()) parts.add(output.process(part.audio))
        }
        val result = FloatArray(parts.sumOf { it.size })
        var at = 0
        for (p in parts) {
            System.arraycopy(p, 0, result, at, p.size)
            at += p.size
        }
        return result
    }

    override fun close() {
        processor.close()
    }
}
