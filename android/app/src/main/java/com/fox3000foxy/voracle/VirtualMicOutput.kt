package com.fox3000foxy.voracle

import android.os.ParcelFileDescriptor
import android.os.SystemClock
import android.util.Log
import java.io.IOException
import java.util.concurrent.ArrayBlockingQueue
import kotlin.math.ceil
import kotlin.math.max
import kotlin.math.min

/**
 * Stateful resampler feeding the virtual-microphone PCM pipe: any input rate is
 * linearly resampled to the injector's fixed 48 kHz, keeping the fractional
 * position between blocks to avoid drift. The queue drops stale audio rather
 * than stalling the realtime inference thread behind a full pipe.
 */
internal class VirtualMicOutput(file: ParcelFileDescriptor) : AutoCloseable {
    private val pipe = ParcelFileDescriptor.AutoCloseOutputStream(file)
    private val queue = ArrayBlockingQueue<ByteArray>(5)
    private val worker = Thread({
        var forwarded = 0L; var bytes = 0L
        try {
            while (!Thread.currentThread().isInterrupted) {
                val packet = queue.take()
                pipe.write(packet)
                bytes += packet.size
                if (++forwarded % 100 == 0L) Log.i("VoracleRoute", "PCM pipe forwarded=$forwarded bytes=$bytes queued=${queue.size}")
            }
        } catch (ignored: IOException) {
        } catch (stopped: InterruptedException) { Thread.currentThread().interrupt() }
    }, "voracle-virtual-pcm").apply { start() }

    private var nextOutputPosition = 0.0
    private var inputPosition = 0L
    private var previousSample = 0f
    private var hasPrevious = false
    private var packets = 0L
    private var samplesSent = 0L
    private var queuePressure = 0L
    private var droppedPackets = 0L

    fun send(samples: FloatArray, sampleRate: Int) {
        if (sampleRate <= 0) return
        val step = sampleRate / 48000.0
        var pcm = ByteArray(ceil((samples.size + 2) * 48000.0 / sampleRate).toInt() * 2 + 8)
        var written = 0
        for (current in samples) {
            val index = inputPosition++
            if (!hasPrevious) { previousSample = current; hasPrevious = true }
            while (nextOutputPosition <= index) {
                val fraction = max(0.0, nextOutputPosition - (index - 1))
                // Same float interpolation/clamp/rounding as the Java original (bit-identical PCM).
                val value = (previousSample + (current - previousSample) * min(1.0, fraction)).toFloat()
                val sample = Math.round(value.coerceIn(-1f, 1f) * 32767f)
                pcm[written++] = sample.toByte()
                pcm[written++] = (sample shr 8).toByte()
                nextOutputPosition += step
            }
            previousSample = current
        }
        if (written == 0) return
        if (written != pcm.size) pcm = pcm.copyOf(written)
        // Realtime policy: prefer fresh audio to an ever-growing latency backlog.
        if (!queue.offer(pcm)) {
            queuePressure++
            if (queue.poll() != null) droppedPackets++
            if (!queue.offer(pcm)) droppedPackets++
        }
        samplesSent += (written / 2).toLong()
        if (++packets % 5 == 0L) {
            Log.i(
                "VoracleRoute", "PCM producer tNs=${SystemClock.elapsedRealtimeNanos()} packets=$packets" +
                    " samples=$samplesSent queued=${queue.size} full=$queuePressure dropped=$droppedPackets"
            )
        }
    }

    override fun close() {
        worker.interrupt()
        try { pipe.close() } catch (ignored: IOException) {}
    }
}
