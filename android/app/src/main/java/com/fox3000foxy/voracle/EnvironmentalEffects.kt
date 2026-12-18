package com.fox3000foxy.voracle

import android.content.Context
import android.content.SharedPreferences
import android.util.Log
import org.json.JSONObject
import java.io.File
import java.io.FileInputStream
import java.io.FileOutputStream
import java.io.IOException
import java.nio.charset.StandardCharsets
import java.security.MessageDigest

/**
 * Optional experimental local Ogg Opus post-treatment for converted voice.
 *
 * JNI contract: class `com.fox3000foxy.voracle.EnvironmentalEffects` and its
 * five `native*` methods are bound by name/descriptor from
 * `engine/audio_post_processing/environment_jni.cpp`; keep them unchanged.
 */
class EnvironmentalEffects private constructor(private var handle: Long) : AutoCloseable {
    class Choice(@JvmField val id: String, @JvmField val label: String)

    private var profile: String? = null
    private val previous = intArrayOf(-1, -99, -1, -1, -1)
    private var preferenceKeys: Array<String>? = null

    private external fun nativeAdjust(handle: Long, a: Float, v: Float, w: Float, hp: Float, lp: Float)
    private external fun nativeCreate(path: String, voiceGainDb: Float, ambienceGainDb: Float, lowpassHz: Float, outputRate: Int): Long
    private external fun nativeProcess(handle: Long, samples: FloatArray)
    private external fun nativeUnderflows(handle: Long): Long
    private external fun nativeDestroy(handle: Long)

    /** Inference worker only. Applies to 24 or 48 kHz mono float output in-place. */
    fun process(audio: FloatArray, prefs: SharedPreferences) {
        val h = handle
        if (h == 0L || audio.isEmpty()) return
        val keys = preferenceKeys ?: return
        val a = prefs.getInt(keys[0], 100); val v = prefs.getInt(keys[1], 0); val w = prefs.getInt(keys[2], 100)
        val hp = prefs.getInt(keys[3], 20); val lp = prefs.getInt(keys[4], 12000)
        if (a != previous[0] || v != previous[1] || w != previous[2] || hp != previous[3] || lp != previous[4]) {
            nativeAdjust(h, a.toFloat(), v.toFloat(), w.toFloat(), hp.toFloat(), lp.toFloat())
            previous[0] = a; previous[1] = v; previous[2] = w; previous[3] = hp; previous[4] = lp
        }
        nativeProcess(h, audio)
    }

    fun underflows(): Long = if (handle == 0L) 0L else nativeUnderflows(handle)

    override fun close() {
        val old = handle; handle = 0L
        if (old != 0L) nativeDestroy(old)
    }

