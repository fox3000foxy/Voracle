package com.fox3000foxy.voracle.engine

import android.content.Context
import org.json.JSONObject
import java.io.File

/**
 * Built-in voices plus validated runtime packs.
 *
 * Built-in voice IDs keep their original short form ("skye", ...) for
 * backward compatibility with saved selections; pack voices are namespaced
 * as "<pack_id>:<voice_id>" so they can never collide with built-ins or
 * with each other. Deleting a pack only removes its own directory; built-in
 * voices cannot be deleted.
 */
class VoiceCatalog(context: Context) {

    data class Voice(
        val id: String,
        val label: String,
        val speaker: Int,
        val pitch: Int,
        val packId: String? = null,
        val modelsDirectory: File? = null,
        /** Voice icon (`icons/<voice_id>.png`), or null to use the generic fallback. */
        val iconFile: File? = null,
    )

    val builtinVoices: List<Voice>
    /** Runtime packs found on disk, sorted by pack_id. */
    val packs: List<VoicePackStore.Pack>
    val packVoices: List<Voice>
    val voices: List<Voice>
    val defaultVoice: Voice

    init {
        val root = JSONObject(context.assets.open("voice-catalog.json").bufferedReader().use { it.readText() })
        val array = root.getJSONArray("voices")
        val builtins = List(array.length()) { i ->
            val v = array.getJSONObject(i)
            Voice(v.getString("id"), v.getString("label"), v.getInt("speaker"), v.getInt("pitch"))
        }
        require(root.getInt("schema_version") == 1 && builtins.isNotEmpty()) { "Invalid built-in catalog" }
        require(builtins.map { it.id }.distinct().size == builtins.size) { "Duplicate built-in voice ID" }
        require(builtins.map { it.speaker }.sorted() == builtins.indices.toList()) { "Invalid built-in speakers" }
        require(builtins.all { it.pitch in -12..12 }) { "Invalid built-in pitch" }
        builtinVoices = builtins

        val store = VoicePackStore(File(context.filesDir, "voice-packs")) { id, args ->
            if (args.isEmpty()) context.getString(id) else context.getString(id, *args)
        }
        packs = store.scan()
        packVoices = packs.flatMap { pack ->
            pack.voices.map { voice ->
                Voice(
                    id = namespaced(pack.packId, voice.id),
                    label = voice.label,
                    speaker = voice.speaker,
                    pitch = voice.pitch,
                    packId = pack.packId,
                    modelsDirectory = pack.modelsDirectory,
                    iconFile = pack.voiceIconFiles[voice.id],
                )
            }
        }

        val ids = builtins.map { it.id } + packVoices.map { it.id }
        require(ids.distinct().size == ids.size) { "Duplicate voice ID" }
        voices = builtins + packVoices

        val defaultId = root.getString("default_voice")
        defaultVoice = builtins.firstOrNull { it.id == defaultId } ?: builtins.first()
    }

    fun resolve(id: String?): Voice = voices.firstOrNull { it.id == id } ?: defaultVoice

    companion object {
        fun namespaced(packId: String, voiceId: String): String = "$packId:$voiceId"
    }
}
