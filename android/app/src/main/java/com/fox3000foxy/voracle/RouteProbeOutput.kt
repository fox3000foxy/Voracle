package com.fox3000foxy.voracle

import android.util.Log
import java.io.DataInputStream
import java.io.File
import java.io.FileInputStream
import java.io.IOException
import java.net.InetAddress
import java.net.ServerSocket
import java.net.Socket
import java.security.MessageDigest
import java.util.concurrent.ArrayBlockingQueue
import kotlin.math.roundToInt

/** Debug-only loopback PCM tap for the virtual-microphone route probe. */
internal class RouteProbeOutput private constructor(token: ByteArray) : AutoCloseable {
    private val server = ServerSocket(PORT, 1, InetAddress.getByName("127.0.0.1"))
    private val queue = ArrayBlockingQueue<ByteArray>(4)
    @Volatile private var peer: Socket? = null
    @Volatile private var authenticated = false
    private val worker = Thread({ write(token) }, "voracle-route-probe").apply {
        isDaemon = true
        start()
    }

    private fun write(token: ByteArray) {
        try {
            server.accept().use { connection ->
                peer = connection
                if (server.isClosed) return
                connection.soTimeout = 2000
                connection.tcpNoDelay = true
                val received = ByteArray(TOKEN_BYTES)
                DataInputStream(connection.getInputStream()).readFully(received)
                if (!MessageDigest.isEqual(token, received)) return
                Log.i("Voracle", "Virtual microphone probe connected")
                authenticated = true
                while (!Thread.currentThread().isInterrupted) {
                    connection.getOutputStream().write(queue.take())
                }
            }
        } catch (error: IOException) {
            if (!server.isClosed) Log.i("Voracle", "Virtual microphone probe disconnected")
        } catch (stopped: InterruptedException) {
            Thread.currentThread().interrupt()
        } finally {
            authenticated = false
        }
    }

    fun send(audio: FloatArray) {
        if (!authenticated || audio.isEmpty()) return
        val pcm = ByteArray(2 * audio.size)
        for (i in audio.indices) {
            val sample = (audio[i].coerceIn(-1f, 1f) * 32767f).roundToInt()
            pcm[2 * i] = sample.toByte()
            pcm[2 * i + 1] = (sample shr 8).toByte()
        }
        if (!queue.offer(pcm)) {
            queue.poll()
            queue.offer(pcm)
        }
    }

    override fun close() {
        worker.interrupt()
        try { server.close() } catch (ignored: IOException) {}
        try { peer?.close() } catch (ignored: IOException) {}
    }


    companion object {
        private const val PORT = 39147
        private const val TOKEN_BYTES = 32

        @JvmStatic
        fun open(files: File, rate: Int): RouteProbeOutput? {
            val key = File(files, "route-probe.key")
            if (!key.isFile) return null
            if (rate != 48000) throw IOException("Route probe requires 48 kHz output")
            val token = ByteArray(TOKEN_BYTES)
            DataInputStream(FileInputStream(key)).use { input ->
                input.readFully(token)
                if (input.read() != -1) throw IOException("Invalid route probe key")
            }
            if (!key.delete()) throw IOException("Cannot consume route probe key")
            return RouteProbeOutput(token)
        }
    }
}
