package com.fox3000foxy.voracle.engine

import android.content.Context
import android.content.SharedPreferences
import com.fox3000foxy.voracle.audio.RnNoise
import com.fox3000foxy.voracle.hook.StreamResampler
import org.json.JSONObject
import java.io.File
import java.security.MessageDigest

class BeatriceAdapter(context: Context, private val settings: SharedPreferences, rate: Int) : AutoCloseable {
    companion object {
        const val MIN_PITCH = -12
        const val MAX_PITCH = 12
    }

    private val appContext: Context = context.applicationContext
    private val catalog = VoiceCatalog(context)
    private var native: NativeBeatrice
    private var currentVoiceId: String
    private val nativePre = RnNoise(16000)
    private val nativePost = RnNoise(24000)
    private val nativeBlock = FloatArray(1280)
    private var nativeFill = 0
    private val input = StreamResampler(48000, 16000)
    private var output = StreamResampler(24000, rate)

    /** Directory holding the models for [voice]: built-in (asset-extracted) or pack. */
    private fun modelDirectoryFor(voice: VoiceCatalog.Voice): String {
        voice.modelsDirectory?.let { return it.absolutePath }
        // Built-in: keep the staged asset extraction + SHA-256 manifest check.
        val assets = appContext.assets
        val names = assets.list("beatrice-native")?.toSet().orEmpty()
        val required = listOf("phone.weights", "pitch.weights") +
            if ("vocoder-shared-v1.weights" in names)
                listOf("vocoder-shared-v1.weights") + catalog.builtinVoices.map { "speaker-${it.speaker}.weights" }
            else catalog.builtinVoices.map { "vocoder-${it.speaker}.weights" }
        val manifest = assets.open("beatrice-native/manifest.json").bufferedReader().use { it.readText() }
        val hashes = JSONObject(manifest)
        val digest = MessageDigest.getInstance("SHA-256")
        fun hex(bytes: ByteArray) = bytes.joinToString("") { "%02x".format(it.toInt() and 255) }
        val key = hex(digest.digest(manifest.toByteArray()))
        val nativeDir = File(appContext.filesDir, "beatrice-native-$key")
        check(nativeDir.isDirectory || nativeDir.mkdirs())
        for (name in required) {
            val file = File(nativeDir, name)
            if (!file.exists()) {
                val tmp = File.createTempFile("weight-", ".tmp", nativeDir)
                try {
                    digest.reset()
                    assets.open("beatrice-native/$name").use { src ->
                        java.security.DigestInputStream(src, digest).use { stream ->
                            tmp.outputStream().use { stream.copyTo(it) }
                        }
                    }
                    check(hex(digest.digest()) == hashes.getString(name)) { appContext.getString(com.fox3000foxy.voracle.R.string.err_invalid_model, name) }
                    check(tmp.renameTo(file))
                } finally { tmp.delete() }
            }
        }
        return nativeDir.absolutePath
    }

    init {
        val selected = catalog.resolve(settings.getString("selectedVoiceId", null))
        currentVoiceId = selected.id
        native = NativeBeatrice(modelDirectoryFor(selected), selected.speaker)
    }

    fun setRate(rate: Int) {
        output = StreamResampler(24000, rate)
    }

    fun setSpeaker(voiceId: String?) {
        val voice = catalog.resolve(voiceId)
        if (voice.id == currentVoiceId) return
        // Models are loaded from the selected voice's own directory, so a
        // pack voice never mixes files with the built-in set (or another pack).
        val next = NativeBeatrice(modelDirectoryFor(voice), voice.speaker)
        native.close()
        native = next
        currentVoiceId = voice.id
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
        // Strength sliders were previously persisted but ignored here (the
        // stages always ran at 100%); they now blend like desktop. Defaults
        // match the UI cards (pre 100%, post 70%).
        val preStrength = settings.getInt("preStrength", 100) / 100f
        val postStrength = settings.getInt("postStrength", 70) / 100f
        run {
            val parts = ArrayList<FloatArray>()
            for (v in input.process(pcm)) {
                nativeBlock[nativeFill++] = v
                if (nativeFill == nativeBlock.size) {
                    nativePre.process(nativeBlock, pre, preStrength)
                    val converted = native.push(nativeBlock, pitch)
                    nativeFill = 0
                    if (converted.isNotEmpty()) {
                        nativePost.process(converted, post, postStrength)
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
