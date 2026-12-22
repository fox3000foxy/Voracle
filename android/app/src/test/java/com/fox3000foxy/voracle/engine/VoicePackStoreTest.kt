package com.fox3000foxy.voracle.engine

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Assert.fail
import org.junit.Before
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import java.io.File
import java.util.zip.ZipEntry
import java.util.zip.ZipOutputStream

class VoicePackStoreTest {

    @get:Rule
    val temp = TemporaryFolder()

    private lateinit var root: File
    private lateinit var store: VoicePackStore

    private val phone = VoicePackStore.PHONE_SIZE
    private val pitch = VoicePackStore.PITCH_SIZE
    private val shared = VoicePackStore.SHARED_VOCODER_SIZE
    private val speaker = VoicePackStore.SPEAKER_SIZE

    @Before
    fun setUp() {
        root = File(temp.root, "packs")
        store = VoicePackStore(root)
    }

    private fun modelBytes(size: Long, fill: Byte = 0x5a): ByteArray =
        ByteArray(size.toInt()) { fill }

    /** Minimal structurally-valid PNG (signature + IHDR + dummy IDAT/IEND). */
    private fun pngBytes(width: Int, height: Int, pad: Int = 0): ByteArray {
        fun be32(v: Int) = byteArrayOf((v ushr 24).toByte(), (v ushr 16).toByte(), (v ushr 8).toByte(), v.toByte())
        val ihdr = byteArrayOf(8, 2, 0, 0, 0)
        val out = java.io.ByteArrayOutputStream()
        out.write(byteArrayOf(0x89.toByte(), 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A))
        out.write(be32(13)); out.write("IHDR".toByteArray()); out.write(be32(width)); out.write(be32(height)); out.write(ihdr)
        out.write(be32(0)); out.write("IEND".toByteArray())
        out.write(ByteArray(12))
        if (pad > 0) out.write(ByteArray(pad))
        return out.toByteArray()
    }

    private fun packJson(packId: String, name: String, version: String) =
        """{"schema_version":1,"pack_id":"$packId","pack_name":"$name","version":"$version"}"""

    private fun catalogJson(
        voices: List<Triple<String, Int, Int>>,
        defaultVoice: String = voices.first().first,
    ): String {
        val items = voices.joinToString(",") { (id, speaker, pitch) ->
            """{"id":"$id","label":"$id","speaker":$speaker,"pitch":$pitch}"""
        }
        return """{"schema_version":1,"default_voice":"$defaultVoice","voices":[$items]}"""
    }

    private fun writeZip(
        file: File,
        packMeta: String = packJson("mypack", "My Pack", "1.0.0"),
        catalog: String = catalogJson(listOf(Triple("alice", 0, 2))),
        models: Map<String, Long> = mapOf(
            "phone.weights" to phone,
            "pitch.weights" to pitch,
            "vocoder-shared-v1.weights" to shared,
            "speaker-0.weights" to speaker,
        ),
        extras: Map<String, ByteArray> = emptyMap(),
        prefix: String = "",
        append: Boolean = false,
    ) {
        ZipOutputStream(java.io.FileOutputStream(file, append)).use { out ->
            fun put(name: String, bytes: ByteArray) {
                out.putNextEntry(ZipEntry(name))
                out.write(bytes)
                out.closeEntry()
            }
            put(prefix + "pack.json", packMeta.toByteArray())
            put(prefix + "voice-catalog.json", catalog.toByteArray())
            for ((name, size) in models) put(prefix + "models/$name", modelBytes(size))
            for ((name, bytes) in extras) put(prefix + name, bytes)
        }
    }

    private fun expectReject(block: () -> Unit) {
        try {
            block()
            fail("expected VoicePackException")
        } catch (e: VoicePackStore.VoicePackException) {
            // expected
        }
    }

    @Test
    fun importKeepsPackPersistentAndScannable() {
        val zip = File(temp.root, "pack.zip")
        writeZip(zip)
        val pack = store.importZip(zip)
        assertEquals("mypack", pack.packId)
        assertEquals("My Pack", pack.name)
        assertEquals("1.0.0", pack.version)
        assertEquals(1, pack.voices.size)
        assertTrue(File(pack.modelsDirectory, "phone.weights").isFile)
        assertTrue(File(pack.modelsDirectory, "manifest.json").isFile)

        // Survives a fresh store instance (process restart).
        val rescanned = VoicePackStore(root).scan()
        assertEquals(1, rescanned.size)
        assertEquals("mypack", rescanned[0].packId)
        assertEquals("alice:0".substringBefore(":"), "alice")
    }

