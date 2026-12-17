package com.fox3000foxy.voracle.engine

import android.content.Context
import android.content.SharedPreferences
import com.fox3000foxy.voracle.audio.RnNoise
import com.fox3000foxy.voracle.hook.StreamResampler
import org.json.JSONObject
import java.io.File

class BeatriceAdapter(context: Context, private val settings: SharedPreferences, rate: Int) : AutoCloseable {
    companion object {
        const val MIN_PITCH = -12
        const val MAX_PITCH = 12
    }

    private val catalog = VoiceCatalog(context)
    private var native: NativeBeatrice
    private val nativeDir: File
    private var speaker = 0
    private val nativePre = RnNoise(16000)
    private val nativePost = RnNoise(24000)
    private val nativeBlock = FloatArray(1280)
    private var nativeFill = 0
    private val input = StreamResampler(48000, 16000)
    private var output = StreamResampler(24000, rate)

    init {
            nativeDir = File(context.filesDir, "beatrice-public-native-v2")
            check(nativeDir.isDirectory || nativeDir.mkdirs())
            for (name in listOf("phone.weights", "pitch.weights", "vocoder-shared-v1.weights") + catalog.voices.map { it.speaker }.map { "speaker-$it.weights" }) {
                val file = File(nativeDir, name)
                if (!file.exists()) {
                    val tmp = File(nativeDir, "$name.tmp")
                    context.assets.open("beatrice-native/$name").use { src ->
                        tmp.outputStream().use { src.copyTo(it) }
                    }
                    check(tmp.renameTo(file))
                }
            }
        speaker = catalog.resolve(settings.getString("selectedVoiceId", null)).speaker
        native = NativeBeatrice(nativeDir.absolutePath, speaker)
    }

    fun setRate(rate: Int) {
        output = StreamResampler(24000, rate)
    }

    fun setSpeaker(voiceId: String?) {
        val index = catalog.resolve(voiceId).speaker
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
    fun effectivePitch(voiceId: String?, userPitch: Int): Int {
        val def = catalog.resolve(voiceId).pitch
        return (userPitch + def).coerceIn(MIN_PITCH, MAX_PITCH)
    }

    fun push(pcm: FloatArray, voiceId: String?, userPitch: Int): FloatArray {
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
