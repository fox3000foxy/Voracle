// VoiceMaude — Beatrice 20k voice registry (Android integration owned).
//
// The 15 FR multispeaker voices from
// /partitions/donnees/beatrice-fr-multispeaker (export
// paraphernalia_data_00020000, speaker order = voice.N in the .toml,
// pitch defaults = pitch-manifest.json). Engine ids are prefixed "b20_"
// so the shared backend key "selectedVoiceId" routes them to the Beatrice
// rc.0 backend (ConversionService.isBeatriceVoice) instead of MeanVC2.
// No non-multispeaker assets or references: this set only.

package com.fox3000foxy.voracle.engine

object BeatriceVoices {
    const val PREFIX = "b20_"
    const val BACKEND_LABEL = "Beatrice 20k (FR multispeaker)"

    /** Display names; order matches BeatriceAdapter.SPEAKER_ORDER. */
    private val NAMES: Map<String, String> = mapOf(
        "axel" to "Axel",
        "harper" to "Harper",
        "justus" to "Justus",
        "lina" to "Lina",
        "maelle" to "Maëlle",
        "malo" to "Malo",
        "noe" to "Noé",
        "quinn" to "Quinn",
        "sebastien" to "Sébastien",
        "siwis" to "Siwis",
        "skye" to "Skye",
        "solara" to "Solara",
        "tom" to "Tom",
        "tristan" to "Tristan",
        "zoe" to "Zoé",
    )

    /** Engine ids ("b20_<voice>"), same order as the .toml speaker index. */
    val IDS: List<String> = BeatriceAdapter.SPEAKER_ORDER.map { PREFIX + it }

    fun displayName(engineId: String): String {
        val raw = engineId.removePrefix(PREFIX)
        return NAMES[raw] ?: raw.replaceFirstChar { it.uppercase() }
    }

    fun rawVoiceId(engineId: String): String = engineId.removePrefix(PREFIX)
}