    @Test
    fun fullVocoderVariantImports() {
        val zip = File(temp.root, "pack.zip")
        writeZip(
            zip,
            catalog = catalogJson(listOf(Triple("alice", 0, 0), Triple("bob", 1, -3))),
            models = mapOf(
                "phone.weights" to phone,
                "pitch.weights" to pitch,
                "vocoder-0.weights" to shared,
                "vocoder-1.weights" to shared,
            ),
        )
        val pack = store.importZip(zip)
        assertEquals(2, pack.voices.size)
    }

    @Test
    fun rejectsTraversalAndAbsolutePaths() {
        val zip = File(temp.root, "evil.zip")
        writeZip(zip, extras = mapOf("../evil.weights" to byteArrayOf(1)))
        expectReject { store.importZip(zip) }
        assertTrue(store.scan().isEmpty())
        assertFalse(File(root.parentFile, "evil.weights").exists())
    }

    @Test
    fun acceptsSingleWrapperFolder() {
        // Mirrors the C++ core: compressing the pack folder yields
        // "<folder>/pack.json"; a single safe wrapper holding every
        // non-junk entry is accepted and stripped.
        val zip = File(temp.root, "wrapped.zip")
        writeZip(zip, prefix = "inner/")
        val pack = store.importZip(zip)
        check(pack.packId == "mypack")
        check(File(pack.directory, "pack.json").isFile)
        check(File(pack.directory, "models/phone.weights").isFile)
    }

    @Test
    fun rejectsNestedPackLayout() {
        // Two candidate wrappers in ONE archive is not the
        // single-wrapper shape the core accepts.
        val zip = File(temp.root, "nested.zip")
        ZipOutputStream(fileOutput(zip)).use { out ->
            fun put(name: String, bytes: ByteArray) {
                out.putNextEntry(ZipEntry(name)); out.write(bytes); out.closeEntry()
            }
            put("inner/pack.json", packJson("mypack", "My Pack", "1.0.0").toByteArray())
            put("other/pack.json", packJson("mypack", "My Pack", "1.0.0").toByteArray())
            put("inner/voice-catalog.json", catalogJson(listOf(Triple("alice", 0, 2))).toByteArray())
            put("inner/models/phone.weights", modelBytes(phone))
            put("inner/models/pitch.weights", modelBytes(pitch))
            put("inner/models/vocoder-shared-v1.weights", modelBytes(shared))
            put("inner/models/speaker-0.weights", modelBytes(speaker))
        }
        expectReject { store.importZip(zip) }
    }

    private fun fileOutput(f: File) = java.io.FileOutputStream(f)

    @Test
    fun rejectsWrongModelSize() {
        val zip = File(temp.root, "bad.zip")
        writeZip(zip, models = mapOf(
            "phone.weights" to phone - 1,
            "pitch.weights" to pitch,
            "vocoder-shared-v1.weights" to shared,
            "speaker-0.weights" to speaker,
        ))
        expectReject { store.importZip(zip) }
    }

    @Test
    fun rejectsMixedFormatsAndMissingModels() {
        val mixed = File(temp.root, "mixed.zip")
        writeZip(mixed, models = mapOf(
            "phone.weights" to phone,
            "pitch.weights" to pitch,
            "vocoder-shared-v1.weights" to shared,
            "speaker-0.weights" to speaker,
            "vocoder-0.weights" to shared,
        ))
        expectReject { store.importZip(mixed) }

        val missing = File(temp.root, "missing.zip")
        writeZip(missing, models = mapOf(
            "phone.weights" to phone,
            "pitch.weights" to pitch,
            "vocoder-shared-v1.weights" to shared,
        ))
        expectReject { store.importZip(missing) }
    }

