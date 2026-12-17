package com.fox3000foxy.voracle.engine

import android.content.Context
import android.content.SharedPreferences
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

    private var native: NativeBeatrice
    private val nativeDir: File
    private var speaker = 0
    private val nativePre = RnNoise(16000)
    private val nativePost = RnNoise(24000)
    private val nativeBlock = FloatArray(1280)
    private var nativeFill = 0
    private val input = StreamResampler(48000, 16000)
    private var output = StreamResampler(24000, rate)
    private val pitchDefaults: Map<String, Int> = loadPitchDefaults(context)

    init {
            nativeDir = File(context.filesDir, "beatrice-public-native-v2")
            check(nativeDir.isDirectory || nativeDir.mkdirs())
            for (name in listOf("phone.weights", "pitch.weights", "vocoder-shared-v1.weights") + SPEAKER_ORDER.indices.map { "speaker-$it.weights" }) {
                val file = File(nativeDir, name)
                if (!file.exists()) {
                    val tmp = File(nativeDir, "$name.tmp")
                    context.assets.open("beatrice-native/$name").use { src ->
                        tmp.outputStream().use { src.copyTo(it) }
                    }
                    check(tmp.renameTo(file))
                }
            }
        speaker = speakerIndex(settings.getString("selectedVoiceId", "skye") ?: "skye") ?: 0
        native = NativeBeatrice(nativeDir.absolutePath, speaker)
    }

    fun setRate(rate: Int) {
        output = StreamResampler(24000, rate)
    }

    fun setSpeaker(voiceId: String) {
        val index = speakerIndex(voiceId) ?: 0
        if (index == speaker) return
        val next = NativeBeatrice(nativeDir.absolutePath, index)
        native.close()
        native = next
        speaker = index
        nativeFill = 0
        nativePre.reset()
        nativePost.reset()
    }

    /** Effective pitch = user slider + per-voice default, clamped to ±12. */
    fun effectivePitch(voiceId: String, userPitch: Int): Int {
        val def = pitchDefaults[voiceId] ?: 0
        return (userPitch + def).coerceIn(MIN_PITCH, MAX_PITCH)
    }

    fun push(pcm: FloatArray, voiceId: String, userPitch: Int): FloatArray {
        setSpeaker(voiceId)
        val pitch = effectivePitch(voiceId, userPitch)
        val pre = settings.getBoolean("pre", false)
        val post = settings.getBoolean("post", true)
        run {
            val parts = ArrayList<FloatArray>()
            for (v in input.process(pcm)) {
                nativeBlock[nativeFill++] = v
                if (nativeFill == nativeBlock.size) {
                    nativePre.process(nativeBlock, pre)
                    val converted = native.push(nativeBlock, pitch)
                    nativeFill = 0
                    if (converted.isNotEmpty()) {
                        nativePost.process(converted, post)
                        parts.add(output.process(converted))
                    }
                }
            }
            val result = FloatArray(parts.sumOf { it.size })
            var at = 0
            for (part in parts) {
                part.copyInto(result, at)
                at += part.size
            }
            return result
        }
    }

    override fun close() {
        try { native.close() } finally {
            try { nativePre.close() } finally { nativePost.close() }
        }
    }
}
