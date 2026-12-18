package com.fox3000foxy.voracle

import android.app.Activity
import android.app.AlertDialog
import android.content.Intent
import android.content.SharedPreferences
import android.os.Handler
import android.widget.Toast
import com.fox3000foxy.voracle.engine.VoiceCatalog
import com.fox3000foxy.voracle.engine.VoicePackStore
import java.io.File
import java.io.FileOutputStream
import java.io.IOException

/** Voice-pack import/delete extracted from MainActivity; file work runs off the UI thread. */
internal class PackActions(
    private val activity: Activity, private val settings: SharedPreferences, private val main: Handler,
) {
    private fun toast(resId: Int, vararg args: Any?) =
        Toast.makeText(activity, activity.getString(resId, *args), Toast.LENGTH_LONG).show()

    private fun newStore() = VoicePackStore(File(activity.filesDir, "voice-packs")) { id, args ->
        activity.getString(id, *args)
    }

    fun importVoicePack() {
        val picker = Intent(Intent.ACTION_OPEN_DOCUMENT).apply {
            addCategory(Intent.CATEGORY_OPENABLE); type = "application/zip"
        }
        try {
            @Suppress("DEPRECATION") activity.startActivityForResult(picker, IMPORT_PACK)
        } catch (failure: Exception) {
            Toast.makeText(activity, activity.getString(R.string.no_file_picker), Toast.LENGTH_SHORT).show()
        }
    }

    @Suppress("DEPRECATION")
    fun onActivityResult(code: Int, resultCode: Int, data: Intent?) {
        if (code != IMPORT_PACK || resultCode != Activity.RESULT_OK) return
        val uri = data?.data ?: return
        Thread({ // Copy off the UI thread: packs can be up to 2 GiB uncompressed.
            var tmp: File? = null
            try {
                tmp = File.createTempFile("pack-import-", ".zip", activity.cacheDir)
                val input = activity.contentResolver.openInputStream(uri)
                    ?: throw IOException(activity.getString(R.string.status_cannot_read_file))
                input.use { stream ->
                    FileOutputStream(tmp).use { out ->
                        val buffer = ByteArray(64 * 1024)
                        while (true) { val n = stream.read(buffer); if (n < 0) break; out.write(buffer, 0, n) }
                    }
                }
                val pack = newStore().importZip(tmp)
                EnginePreload.releaseIdlePreload(activity) // Fresh adapter needed before new voices resolve.
                main.post { restartActivity(); toast(R.string.imported_pack, pack.name) }
            } catch (failure: Exception) {
                val message = failure.message ?: failure.javaClass.simpleName
                main.post { toast(R.string.import_failed, message) }
            } finally { tmp?.delete() }
        }, "voracle-pack-import").start()
    }

    fun confirmDeletePack(pack: VoicePackStore.Pack) {
        AlertDialog.Builder(activity)
            .setTitle(activity.getString(R.string.delete_pack_title))
            .setMessage(activity.getString(R.string.delete_pack_message, pack.name))
            .setPositiveButton(activity.getString(R.string.delete)) { _, _ -> deleteVoicePack(pack) }
            .setNegativeButton(activity.getString(R.string.cancel), null).show()
    }

    private fun deleteVoicePack(pack: VoicePackStore.Pack) {
        Thread({
            val deleted = try { newStore().delete(pack.packId) } catch (failure: Exception) { false }
            if (deleted) {
                // Fall back to a built-in voice if the selection belonged to this pack.
                val selected = settings.getString("selectedVoiceId", null)
                if (selected != null && selected.startsWith(pack.packId + ":")) {
                    settings.edit().putString("selectedVoiceId", VoiceCatalog(activity).defaultVoice.id).apply()
                }
                EnginePreload.releaseIdlePreload(activity)
                main.post { restartActivity() }
            } else {
                main.post {
                    Toast.makeText(activity, activity.getString(R.string.could_not_delete_pack), Toast.LENGTH_SHORT).show()
                }
            }
        }, "voracle-pack-delete").start()
    }

    private fun restartActivity() {
        activity.finish(); activity.startActivity(Intent(activity, MainActivity::class.java))
    }

    companion object { const val IMPORT_PACK = 3 }
}
