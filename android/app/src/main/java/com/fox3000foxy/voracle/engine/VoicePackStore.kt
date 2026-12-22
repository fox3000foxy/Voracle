package com.fox3000foxy.voracle.engine

import org.json.JSONObject
import java.io.File
import java.security.MessageDigest
import java.util.UUID
import java.util.zip.ZipEntry
import java.util.zip.ZipFile

/**
 * Persistent runtime voice packs: validated ZIP imports stored under [root],
 * one directory per pack (`<root>/<pack_id>/models/...`).
 *
 * Pure JVM (no Android APIs) so the import/scan rules can be exercised by
 * desktop JVM tests. Strict rules: exact model file set with exact sizes,
 * contiguous speaker indices, integer pitch in -12..12, unique voice IDs,
 * safe ZIP entry names.
 *
 * A pack may also carry an optional `icon.png` (pack icon) and one optional
 * `icons/<voice_id>.png` per voice. Icons are PNG only, at most
 * [MAX_ICON_BYTES] bytes and [MAX_ICON_DIMENSION] px per side; the actual
 * PNG header dimensions are checked before any bytes are decoded. Iconless
 * packs remain valid and render with a generic fallback.
 */
class VoicePackStore(
    private val root: File,
    /** Localized error formatter from Android string resources; tests inject a plain fallback. */
    private val formatError: (Int, Array<out Any>) -> String = { id, args -> "error#$id" },
) {

    class VoicePackException(message: String) : Exception(message)

    data class Voice(val id: String, val label: String, val speaker: Int, val pitch: Int)

    data class Pack(
        val packId: String,
        val name: String,
        val version: String,
        val voices: List<Voice>,
        val directory: File,
        val modelsDirectory: File,
        val defaultVoiceId: String,
        /** Installed `icon.png`, or null for an iconless pack. */
        val iconFile: File? = null,
        /** Installed `icons/<voice_id>.png` files by un-namespaced voice id. */
        val voiceIconFiles: Map<String, File> = emptyMap(),
    )

    private fun fail(message: String): Nothing = throw VoicePackException(message)
    private fun fail(resId: Int, vararg args: Any): Nothing = fail(formatError(resId, args))

    private fun req(condition: Boolean, message: String) {
        if (!condition) fail(message)
    }
    private fun req(condition: Boolean, resId: Int, vararg args: Any) {
        if (!condition) fail(resId, *args)
    }

    // ---------- limits ----------

    companion object {
        /**
         * The official Flamingo voices ship built in (see
         * docs/voice-packs.md). A runtime pack with this id would only
         * duplicate them, so it is refused at import, scan and delete
         * time; the canonical runtime ZIP is converted from the pinned
         * official pack with tools/official-flamingo-pack.py.
         */
        const val OFFICIAL_PACK_ID = "official-flamingo"

        const val MAX_TOTAL_UNCOMPRESSED = 2L * 1024 * 1024 * 1024
        const val MAX_ENTRIES = 4096
        const val MAX_METADATA_BYTES = 16L * 1024 * 1024

        /** Optional pack/voice icons: PNG only, size- and dimension-capped. */
        const val MAX_ICON_BYTES = 1024L * 1024
        const val MAX_ICON_DIMENSION = 512

        // Exact native layout sizes for the Beatrice native weights.
        const val PHONE_SIZE = 14541440L
        const val PITCH_SIZE = 7019116L
        const val SHARED_VOCODER_SIZE = 17465356L
        const val SPEAKER_SIZE = 1573888L

        private val PACK_ID_REGEX = Regex("[a-z0-9][a-z0-9._-]*")
        private val VOICE_ID_REGEX = Regex("[A-Za-z0-9][A-Za-z0-9._-]*")
        private val VERSION_REGEX = Regex("[0-9]+\\.[0-9]+\\.[0-9]+")
        private val RESERVED_FIRST_SEGMENTS = setOf("con", "prn", "aux", "nul") +
            (1..9).map { "com$it" } + (1..9).map { "lpt$it" }

        fun isValidPackId(id: String): Boolean =
            id.length in 1..64 && PACK_ID_REGEX.matches(id) &&
                (id.last() in 'a'..'z' || id.last() in '0'..'9') && ".." !in id &&
                id.substringBefore('.') !in RESERVED_FIRST_SEGMENTS

        fun isValidVoiceId(id: String): Boolean =
            id.length in 1..64 && VOICE_ID_REGEX.matches(id) &&
                (id.last() in 'a'..'z' || id.last() in 'A'..'Z' || id.last() in '0'..'9') &&
                ".." !in id
    }

    // ---------- JSON validation ----------

    private fun reqInt(obj: JSONObject, key: String, resId: Int): Int {
        return when (val v = obj.opt(key)) {
            is Int -> v
            is Long -> if (v in Int.MIN_VALUE.toLong()..Int.MAX_VALUE.toLong()) v.toInt() else fail(resId)
            else -> fail(resId)
        }
    }

    private fun reqString(obj: JSONObject, key: String, resId: Int): String {
        val v = obj.opt(key)
        return if (v is String) v else fail(resId)
    }

    private fun reqCleanText(value: String, resId: Int, maxLength: Int) {
        req(value.isNotBlank() && value.length <= maxLength && value.none { it.code < 32 }, resId)
    }

    /** Returns Triple(packId, packName, version). */
    private fun parsePackMetadata(text: String): Triple<String, String, String> {
        val obj = try {
            JSONObject(text)
        } catch (e: Exception) {
            fail(com.fox3000foxy.voracle.R.string.err_invalid_pack_json, e.message ?: "")
        }
        req(reqInt(obj, "schema_version", com.fox3000foxy.voracle.R.string.err_invalid_pack_schema) == 1, com.fox3000foxy.voracle.R.string.err_invalid_pack_schema)
        val packId = reqString(obj, "pack_id", com.fox3000foxy.voracle.R.string.err_invalid_pack_id)
        req(isValidPackId(packId), com.fox3000foxy.voracle.R.string.err_invalid_pack_id)
        val name = reqString(obj, "pack_name", com.fox3000foxy.voracle.R.string.err_invalid_pack_name)
        reqCleanText(name, com.fox3000foxy.voracle.R.string.err_invalid_pack_name, 128)
        val version = reqString(obj, "version", com.fox3000foxy.voracle.R.string.err_invalid_version)
        req(VERSION_REGEX.matches(version), com.fox3000foxy.voracle.R.string.err_invalid_version)
        return Triple(packId, name, version)
    }

    /** Returns Pair(defaultVoiceId, voices). */
    private fun parseCatalog(text: String): Pair<String, List<Voice>> {
        val obj = try {
            JSONObject(text)
        } catch (e: Exception) {
            fail(com.fox3000foxy.voracle.R.string.err_invalid_catalog_file, e.message ?: "")
        }
        req(reqInt(obj, "schema_version", com.fox3000foxy.voracle.R.string.err_invalid_catalog) == 1, com.fox3000foxy.voracle.R.string.err_invalid_catalog)
        val array = obj.optJSONArray("voices") ?: fail(com.fox3000foxy.voracle.R.string.err_invalid_catalog)
        req(array.length() >= 1, com.fox3000foxy.voracle.R.string.err_invalid_catalog)
        val voices = ArrayList<Voice>(array.length())
        for (i in 0 until array.length()) {
            val v = array.optJSONObject(i) ?: fail(com.fox3000foxy.voracle.R.string.err_invalid_catalog)
            val id = reqString(v, "id", com.fox3000foxy.voracle.R.string.err_invalid_voice_id)
            req(isValidVoiceId(id), com.fox3000foxy.voracle.R.string.err_invalid_voice_id)
            val label = reqString(v, "label", com.fox3000foxy.voracle.R.string.err_invalid_voice_label)
            reqCleanText(label, com.fox3000foxy.voracle.R.string.err_invalid_voice_label, 256)
            val speaker = reqInt(v, "speaker", com.fox3000foxy.voracle.R.string.err_invalid_speaker)
            val pitch = reqInt(v, "pitch", com.fox3000foxy.voracle.R.string.err_invalid_pitch)
            req(pitch in -12..12, com.fox3000foxy.voracle.R.string.err_invalid_pitch)
            voices += Voice(id, label, speaker, pitch)
        }
        req(voices.map { it.id }.distinct().size == voices.size, com.fox3000foxy.voracle.R.string.err_duplicate_voice_id)
        req(voices.map { it.speaker }.sorted() == voices.indices.toList(), com.fox3000foxy.voracle.R.string.err_speakers_contiguous)
        val defaultVoice = reqString(obj, "default_voice", com.fox3000foxy.voracle.R.string.err_invalid_default_voice)
        req(voices.any { it.id == defaultVoice }, com.fox3000foxy.voracle.R.string.err_invalid_default_voice)
        return defaultVoice to voices
    }

    private fun expectedModels(files: Set<String>, voiceCount: Int): Map<String, Long> {
        val result = linkedMapOf("phone.weights" to PHONE_SIZE, "pitch.weights" to PITCH_SIZE)
        if ("vocoder-shared-v1.weights" in files) {
            result["vocoder-shared-v1.weights"] = SHARED_VOCODER_SIZE
            for (i in 0 until voiceCount) result["speaker-$i.weights"] = SPEAKER_SIZE
        } else {
            for (i in 0 until voiceCount) result["vocoder-$i.weights"] = SHARED_VOCODER_SIZE
        }
        req(files == result.keys, com.fox3000foxy.voracle.R.string.err_unexpected_models)
        return result
    }

    private fun compareVersions(a: String, b: String): Int {
        val pa = a.split('.').map { it.toInt() }
        val pb = b.split('.').map { it.toInt() }
        for (i in 0..2) {
            if (pa[i] != pb[i]) return pa[i].compareTo(pb[i])
        }
        return 0
    }

    // ---------- reading ----------

    private fun readBounded(file: File, label: String): ByteArray {
        req(file.isFile, com.fox3000foxy.voracle.R.string.err_missing_file, label)
        req(file.length() <= MAX_METADATA_BYTES, com.fox3000foxy.voracle.R.string.err_file_too_large, label)
        return file.readBytes()
    }

    private fun readEntryBounded(zip: ZipFile, entry: ZipEntry, label: String, maxBytes: Long = MAX_METADATA_BYTES): ByteArray {
        if (entry.size > maxBytes) fail(com.fox3000foxy.voracle.R.string.err_file_too_large, label)
        val out = java.io.ByteArrayOutputStream()
        val crc = java.util.zip.CRC32()
        zip.getInputStream(entry).use { input ->
            val buffer = ByteArray(64 * 1024)
            while (true) {
                val n = input.read(buffer)
                if (n < 0) break
                crc.update(buffer, 0, n)
                out.write(buffer, 0, n)
                if (out.size() > maxBytes) fail(com.fox3000foxy.voracle.R.string.err_file_too_large, label)
            }
        }
        // ZipInputStream/ZipFile do not verify CRC on sequential reads;
        // the C++ core rejects bad CRCs, so verify explicitly here.
        if (entry.crc >= 0 && crc.value != entry.crc)
            fail(com.fox3000foxy.voracle.R.string.err_invalid_zip_file, label)
        return out.toByteArray()
    }

    // ---------- icon validation ----------

    /**
     * Validates a PNG icon without decoding it: signature, IHDR chunk and
     * pixel dimensions (1..[MAX_ICON_DIMENSION] per side) are parsed from
     * the header bytes only, so an oversized image is rejected before any
     * decoder sees the data. Returns width to height.
     */
    private fun pngDimensions(bytes: ByteArray, label: String): Pair<Int, Int> {
        req(bytes.size >= 24, com.fox3000foxy.voracle.R.string.err_invalid_png_icon, label)
        req(bytes[0].toInt() and 0xFF == 0x89 && bytes[1].toInt() == 0x50 &&
            bytes[2].toInt() == 0x4E && bytes[3].toInt() == 0x47 &&
            bytes[4].toInt() == 0x0D && bytes[5].toInt() == 0x0A &&
            bytes[6].toInt() == 0x1A && bytes[7].toInt() == 0x0A,
            com.fox3000foxy.voracle.R.string.err_invalid_png_icon, label)
        req(bytes[12].toInt() == 0x49 && bytes[13].toInt() == 0x48 &&
            bytes[14].toInt() == 0x44 && bytes[15].toInt() == 0x52,
            com.fox3000foxy.voracle.R.string.err_invalid_png_icon, label)
        fun be32(offset: Int): Long =
            ((bytes[offset].toLong() and 0xFF) shl 24) or
                ((bytes[offset + 1].toLong() and 0xFF) shl 16) or
                ((bytes[offset + 2].toLong() and 0xFF) shl 8) or
                (bytes[offset + 3].toLong() and 0xFF)
        val width = be32(16)
        val height = be32(20)
        req(width in 1..MAX_ICON_DIMENSION.toLong() && height in 1..MAX_ICON_DIMENSION.toLong(),
            com.fox3000foxy.voracle.R.string.err_png_too_large, label)
        return width.toInt() to height.toInt()
    }

    private fun validateIconBytes(bytes: ByteArray, label: String) {
        req(bytes.size <= MAX_ICON_BYTES, com.fox3000foxy.voracle.R.string.err_png_too_large, label)
        pngDimensions(bytes, label)
    }

    private fun validateInstalledIcon(file: File, label: String): File {
        req(file.isFile, com.fox3000foxy.voracle.R.string.err_missing_icon, label)
        req(file.length() in 1..MAX_ICON_BYTES, com.fox3000foxy.voracle.R.string.err_png_too_large, label)
        validateIconBytes(file.readBytes(), label)
        return file
    }

    private fun isSafeEntryName(name: String): Boolean {
        if (name.isEmpty() || name.startsWith("/") || name.any { it.code < 32 }) return false
        // Backslashes are normalized to '/' by the caller before this
        // check (Windows archivers), so a remaining '\' is unsafe.
        if ('\\' in name || ':' in name) return false
        return name.split('/').none { it == ".." }
    }

    // Entry names as stored keys: backslashes become '/', leading "./"
    // segments are stripped (same canonicalization as the C++ core).
    private fun canonicalEntryName(rawName: String): String {
        var name = rawName.replace('\\', '/')
        while (name.startsWith("./")) name = name.substring(2)
        return name
    }

    private fun isJunkEntry(name: String): Boolean =
        name.startsWith("__MACOSX/") || name == ".DS_Store" || name.endsWith("/.DS_Store")

    // The single wrapper candidate, when the layout matches the core's
    // rule (exactly one safe first segment carrying a pack.json, all
    // non-junk entries underneath it). Empty string = no wrapper.
    private fun detectWrapperPrefix(entries: Map<String, ZipEntry>): String {
        if (entries.containsKey("pack.json")) return ""
        val wrappers = HashSet<String>()
        for (name in entries.keys) {
            val slash = name.indexOf('/')
            if (slash <= 0) continue
            if (name.substring(slash + 1) != "pack.json") continue
            val comp = name.substring(0, slash)
            if (isSafeEntryName(comp)) wrappers.add(comp)
        }
        if (wrappers.size != 1) return ""
        val prefix = wrappers.single() + "/"
        for (name in entries.keys) {
            if (isJunkEntry(name)) continue
            if (!name.startsWith(prefix)) return ""
        }
        return prefix
    }

    // A directory entry is a plausible wrapper folder when it is a
    // single safe path segment with no pack.json at its root yet seen.
    // The strict single-wrapper/all-under rule is enforced afterwards
    // by detectWrapperPrefix() over the collected entries; this only
    // keeps the directory allow-list from rejecting the wrapper early.
    private fun looksLikeWrapperDir(dir: String): Boolean =
        '/' !in dir && isSafeEntryName(dir)

    // ---------- scan / load ----------

    fun scan(): List<Pack> {
        root.mkdirs()
        root.listFiles()?.forEach { child ->
            if (child.isDirectory && child.name.startsWith(".tmp-")) child.deleteRecursively()
        }
        val packs = ArrayList<Pack>()
        val dirs = root.listFiles()
            ?.filter { it.isDirectory && isValidPackId(it.name) }
            ?.sortedBy { it.name }
            .orEmpty()
        for (dir in dirs) {
            try {
                packs += loadPack(dir)
            } catch (e: Exception) {
                // An incomplete or corrupted pack must never break the app.
            }
        }
        return packs
    }

    private fun loadPack(directory: File): Pack {
        val (packId, name, version) =
            parsePackMetadata(readBounded(File(directory, "pack.json"), "pack.json").toString(Charsets.UTF_8))
        req(packId != OFFICIAL_PACK_ID, com.fox3000foxy.voracle.R.string.err_official_builtin)
        req(packId == directory.name, com.fox3000foxy.voracle.R.string.err_pack_dir_mismatch, directory.name)
        val (defaultVoiceId, voices) = parseCatalog(
            readBounded(File(directory, "voice-catalog.json"), "voice-catalog.json").toString(Charsets.UTF_8),
        )
        val modelsDirectory = File(directory, "models")
        val files = modelsDirectory.listFiles()
            ?.filter { it.isFile && it.name != "manifest.json" }
            ?.associate { it.name to it.length() }
            ?: fail(com.fox3000foxy.voracle.R.string.err_invalid_pack_layout, directory.name)
        val expected = expectedModels(files.keys, voices.size)
        for ((name, size) in expected) {
            req(files[name] == size, com.fox3000foxy.voracle.R.string.err_invalid_model, name)
        }
        // Optional icons: validated when present, absent entirely is fine.
        val iconFile = File(directory, "icon.png")
        if (iconFile.exists()) validateInstalledIcon(iconFile, "icon.png")
        val iconsDir = File(directory, "icons")
        val voiceIconFiles = sortedMapOf<String, File>()
        if (iconsDir.exists()) {
            req(iconsDir.isDirectory, com.fox3000foxy.voracle.R.string.err_invalid_icons_dir)
            val voiceIds = voices.map { it.id }.toSet()
            iconsDir.listFiles()?.forEach { child ->
                req(child.isFile && child.name.endsWith(".png"), com.fox3000foxy.voracle.R.string.err_unexpected_icon_entry, child.name)
                val voiceId = child.name.removeSuffix(".png")
                req(voiceId in voiceIds, com.fox3000foxy.voracle.R.string.err_icon_unknown_voice, child.name)
                voiceIconFiles[voiceId] = validateInstalledIcon(child, "icons/${child.name}")
            }
        }
        return Pack(packId, name, version, voices, directory, modelsDirectory, defaultVoiceId,
            if (iconFile.isFile) iconFile else null, voiceIconFiles)
    }

    // ---------- import ----------

    fun importZip(zipFile: File): Pack {
        req(zipFile.isFile, com.fox3000foxy.voracle.R.string.err_missing_zip)
        val zip = try {
            ZipFile(zipFile)
        } catch (e: Exception) {
            fail(com.fox3000foxy.voracle.R.string.err_invalid_zip_file, e.message ?: "")
        }
        zip.use { zf ->
            val rawEntries = zf.entries().toList()
            req(rawEntries.size <= MAX_ENTRIES, com.fox3000foxy.voracle.R.string.err_too_many_entries)

            // Normalize and safety-check every entry before extracting anything.
            val entries = LinkedHashMap<String, ZipEntry>()
            val seen = HashSet<String>()
            var totalUncompressed = 0L
            for (entry in rawEntries) {
                val rawName = entry.name
                if (rawName.endsWith("/") || rawName.endsWith("\\")) {
                    var dir = canonicalEntryName(rawName).trimEnd('/')
                    // Wrapper-folder directory entries are tolerated here
                    // and judged strictly by detectWrapperPrefix() below
                    // (single safe wrapper holding everything, or reject).
                    req(dir.isEmpty() || dir == "." || dir == "models" || dir == "icons" ||
                        looksLikeWrapperDir(dir),
                        com.fox3000foxy.voracle.R.string.err_unexpected_directory, rawName)
                    continue
                }
                var name = canonicalEntryName(rawName)
                req(isSafeEntryName(name), com.fox3000foxy.voracle.R.string.err_unsafe_zip_path, rawName)
                req(seen.add(name), com.fox3000foxy.voracle.R.string.err_duplicate_zip_entry, name)
                if (entry.size > 0) {
                    totalUncompressed += entry.size
                    req(totalUncompressed <= MAX_TOTAL_UNCOMPRESSED, com.fox3000foxy.voracle.R.string.err_pack_too_large)
                }
                if (isJunkEntry(name)) continue
                entries[name] = entry
            }

            // Single-wrapper tolerance, mirroring the C++ core: when no
            // root pack.json exists, accept exactly one safe wrapper
            // folder holding every non-junk entry (the shape Explorer/
            // Finder produce when compressing a pack folder), and strip
            // the prefix from all entry keys.
            val wrapper = detectWrapperPrefix(entries)
            if (wrapper.isNotEmpty()) {
                val stripped = LinkedHashMap<String, ZipEntry>()
                for ((key, entry) in entries) {
                    stripped[key.removePrefix(wrapper)] = entry
                }
                entries.clear()
                entries.putAll(stripped)
            }

            val packEntry = entries["pack.json"]
                ?: fail(com.fox3000foxy.voracle.R.string.err_missing_pack_json_root)
            val catalogEntry = entries["voice-catalog.json"]
                ?: fail(com.fox3000foxy.voracle.R.string.err_missing_catalog_root)
            val packBytes = readEntryBounded(zf, packEntry, "pack.json")
            val (packId, packName, version) =
                parsePackMetadata(packBytes.toString(Charsets.UTF_8))
            req(packId != OFFICIAL_PACK_ID,
                com.fox3000foxy.voracle.R.string.err_official_already_builtin)
            val catalogBytes = readEntryBounded(zf, catalogEntry, "voice-catalog.json")
            val (_, voices) = parseCatalog(catalogBytes.toString(Charsets.UTF_8))

            for (name in entries.keys) {
                if (name == "pack.json" || name == "voice-catalog.json" || name == "icon.png") continue
                if (name.startsWith("icons/")) {
                    val iconName = name.removePrefix("icons/")
                    req('/' !in iconName && iconName.endsWith(".png") &&
                        iconName.removeSuffix(".png") in voices.map { it.id }.toSet(),
                        com.fox3000foxy.voracle.R.string.err_unexpected_entry, name)
                    continue
                }
                req(name.startsWith("models/"), com.fox3000foxy.voracle.R.string.err_unexpected_entry, name)
            }
            // Optional icons: size-capped and PNG-header-checked before install.
            val iconBytes = entries["icon.png"]?.let { entry ->
                req(entry.size in 0..MAX_ICON_BYTES, com.fox3000foxy.voracle.R.string.err_png_too_large, "icon.png")
                readEntryBounded(zf, entry, "icon.png", MAX_ICON_BYTES).also { validateIconBytes(it, "icon.png") }
            }
            val voiceIconBytes = sortedMapOf<String, ByteArray>()
            for (voice in voices) {
                val entry = entries["icons/${voice.id}.png"] ?: continue
                req(entry.size in 0..MAX_ICON_BYTES, com.fox3000foxy.voracle.R.string.err_png_too_large, "icons/${voice.id}.png")
                val bytes = readEntryBounded(zf, entry, "icons/${voice.id}.png", MAX_ICON_BYTES)
                validateIconBytes(bytes, "icons/${voice.id}.png")
                voiceIconBytes[voice.id] = bytes
            }
            val modelNames = entries.keys
                .filter { it.startsWith("models/") }
                .map { it.removePrefix("models/") }
                .toSet()
            req(modelNames.none { '/' in it }, com.fox3000foxy.voracle.R.string.err_unexpected_entry, "models/")
            val expected = expectedModels(modelNames, voices.size)
            for ((fileName, size) in expected) {
                val entry = entries["models/$fileName"] ?: fail(com.fox3000foxy.voracle.R.string.err_missing_model, fileName)
                if (entry.size >= 0) req(entry.size == size, com.fox3000foxy.voracle.R.string.err_invalid_model, fileName)
            }

            root.mkdirs()
            val destination = File(root, packId)
            if (destination.isDirectory) {
                val existing = try {
                    loadPack(destination)
                } catch (e: Exception) {
                    null
                }
                if (existing != null) {
                    req(
                        compareVersions(version, existing.version) >= 0,
                        com.fox3000foxy.voracle.R.string.err_older_version, existing.version,
                    )
                }
            }

            val staging = File(root, ".tmp-$packId-${UUID.randomUUID().toString().take(8)}")
            try {
                val stagingModels = File(staging, "models")
                req(stagingModels.mkdirs(), com.fox3000foxy.voracle.R.string.err_create_staging_dir)
                val hashes = sortedMapOf<String, String>()
                val digest = MessageDigest.getInstance("SHA-256")
                fun hex(bytes: ByteArray) = bytes.joinToString("") { "%02x".format(it.toInt() and 255) }
                for ((fileName, size) in expected) {
                    val entry = entries["models/$fileName"]!!
                    val target = File(stagingModels, fileName)
                    digest.reset()
                    var written = 0L
                    zf.getInputStream(entry).use { input ->
                        java.security.DigestInputStream(input, digest).use { counted ->
                            target.outputStream().use { output ->
                                val buffer = ByteArray(64 * 1024)
                                while (true) {
                                    val n = counted.read(buffer)
                                    if (n < 0) break
                                    written += n
                                    if (written > size) fail(com.fox3000foxy.voracle.R.string.err_invalid_model, fileName)
                                    output.write(buffer, 0, n)
                                }
                            }
                        }
                    }
                    req(written == size, com.fox3000foxy.voracle.R.string.err_invalid_model, fileName)
                    // CRC32 is recomputed over the extracted bytes above via
                    // a second pass kept cheap: verify against the entry.
                    run {
                        val crc = java.util.zip.CRC32()
                        target.inputStream().use { tin ->
                            val b = ByteArray(64 * 1024)
                            while (true) { val n = tin.read(b); if (n < 0) break; crc.update(b, 0, n) }
                        }
                        if (entry.crc >= 0 && crc.value != entry.crc)
                            fail(com.fox3000foxy.voracle.R.string.err_invalid_zip_file, fileName)
                    }
                    hashes[fileName] = hex(digest.digest())
                }
                File(staging, "pack.json").writeBytes(packBytes)
                File(staging, "voice-catalog.json").writeBytes(catalogBytes)
                if (iconBytes != null) File(staging, "icon.png").writeBytes(iconBytes)
                if (voiceIconBytes.isNotEmpty()) {
                    val iconsDir = File(staging, "icons")
                    req(iconsDir.mkdirs(), com.fox3000foxy.voracle.R.string.err_create_staging_icons)
                    for ((voiceId, bytes) in voiceIconBytes)
                        File(iconsDir, "$voiceId.png").writeBytes(bytes)
                }
                File(stagingModels, "manifest.json").writeText(JSONObject(hashes).toString())

                val previous = File(root, ".old-$packId-${UUID.randomUUID().toString().take(8)}")
                if (destination.exists()) {
                    req(destination.renameTo(previous), com.fox3000foxy.voracle.R.string.err_cannot_replace_pack, packId)
                    try {
                        if (!staging.renameTo(destination)) fail(com.fox3000foxy.voracle.R.string.err_cannot_install_pack, packId)
                    } catch (t: Throwable) {
                        previous.renameTo(destination)
                        throw t
                    }
                    previous.deleteRecursively()
                } else {
                    req(staging.renameTo(destination), com.fox3000foxy.voracle.R.string.err_cannot_install_pack, packId)
                }
            } catch (t: Throwable) {
                staging.deleteRecursively()
                throw t
            }
            return loadPack(destination)
        }
    }

    // ---------- delete (custom packs only) ----------

    fun delete(packId: String): Boolean {
        if (!isValidPackId(packId) || packId == OFFICIAL_PACK_ID) return false
        val directory = File(root, packId)
        if (directory.canonicalFile.parentFile != root.canonicalFile) return false
        if (!directory.isDirectory) return false
        return directory.deleteRecursively()
    }
}