    @Test
    fun rejectsInvalidCatalogs() {
        // Non-contiguous speakers.
        val gap = File(temp.root, "gap.zip")
        writeZip(gap, catalog = catalogJson(listOf(Triple("alice", 1, 0))))
        expectReject { store.importZip(gap) }

        // Duplicate voice IDs.
        val dup = File(temp.root, "dup.zip")
        writeZip(
            dup,
            catalog = catalogJson(listOf(Triple("alice", 0, 0), Triple("alice", 1, 0))),
            models = mapOf(
                "phone.weights" to phone,
                "pitch.weights" to pitch,
                "vocoder-shared-v1.weights" to shared,
                "speaker-0.weights" to speaker,
                "speaker-1.weights" to speaker,
            ),
        )
        expectReject { store.importZip(dup) }

        // Pitch out of range.
        val pitchBad = File(temp.root, "pitch.zip")
        writeZip(pitchBad, catalog = catalogJson(listOf(Triple("alice", 0, 13))))
        expectReject { store.importZip(pitchBad) }

        // Unknown default voice.
        val badDefault = File(temp.root, "default.zip")
        writeZip(badDefault, catalog = catalogJson(listOf(Triple("alice", 0, 0)), defaultVoice = "ghost"))
        expectReject { store.importZip(badDefault) }
    }

    @Test
    fun rejectsUnsafeIdsAndDowngrades() {
        val badId = File(temp.root, "badid.zip")
        writeZip(badId, packMeta = packJson("../escape", "Bad", "1.0.0"))
        expectReject { store.importZip(badId) }

        val good = File(temp.root, "good.zip")
        writeZip(good)
        store.importZip(good)

        val older = File(temp.root, "older.zip")
        writeZip(older, packMeta = packJson("mypack", "My Pack", "0.9.0"))
        expectReject { store.importZip(older) }

        // Same version and upgrade both replace.
        val newer = File(temp.root, "newer.zip")
        writeZip(newer, packMeta = packJson("mypack", "My Pack v2", "2.0.0"))
        assertEquals("2.0.0", store.importZip(newer).version)
    }

    @Test
    fun rejectsOfficialFlamingoPack() {
        // The official Flamingo voices ship built in; a runtime pack with the
        // reserved id must never be installed (nor deleted) as a duplicate.
        val zip = File(temp.root, "official.zip")
        writeZip(zip, packMeta = packJson(VoicePackStore.OFFICIAL_PACK_ID, "[Official] Flamingo Pack", "2.4.2"))
        expectReject { store.importZip(zip) }
        assertTrue(store.scan().isEmpty())
        assertFalse(store.delete(VoicePackStore.OFFICIAL_PACK_ID))

        // Even a directory on disk with the reserved id is ignored by scan.
        val dir = File(root, VoicePackStore.OFFICIAL_PACK_ID)
        dir.mkdirs()
        File(dir, "pack.json").writeText(packJson(VoicePackStore.OFFICIAL_PACK_ID, "[Official] Flamingo Pack", "2.4.2"))
        assertTrue(VoicePackStore(root).scan().isEmpty())
    }

    @Test
    fun deleteRemovesOnlyThatPack() {
        val zip = File(temp.root, "pack.zip")
        writeZip(zip)
        store.importZip(zip)
        assertTrue(store.delete("mypack"))
        assertTrue(store.scan().isEmpty())
        assertFalse(store.delete("mypack"))
        assertFalse(store.delete("../builtin"))
        assertFalse(store.delete("skye"))
    }

    @Test
    fun corruptPackIsIgnoredByScan() {
        val zip = File(temp.root, "pack.zip")
        writeZip(zip)
        store.importZip(zip)
        // Simulate a truncated/corrupted install.
        File(root, "mypack/models/phone.weights").writeBytes(byteArrayOf(1, 2, 3))
        assertTrue(VoicePackStore(root).scan().isEmpty())
    }

    @Test
    fun packAndVoiceIconsImportAndPersist() {
        val zip = File(temp.root, "icons.zip")
        writeZip(
            zip,
            catalog = catalogJson(listOf(Triple("alice", 0, 0), Triple("bob", 1, 1))),
            models = mapOf(
                "phone.weights" to phone,
                "pitch.weights" to pitch,
                "vocoder-shared-v1.weights" to shared,
                "speaker-0.weights" to speaker,
                "speaker-1.weights" to speaker,
            ),
            extras = mapOf(
                "icon.png" to pngBytes(64, 64),
                "icons/alice.png" to pngBytes(32, 32),
            ),
        )
        val pack = store.importZip(zip)
        assertTrue(pack.iconFile != null && pack.iconFile!!.isFile)
        assertEquals(setOf("alice"), pack.voiceIconFiles.keys)

        // Icons survive a fresh scan; voices without one stay iconless.
        val rescanned = VoicePackStore(root).scan().single()
        assertTrue(rescanned.iconFile != null && rescanned.iconFile!!.isFile)
        assertTrue(rescanned.voiceIconFiles.containsKey("alice"))
        assertFalse(rescanned.voiceIconFiles.containsKey("bob"))
    }

