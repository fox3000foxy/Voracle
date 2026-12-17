package com.fox3000foxy.voracle.engine

import android.content.Context
import org.json.JSONObject

class VoiceCatalog(context: Context) {
    data class Voice(val id: String, val label: String, val speaker: Int, val pitch: Int)
    private val root = JSONObject(context.assets.open("voice-catalog.json").bufferedReader().use { it.readText() })
    val voices = root.getJSONArray("voices").let { array ->
        List(array.length()) { i ->
            val v = array.getJSONObject(i)
            Voice(v.getString("id"), v.getString("label"), v.getInt("speaker"), v.getInt("pitch"))
        }
    }
    init {
        require(root.getInt("schema_version") == 1 && voices.isNotEmpty())
        require(voices.map { it.id }.distinct().size == voices.size)
        require(voices.map { it.speaker }.sorted() == voices.indices.toList())
        require(voices.all { it.pitch in -12..12 })
    }
    val defaultVoice = voices.firstOrNull { it.id == root.getString("default_voice") } ?: voices.first()
    fun resolve(id: String?) = voices.firstOrNull { it.id == id } ?: defaultVoice
}