    companion object {
        private const val TAG = "VoracleEnv"
        private const val ROOT = "environmental"
        private val ID_REGEX = Regex("[a-z][a-z0-9_]{0,40}")
        private val ASSET_REGEX = Regex("environmental/ambiences/[a-zA-Z0-9_.-]+[.]opus")
        private val HASH_REGEX = Regex("[0-9a-f]{64}")
        private var nativeReady = false

        init {
            try {
                System.loadLibrary("voracle_environment"); nativeReady = true
            } catch (failure: LinkageError) {
                Log.w(TAG, "Native environmental mixer unavailable", failure)
            }
        }

        private fun assetText(context: Context, path: String): String =
            context.assets.open(path).use { String(it.readBytes(), StandardCharsets.UTF_8) }

        @JvmStatic fun choices(context: Context): List<Choice> {
            if (!nativeReady) return emptyList()
            val choices = ArrayList<Choice>()
            try {
                val entries = JSONObject(assetText(context, "$ROOT/manifest.json")).getJSONArray("presets")
                for (i in 0 until entries.length()) {
                    val item = entries.getJSONObject(i)
                    val id = item.getString("id")
                    if (!ID_REGEX.matches(id)) continue
                    val cfg = JSONObject(assetText(context, "$ROOT/profiles/$id.json"))
                    val assetName = cfg.getString("asset")
                    if (!ASSET_REGEX.matches(assetName)) continue
                    context.assets.open(assetName).use { choices.add(Choice(id, item.getString("label"))) }
                }
            } catch (failure: Exception) {
                Log.w(TAG, "Ambiences not available", failure)
            }
            return choices
        }

        private fun sha256(file: File): String {
            val md = MessageDigest.getInstance("SHA-256")
            FileInputStream(file).use { input ->
                val buf = ByteArray(16384)
                while (true) { val n = input.read(buf); if (n < 0) break; if (n > 0) md.update(buf, 0, n) }
            }
            return md.digest().joinToString("") { "%02x".format(it.toInt() and 0xff) }
        }

        /** Call on the conversion/control worker, never on a real-time mic callback. */
        @JvmStatic @Throws(Exception::class)
        fun open(context: Context, id: String?, outputRate: Int): EnvironmentalEffects? {
            if (!nativeReady || id == null || id == "off") return null
            if (outputRate != 24000 && outputRate != 48000) return null
            if (!ID_REGEX.matches(id)) return null
            if (choices(context).none { it.id == id }) return null
            val cfg = JSONObject(assetText(context, "$ROOT/profiles/$id.json"))
            if (id != cfg.getString("id") || cfg.getInt("sample_rate") != 24000) {
                throw IllegalArgumentException(context.getString(R.string.error_unsupported_env_profile))
            }
            val assetName = cfg.getString("asset")
            if (!ASSET_REGEX.matches(assetName)) throw IllegalArgumentException(context.getString(R.string.error_invalid_env_path))
            val hash = cfg.getString("sha256")
            if (!HASH_REGEX.matches(hash)) throw IllegalArgumentException(context.getString(R.string.error_missing_sha256))
            val destination = File(context.filesDir, "environmental/$id-${hash.substring(0, 12)}-${File(assetName).name}")
            val parent = destination.parentFile
            if (parent != null && !parent.isDirectory && !parent.mkdirs()) {
                throw IOException(context.getString(R.string.error_create_env_dir))
            }
            if (!destination.isFile || destination.length() != cfg.getLong("asset_size_bytes") || hash != sha256(destination)) {
                val tmp = File(parent, destination.name + ".tmp")
                try {
                    context.assets.open(assetName).use { input ->
                        FileOutputStream(tmp).use { out ->
                            val buf = ByteArray(16384)
                            while (true) { val n = input.read(buf); if (n < 0) break; if (n > 0) out.write(buf, 0, n) }
                        }
                    }
                    if (tmp.length() != cfg.getLong("asset_size_bytes") || hash != sha256(tmp)) {
                        throw IOException(context.getString(R.string.error_ambience_checksum))
                    }
                    if (destination.exists() && !destination.delete()) {
                        throw IOException(context.getString(R.string.error_cannot_replace_ambience))
                    }
                    if (!tmp.renameTo(destination)) throw IOException(context.getString(R.string.error_cannot_cache_ambience))
                } finally { tmp.delete() }
            }
            val effect = EnvironmentalEffects(0L)
            val created = effect.nativeCreate(
                destination.absolutePath, cfg.optDouble("voice_gain_db", 0.0).toFloat(),
                cfg.optDouble("ambience_gain_db", -45.0).toFloat(),
                cfg.optDouble("voice_ambience_lowpass_hz", 0.0).toFloat(), outputRate,
            )
            if (created == 0L) throw IOException(context.getString(R.string.error_opus_start))
            effect.handle = created; effect.profile = id
            val prefix = "env_${id}_"
            effect.preferenceKeys = arrayOf(
                prefix + "ambience", prefix + "voice", prefix + "intensity", prefix + "hp", prefix + "lp",
            )
            return effect
        }
    }
}
