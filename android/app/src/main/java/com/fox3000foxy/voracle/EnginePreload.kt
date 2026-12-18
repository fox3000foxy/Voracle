package com.fox3000foxy.voracle

import android.content.Context
import android.util.Log
import com.fox3000foxy.voracle.engine.BeatriceAdapter
import java.io.IOException

/** Owns the idle-preloaded Beatrice engine: one background load, then hand-off to a session. */
internal object EnginePreload {
    private val lock = Object()
    private var cachedEngine: BeatriceAdapter? = null
    private var engineLoading = false
    private var discardPreload = false

    fun markActive() = synchronized(lock) { ConversionState.active = true }
    fun markStopped() = synchronized(lock) { ConversionState.active = false }

    fun preload(context: Context) {
        synchronized(lock) {
            if (ConversionState.active || cachedEngine != null || engineLoading) return
            engineLoading = true
            discardPreload = false
        }
        Thread({
            try {
                val prefs = context.getSharedPreferences(ConversionService.PREFERENCES, Context.MODE_PRIVATE)
                val adapter = BeatriceAdapter(
                    context.applicationContext, prefs, prefs.getInt("outputRateHz", 48000),
                )
                val discard = synchronized(lock) {
                    val d = discardPreload && !ConversionState.active
                    if (!d) cachedEngine = adapter
                    d
                }
                if (discard) adapter.close()
                else ConversionState.engineStatus = context.getString(R.string.status_beatrice_ready)
            } catch (error: Throwable) {
                if (error.isConversionFailure()) {
                    ConversionState.engineStatus =
                        context.getString(R.string.status_beatrice_failed, error.javaClass.simpleName)
                    Log.w("Voracle", "Preload failed", error)
                } else throw error
            } finally {
                synchronized(lock) { engineLoading = false; lock.notifyAll() }
            }
        }, "voracle-preload").start()
    }

    fun releaseIdlePreload(context: Context) {
        val idle = synchronized(lock) {
            if (ConversionState.active) return
            discardPreload = true
            cachedEngine.also { cachedEngine = null }
        }
        if (idle != null) try {
            idle.close()
        } catch (error: Throwable) {
            if (error.isConversionFailure()) Log.w("Voracle", "Idle engine cleanup", error) else throw error
        }
        ConversionState.engineStatus = context.getString(R.string.status_ready)
    }

    @Throws(IOException::class)
    fun acquire(context: Context, rate: Int): BeatriceAdapter {
        synchronized(lock) {
            while (engineLoading) try {
                lock.wait()
            } catch (interrupted: InterruptedException) {
                Thread.currentThread().interrupt(); throw IOException(interrupted)
            }
            cachedEngine?.let { cached ->
                cachedEngine = null
                try {
                    cached.setRate(rate); return cached
                } catch (error: Throwable) {
                    if (error.isRuntimeOrLinkage) {
                        try { cached.close() } catch (cleanup: Throwable) { error.addSuppressed(cleanup) }
                    }
                    throw error
                }
            }
        }
        return BeatriceAdapter(
            context, context.getSharedPreferences(ConversionService.PREFERENCES, Context.MODE_PRIVATE), rate,
        )
    }
}

/** Runtime/linkage failures from engine hand-off, rethrown after cleanup. */
private val Throwable.isRuntimeOrLinkage: Boolean
    get() = this is RuntimeException || this is LinkageError || this is OutOfMemoryError
