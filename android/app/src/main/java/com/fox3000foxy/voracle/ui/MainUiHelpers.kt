package com.fox3000foxy.voracle.ui

import android.content.Context
import android.content.SharedPreferences
import android.content.res.ColorStateList
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.view.Gravity
import android.view.View
import android.widget.AdapterView
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.SeekBar
import android.widget.Spinner
import android.widget.Switch
import android.widget.TextView
import com.fox3000foxy.voracle.R
import com.fox3000foxy.voracle.engine.VoicePackStore
import java.io.File
import kotlin.math.roundToInt

/** Palette shared by the programmatic UI. Colors are unchanged from the Java UI. */
internal object UiPalette {
    val BG = Color.rgb(11, 15, 20)
    val SURFACE = Color.rgb(19, 26, 34)
    val CYAN = Color.rgb(0, 212, 179)
    val MUTED = Color.rgb(145, 166, 181)
    val TEXT = Color.rgb(230, 238, 245)
}

internal fun Context.dp(value: Float): Int = (value * resources.displayMetrics.density).roundToInt()

/** Latin-script-only headings; joining scripts (Arabic etc.) must not be letter-spaced. */
internal fun Context.needsLetterSpacing(): Boolean {
    val loc = resources.configuration.locales.get(0).toLanguageTag()
    return listOf("ar", "fa", "ur", "hi", "zh", "ja", "ko", "th").none { loc.startsWith(it) }
}

internal fun Context.cardBackground(): GradientDrawable = GradientDrawable().apply {
    setColor(UiPalette.SURFACE); cornerRadius = dp(14f).toFloat(); setStroke(dp(1f), Color.rgb(39, 56, 70))
}

internal fun Context.tintedBackground(): GradientDrawable = GradientDrawable().apply {
    setColor(UiPalette.CYAN); cornerRadius = dp(14f).toFloat()
}

internal fun LinearLayout.section(heading: String) {
    addView(TextView(context).apply {
        text = heading; textSize = 12f
        letterSpacing = if (context.needsLetterSpacing()) 0.10f else 0f
        setTypeface(null, Typeface.BOLD); setTextColor(UiPalette.CYAN); setPadding(0, context.dp(24f), 0, context.dp(12f))
    })
}

internal fun LinearLayout.settingDescription(description: String) {
    addView(TextView(context).apply {
        text = description; textSize = 12f; setTextColor(UiPalette.MUTED)
        setLineSpacing(context.dp(2f).toFloat(), 1f)
        setPadding(context.dp(4f), context.dp(2f), context.dp(4f), context.dp(16f))
    })
}

/** Ambience preset labels are bundled in assets; map known ids to localized strings, else the asset label. */
internal fun Context.localizedEnvPreset(id: String, fallback: String): String = when (id) {
    "home" -> getString(R.string.env_preset_home)
    "outdoor_forest" -> getString(R.string.env_preset_outdoor_forest)
    "outdoor_wind" -> getString(R.string.env_preset_outdoor_wind)
    "outdoor_windy" -> getString(R.string.env_preset_outdoor_windy)
    "outdoor_rain" -> getString(R.string.env_preset_outdoor_rain)
    "outdoor_umbrella" -> getString(R.string.env_preset_outdoor_umbrella)
    "outdoor_summer_rain" -> getString(R.string.env_preset_outdoor_summer_rain)
    "outdoor_meadow" -> getString(R.string.env_preset_outdoor_meadow)
    "outdoor_forest_wind" -> getString(R.string.env_preset_outdoor_forest_wind)
    "outdoor_puddles" -> getString(R.string.env_preset_outdoor_puddles)
    else -> fallback
}

/** Bounds-checked, downsampled decode of a store-validated pack icon. */
internal fun decodePackIcon(file: File?, maxPx: Int): Bitmap? {
    if (file == null || !file.isFile) return null
    return try {
        val bounds = BitmapFactory.Options().apply { inJustDecodeBounds = true }
        BitmapFactory.decodeFile(file.absolutePath, bounds)
        if (bounds.outWidth <= 0 || bounds.outHeight <= 0) return null
        if (bounds.outWidth > VoicePackStore.MAX_ICON_DIMENSION ||
            bounds.outHeight > VoicePackStore.MAX_ICON_DIMENSION
        ) return null
        var sample = 1
        while (bounds.outWidth / (sample * 2) >= maxPx && bounds.outHeight / (sample * 2) >= maxPx) sample *= 2
        BitmapFactory.decodeFile(file.absolutePath, BitmapFactory.Options().apply { inSampleSize = sample })
    } catch (failure: Exception) { null }
}