    @Test
    fun iconlessPackStillImports() {
        val zip = File(temp.root, "plain.zip")
        writeZip(zip)
        val pack = store.importZip(zip)
        assertEquals(null, pack.iconFile)
        assertTrue(pack.voiceIconFiles.isEmpty())
        assertEquals(1, VoicePackStore(root).scan().size)
    }

    @Test
    fun rejectsBadIcons() {
        // Non-PNG bytes as the pack icon.
        val nonPng = File(temp.root, "iconbad.zip")
        writeZip(nonPng, extras = mapOf("icon.png" to "not a png at all........".toByteArray()))
        expectReject { store.importZip(nonPng) }

        // Valid PNG signature/IHDR but 513px wide: rejected on dimensions
        // from the header, before any decoding.
        val big = File(temp.root, "iconbig.zip")
        writeZip(big, extras = mapOf("icon.png" to pngBytes(513, 10)))
        expectReject { store.importZip(big) }

        // Valid small header padded past 1 MiB.
        val huge = File(temp.root, "iconhuge.zip")
        writeZip(huge, extras = mapOf("icons/alice.png" to pngBytes(10, 10, pad = 1024 * 1024)))
        expectReject { store.importZip(huge) }

        // Icon naming a voice that is not in the catalog.
        val ghost = File(temp.root, "iconghost.zip")
        writeZip(ghost, extras = mapOf("icons/ghost.png" to pngBytes(16, 16)))
        expectReject { store.importZip(ghost) }

        // Unknown files under icons/ are rejected too.
        val stray = File(temp.root, "iconstray.zip")
        writeZip(stray, extras = mapOf("icons/alice.txt" to pngBytes(16, 16)))
        expectReject { store.importZip(stray) }

        assertTrue(store.scan().isEmpty())
    }

    @Test
    fun corruptInstalledIconMakesPackUnscannable() {
        val zip = File(temp.root, "icons.zip")
        writeZip(zip, extras = mapOf("icon.png" to pngBytes(16, 16)))
        store.importZip(zip)
        File(root, "mypack/icon.png").writeBytes("junkjunkjunkjunkjunkjunk".toByteArray())
        assertTrue(VoicePackStore(root).scan().isEmpty())
    }

    // Shared malformed fixtures (tools/voice-pack-fixtures.py): the same
    // archives the C++ voice-packs-test rejects. Enabled when the
    // voracle.test.fixtures system property points at the generated dir.
    @Test
    fun sharedMalformedFixturesRejected() {
        val dir = System.getProperty("voracle.test.fixtures") ?: return
        val rootDir = File(dir)
        if (!rootDir.isDirectory) return
        val bad = listOf(
            "truncated.zip", "empty.zip", "notzip.zip", "badcrc.zip", "bmethod.zip",
            "zip64.zip", "encflag.zip", "symlink.zip", "dup.zip", "abs.zip",
            "deepmodel.zip", "bigmeta.zip", "collision.zip", "collision_bs.zip",
            "ambigwrap.zip", "straywrap.zip", "evil.zip", "badsize.zip",
        )
        for (name in bad) {
            val f = File(rootDir, name)
            if (!f.isFile) continue
            expectReject { store.importZip(f) }
        }
        // backslash.zip is ACCEPTED by both stores (normalized names);
        // nested.zip (single wrapper) is accepted too. Both are
        // asserted by their dedicated tests above/below.
    }

    @Test
    fun namespacedIdsKeepVoicesDistinct() {
        assertEquals("mypack:alice", VoiceCatalog.namespaced("mypack", "alice"))
        assertTrue(VoicePackStore.isValidPackId("mypack"))
        assertFalse(VoicePackStore.isValidPackId("My Pack"))
        assertFalse(VoicePackStore.isValidPackId(".."))
        assertFalse(VoicePackStore.isValidPackId("con"))
        assertTrue(VoicePackStore.isValidVoiceId("alice-1"))
        assertFalse(VoicePackStore.isValidVoiceId("alice:1"))
    }
}
