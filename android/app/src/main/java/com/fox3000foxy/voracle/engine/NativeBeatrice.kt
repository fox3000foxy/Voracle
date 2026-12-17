package com.fox3000foxy.voracle.engine

/** Owns one native stream. Calls and destruction are serialized. */
internal class NativeBeatrice(modelDirectory: String, speaker: Int) : AutoCloseable {
    companion object { init { System.loadLibrary("voracle_beatrice") } }
    private external fun create(path: String, speaker: Int): Long
    private external fun process(handle: Long, input: FloatArray, pitch: Int): FloatArray
    private external fun destroy(handle: Long)
    private var handle = create(modelDirectory, speaker).also { check(it != 0L) }

    @Synchronized
    fun push(input: FloatArray, pitch: Int): FloatArray {
        check(handle != 0L)
        return process(handle, input, pitch)
    }

    @Synchronized
    override fun close() {
        val old = handle
        handle = 0L
        if (old != 0L) destroy(old)
    }
}
