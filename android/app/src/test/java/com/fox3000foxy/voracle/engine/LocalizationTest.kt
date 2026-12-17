package com.fox3000foxy.voracle.engine

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File
import javax.xml.parsers.DocumentBuilderFactory

/**
 * Locale coverage guardrails for all 16 shipped languages
 * (en fr de es it pt ru tr ar hi zh ja ko id th vi).
 *
 * The default (English) catalog is the fallback base: every localized
 * catalog must stay key-complete and placeholder-compatible, so an
 * unsupported device locale or a regional variant (fr-CA, pt-BR, zh-TW,
 * ar-EG, ...) resolves through Android's standard resource fallback to the
 * base language or English. Voice/pack labels come from pack metadata and
 * are intentionally absent here.
 */
class LocalizationTest {

    private val languages = listOf(
        "fr", "de", "es", "it", "pt", "ru", "tr", "ar",
        "hi", "zh", "ja", "ko", "id", "th", "vi"
    )

    private fun resDir(): File {
        var dir: File? = File(System.getProperty("user.dir"))
        repeat(6) {
            val candidate = File(dir, "app/src/main/res")
            if (candidate.isDirectory) return candidate
            val candidate2 = File(dir, "src/main/res")
            if (candidate2.isDirectory) return candidate2
            dir = dir?.parentFile
        }
        error("res directory not found from ${System.getProperty("user.dir")}")
    }

    private fun strings(file: File): LinkedHashMap<String, String> {
        val builder = DocumentBuilderFactory.newInstance().newDocumentBuilder()
        val doc = builder.parse(file)
        val nodes = doc.getElementsByTagName("string")
        val result = LinkedHashMap<String, String>()
        for (i in 0 until nodes.length) {
            val node = nodes.item(i)
            val name = node.attributes.getNamedItem("name").nodeValue
            result[name] = node.textContent
        }
        return result
    }

    private fun placeholders(text: String): List<String> =
        Regex("%\\d+\\\$[sd]|%\\d+\\\$[ds]").findAll(text).map { it.value }.sorted().toList()

    @Test
    fun allLanguageCatalogsMirrorEnglishKeysAndPlaceholders() {
        val res = resDir()
        val en = strings(File(res, "values/strings.xml"))
        for (lang in languages) {
            val file = File(res, "values-$lang/strings.xml")
            assertTrue("values-$lang/strings.xml must exist", file.isFile)
            val catalog = strings(file)
            assertEquals(
                "$lang catalog must cover every English key (English fallback base)",
                en.keys, catalog.keys
            )
            for ((key, enValue) in en) {
                assertTrue("empty English string: $key", enValue.isNotBlank())
                assertTrue("empty $lang string: $key", catalog[key].orEmpty().isNotBlank())
                assertEquals(
                    "format placeholders drift for $lang/$key",
                    placeholders(enValue), placeholders(catalog[key].orEmpty())
                )
            }
            // Brand name stays identical; everything else should actually translate.
            assertEquals("Voracle", catalog["app_name"])
            assertTrue(
                "$lang translation of virtual microphone missing",
                catalog["virtual_microphone"] != "Virtual microphone"
            )
        }
        assertTrue("English default must be the source strings", en["virtual_microphone"] == "Virtual microphone")
    }

    @Test
    fun localeConfigListsAllShippedLanguages() {
        val res = resDir()
        val text = File(res, "xml/locales_config.xml").readText()
        for (lang in listOf("en") + languages) {
            assertTrue(text.contains("android:name=\"$lang\""))
        }
    }
}