/** Recycled voice-spinner row: 36dp icon + label. */
internal fun Context.voiceRow(position: Int, convertView: View?, labels: Array<String>, icons: Array<Bitmap?>): View {
    val row: LinearLayout; val icon: ImageView; val label: TextView
    if (convertView is LinearLayout && convertView.childCount == 2 && convertView.getChildAt(0) is ImageView) {
        row = convertView; icon = row.getChildAt(0) as ImageView; label = row.getChildAt(1) as TextView
    } else {
        row = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
        icon = ImageView(this).apply { scaleType = ImageView.ScaleType.CENTER_CROP }
        row.addView(icon, LinearLayout.LayoutParams(dp(36f), dp(36f)))
        label = TextView(this).apply { setTextColor(UiPalette.TEXT); setPadding(dp(10f), 0, 0, 0) }
        row.addView(label, LinearLayout.LayoutParams(0, -2, 1f))
    }
    val bitmap = if (position < icons.size) icons[position] else null
    if (bitmap != null) icon.setImageBitmap(bitmap) else icon.setImageResource(R.drawable.voracle_public)
    icon.contentDescription = null; label.text = labels[position]
    return row
}

/** Selection callback; `onNothingSelected` is a no-op for every spinner in this UI. */
internal fun Spinner.onSelected(block: (Int) -> Unit) {
    onItemSelectedListener = object : AdapterView.OnItemSelectedListener {
        override fun onItemSelected(parent: AdapterView<*>?, view: View?, position: Int, id: Long) = block(position)
        override fun onNothingSelected(parent: AdapterView<*>?) {}
    }
}

/** Progress callback; start/stop tracking need no handling here. */
internal fun SeekBar.onProgress(block: (Int, Boolean) -> Unit) {
    setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
        override fun onStartTrackingTouch(bar: SeekBar?) {}
        override fun onStopTrackingTouch(bar: SeekBar?) {}
        override fun onProgressChanged(bar: SeekBar?, progress: Int, fromUser: Boolean) = block(progress, fromUser)
    })
}

/** Shared labelled slider row bound to an Int preference. */
internal fun LinearLayout.addSlider(
    settings: SharedPreferences, label: String, key: String, min: Int, max: Int, initial: Int, unit: String,
) {
    val step = if (key == "inputGain" || key == "volume") 5 else 1
    val value = (min + ((settings.getInt(key, initial) - min) / step.toFloat()).roundToInt() * step).coerceIn(min, max)
    val caption = TextView(context).apply {
        text = "$label: $value$unit"; setTextColor(UiPalette.MUTED); setPadding(0, context.dp(10f), 0, context.dp(3f))
    }
    addView(caption)
    addView(SeekBar(context).apply {
        progressTintList = ColorStateList.valueOf(UiPalette.CYAN)
        thumbTintList = ColorStateList.valueOf(UiPalette.CYAN)
        this.max = (max - min) / step; progress = (value - min) / step; contentDescription = label
    }.also { bar ->
        bar.onProgress { progress, fromUser ->
            val current = min + progress * step
            caption.text = "$label: $current$unit"
            if (fromUser) settings.edit().putInt(key, current).apply()
        }
    })
}

/** Toggle + strength card for one noise-reduction stage. */
internal fun LinearLayout.noiseCard(
    settings: SharedPreferences, title: String, toggleKey: String, strengthKey: String, initial: Boolean, defaultStrength: Int,
) {
    val card = LinearLayout(context).apply {
        orientation = LinearLayout.VERTICAL
        setPadding(context.dp(10f), context.dp(12f), context.dp(10f), context.dp(10f)); background = context.cardBackground()
    }
    val params = LinearLayout.LayoutParams(0, -2, 1f)
    if (childCount != 0) params.leftMargin = context.dp(10f)
    addView(card, params)

    val enabled = Switch(context).apply {
        text = title; setTextColor(UiPalette.TEXT); textSize = 14f; isChecked = settings.getBoolean(toggleKey, initial)
    }
    card.addView(enabled, LinearLayout.LayoutParams(-1, context.dp(44f)))

    val strength = ((settings.getInt(strengthKey, defaultStrength) / 10f).roundToInt() * 10).coerceIn(0, 100)
    val value = TextView(context).apply { text = "$strength%"; setTextColor(UiPalette.MUTED); gravity = Gravity.CENTER }
    card.addView(value)
    val bar = SeekBar(context).apply {
        max = 10; progress = strength / 10
        progressTintList = ColorStateList.valueOf(UiPalette.CYAN); thumbTintList = ColorStateList.valueOf(UiPalette.CYAN)
        contentDescription = context.getString(R.string.noise_strength_cd, title)
        isEnabled = enabled.isChecked; alpha = if (enabled.isChecked) 1f else 0.4f
    }
    card.addView(bar)
    enabled.setOnCheckedChangeListener { _, checked ->
        settings.edit().putBoolean(toggleKey, checked).apply()
        bar.isEnabled = checked; bar.alpha = if (checked) 1f else 0.4f
    }
    bar.onProgress { progress, fromUser ->
        val percent = progress * 10
        value.text = "$percent%"
        if (fromUser) settings.edit().putInt(strengthKey, percent).apply()
    }
}
