package com.fox3000foxy.voracle

import android.Manifest
import android.app.Activity
import android.content.Intent
import android.content.SharedPreferences
import android.content.pm.PackageManager
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.Path
import android.graphics.drawable.GradientDrawable
import android.media.AudioManager
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.widget.ArrayAdapter
import android.widget.Button
import android.widget.FrameLayout
import android.widget.ImageButton
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.Spinner
import android.widget.Switch
import android.widget.TextView
import android.window.OnBackInvokedCallback
import android.window.OnBackInvokedDispatcher
import androidx.annotation.RequiresApi
import com.fox3000foxy.voracle.engine.VoiceCatalog
import com.fox3000foxy.voracle.ui.UiPalette
import com.fox3000foxy.voracle.ui.addSlider
import com.fox3000foxy.voracle.ui.cardBackground
import com.fox3000foxy.voracle.ui.decodePackIcon
import com.fox3000foxy.voracle.ui.dp
import com.fox3000foxy.voracle.ui.localizedEnvPreset
import com.fox3000foxy.voracle.ui.needsLetterSpacing
import com.fox3000foxy.voracle.ui.noiseCard
import com.fox3000foxy.voracle.ui.onSelected
import com.fox3000foxy.voracle.ui.section
import com.fox3000foxy.voracle.ui.settingDescription
import com.fox3000foxy.voracle.ui.tintedBackground
import com.fox3000foxy.voracle.ui.voiceRow
import kotlin.math.abs

/**
 * Programmatic single-activity UI. Voice-pack actions live in [PackActions];
 * shared view helpers in `ui/MainUiHelpers`. Settings keys, strings and
 * permission flows are unchanged from the Java implementation.
 */
class MainActivity : Activity() {
    private val main = Handler(Looper.getMainLooper())
    private lateinit var settings: SharedPreferences
    private lateinit var packActions: PackActions
    private var monitorButton: ImageButton? = null
    private var waveform: WaveformView? = null
    private lateinit var virtualButton: Button
    private lateinit var statusLabel: TextView
    private var settingsPage: View? = null
    private var mainPage: View? = null
    private var bottomControls: View? = null
    private var showingSettings = false
    private var settingsBack: OnBackInvokedCallback? = null

    private val refresh = object : Runnable {
        override fun run() {
            val current = ConversionState.status ?: ""
            statusLabel.text = if (ConversionState.active || VirtualMicControls.arming() || ConversionState.statusIsError) {
                current
            } else ConversionState.engineStatus
            waveform?.invalidate()
            monitorButton?.let { updateMonitorIcon() }
            virtualButton.text = when {
                VirtualMicControls.hasRoute() -> getString(R.string.virtual_disable)
                virtualReady() -> getString(R.string.virtual_enable)
                else -> getString(R.string.virtual_configure)
            }
            main.postDelayed(this, 50)
        }
    }

    override fun onCreate(state: Bundle?) {
        super.onCreate(state)
        settings = getSharedPreferences(ConversionService.PREFERENCES, MODE_PRIVATE)
        packActions = PackActions(this, settings, main)
        if (ConversionState.status == null) ConversionState.status = getString(R.string.status_ready)
        if (ConversionState.engineStatus == null) ConversionState.engineStatus = getString(R.string.status_beatrice_loading)
        EnginePreload.preload(applicationContext) // Preload the engine while the virtual microphone remains off.
        val root = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL; setBackgroundColor(UiPalette.BG) }
        val scroll = ScrollView(this).apply { isFillViewport = false }
        val layout = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL; setPadding(dp(20f), dp(28f), dp(20f), dp(22f))
        }
        scroll.addView(layout)
        root.addView(scroll, LinearLayout.LayoutParams(-1, 0, 1f))
        setContentView(root)

        layout.addView(titleRow())
        layout.addView(TextView(this).apply {
            text = getString(R.string.subtitle_virtual_mic); textSize = 11f
            letterSpacing = if (needsLetterSpacing()) 0.10f else 0f
            setTextColor(UiPalette.MUTED); setPadding(0, dp(3f), 0, dp(20f))
        })
        layout.addView(buildHero())

        val catalog = VoiceCatalog(this)
        buildVoiceSection(layout, catalog)
        buildPackSection(layout, catalog)
        layout.section(getString(R.string.section_controls))
        settings.edit().putBoolean("voice", true).apply()
        layout.addSlider(settings, getString(R.string.input_volume), "inputGain", 0, 200, 100, "%")
        layout.addSlider(settings, getString(R.string.output_volume), "volume", 0, 200, 80, "%")
        layout.section(getString(R.string.section_noise))
        val noiseRow = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL }
        noiseRow.noiseCard(settings, getString(R.string.noise_input), "pre", "preStrength", false, 100)
        noiseRow.noiseCard(settings, getString(R.string.noise_output), "post", "postStrength", true, 70)
        layout.addView(noiseRow)

        settingsPage = buildSettingsPage()
        root.addView(settingsPage, LinearLayout.LayoutParams(-1, 0, 1f))
        mainPage = scroll

        val bottom = LinearLayout(this).apply {
            setPadding(dp(20f), dp(10f), dp(20f), dp(16f)); setBackgroundColor(UiPalette.BG)
        }
        virtualButton = Button(this).apply {
            isAllCaps = false; textSize = 15f; text = getString(R.string.virtual_enable)
            setTextColor(Color.rgb(4, 33, 29)); background = tintedBackground()
        }
        virtualButton.setOnClickListener {
            if (VirtualMicControls.hasRoute()) {
                VirtualMicControls.finish(this, null, true)
            } else if (virtualReady()) {
                if (ConversionState.active) {
                    ConversionState.status = getString(R.string.status_switching_to_virtual)
                    ConversionState.statusIsError = false
                    startService(Intent(this, ConversionService::class.java).setAction(ConversionService.STOP))
                    val deadline = SystemClock.uptimeMillis() + 8000
                    val wait = object : Runnable {
                        override fun run() {
                            if (!ConversionState.active) VirtualMicControls.arm(this@MainActivity)
                            else if (SystemClock.uptimeMillis() < deadline) main.postDelayed(this, 100)
                            else {
                                ConversionState.status = getString(R.string.status_conversion_still_active)
                                ConversionState.statusIsError = true
                            }
                        }
                    }
                    main.postDelayed(wait, 100)
                } else VirtualMicControls.arm(this)
            } else enableVirtualNotice()
        }
        bottom.addView(virtualButton, LinearLayout.LayoutParams(-1, dp(56f)))
        root.addView(bottom)
        bottomControls = bottom
    }

    private fun titleRow(): LinearLayout {
        val row = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
        row.addView(TextView(this).apply {
            setText(R.string.app_name); textSize = 27f; setTextColor(UiPalette.TEXT)
            setTypeface(null, android.graphics.Typeface.BOLD)
        }, LinearLayout.LayoutParams(0, -2, 1f))
        addInputSelector(row)
        val settingsButton = ImageButton(this).apply {
            setImageResource(R.drawable.voracle_settings); setColorFilter(UiPalette.CYAN)
            scaleType = ImageView.ScaleType.CENTER_INSIDE; setPadding(dp(12f), dp(12f), dp(12f), dp(12f))
            setBackgroundColor(Color.TRANSPARENT); contentDescription = getString(R.string.settings_open_advanced_cd)
        }
        row.addView(settingsButton, LinearLayout.LayoutParams(dp(48f), dp(48f)))
        settingsButton.setOnClickListener { showSettings(true) }
        return row
    }

    /** Hero card plus its monitor / pitch-stepper overlays. */
    private fun buildHero(): FrameLayout {
        val hero = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL; gravity = Gravity.CENTER_HORIZONTAL
            setPadding(dp(18f), dp(18f), dp(18f), dp(12f)); background = cardBackground()
        }
        hero.addView(ImageButton(this).apply {
            setImageResource(android.R.drawable.ic_btn_speak_now); setColorFilter(UiPalette.CYAN)
            scaleType = ImageView.ScaleType.CENTER_INSIDE; setPadding(dp(14f), dp(14f), dp(14f), dp(14f))
            setBackgroundColor(Color.TRANSPARENT); isClickable = false; isFocusable = false
            contentDescription = getString(R.string.virtual_microphone)
        }, LinearLayout.LayoutParams(dp(64f), dp(64f)))
        hero.addView(TextView(this).apply {
            text = getString(R.string.virtual_microphone); textSize = 19f
            setTypeface(null, android.graphics.Typeface.BOLD); setTextColor(UiPalette.TEXT); gravity = Gravity.CENTER
        })
        statusLabel = TextView(this).apply {
            setTextColor(UiPalette.CYAN); gravity = Gravity.CENTER; setPadding(0, dp(8f), 0, dp(8f))
        }
        hero.addView(statusLabel)
        waveform = WaveformView()
        hero.addView(waveform, LinearLayout.LayoutParams(-1, dp(76f)))

        val container = FrameLayout(this)
        container.addView(hero, FrameLayout.LayoutParams(-1, -2))
        monitorButton = ImageButton(this).apply {
            scaleType = ImageView.ScaleType.CENTER_INSIDE; setPadding(dp(12f), dp(12f), dp(12f), dp(12f))
            setBackgroundColor(Color.TRANSPARENT)
        }
        updateMonitorIcon()
        monitorButton?.setOnClickListener {
            if (!VirtualMicControls.active()) return@setOnClickListener
            val checked = !settings.getBoolean("monitor", false)
            settings.edit().putBoolean("monitor", checked).apply()
            updateMonitorIcon() // Secondary output only: never start/stop the engine from here.
        }
        val monitorParams = FrameLayout.LayoutParams(dp(44f), dp(44f), Gravity.TOP or Gravity.END).apply {
            topMargin = dp(8f); rightMargin = dp(8f)
        }
        container.addView(monitorButton, monitorParams)
        val pitchParams = FrameLayout.LayoutParams(-2, dp(44f), Gravity.TOP or Gravity.START).apply {
            topMargin = dp(8f); leftMargin = dp(8f)
        }
        container.addView(pitchStepper(), pitchParams)
        return container
    }

    /** Compact pitch stepper, opposite the monitoring icon. */
    private fun pitchStepper(): LinearLayout {
        val value = TextView(this).apply {
            setTextColor(UiPalette.TEXT); textSize = 12f; gravity = Gravity.CENTER
            minimumWidth = dp(38f); text = getString(R.string.pitch_value, settings.getInt("pitch", 0))
        }
        fun button(symbol: String, cd: Int, delta: Int): TextView = TextView(this).apply {
            text = symbol; setTextColor(UiPalette.CYAN); textSize = 20f; gravity = Gravity.CENTER
            contentDescription = getString(cd)
        }.also { btn ->
            btn.setOnClickListener {
                val newValue = (settings.getInt("pitch", 0) + delta).coerceIn(-12, 12)
                settings.edit().putInt("pitch", newValue).apply()
                value.text = getString(R.string.pitch_value, newValue)
            }
        }
        return LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL; setPadding(dp(3f), 0, dp(3f), 0)
            background = GradientDrawable().apply { setColor(UiPalette.SURFACE); cornerRadius = dp(10f).toFloat() }
            addView(button("−", R.string.pitch_decrease_cd, -1), LinearLayout.LayoutParams(dp(32f), dp(44f)))
            addView(value, LinearLayout.LayoutParams(dp(42f), dp(44f)))
            addView(button("+", R.string.pitch_increase_cd, 1), LinearLayout.LayoutParams(dp(32f), dp(44f)))
        }
    }

    private fun buildVoiceSection(layout: LinearLayout, catalog: VoiceCatalog) {
        val packNames = catalog.packs.associate { it.packId to it.name }
        val voices = catalog.voices
        val voiceIds = voices.map { it.id }.toTypedArray()
        val voiceNames = voices.map { voice ->
            val packId = voice.packId
            if (packId != null) getString(R.string.pack_voice_label, packNames[packId] ?: packId, voice.label) else voice.label
        }.toTypedArray()
        // Voice icon, else pack icon, else generic fallback; decoded once, small (store bounds-checked <=512px).
        val packsById = catalog.packs.associateBy { it.packId }
        val voiceIcons = Array<android.graphics.Bitmap?>(voices.size) { i ->
            val voice = voices[i]
            decodePackIcon(voice.iconFile ?: voice.packId?.let { packsById[it]?.iconFile }, 96)
        }
        val selectedVoice = catalog.resolve(settings.getString("selectedVoiceId", null)).id
        settings.edit().putString("selectedVoiceId", selectedVoice).apply()
        if (voiceIds.size <= 1) return
        layout.section(getString(R.string.section_voices))
        val selector = Spinner(this)
        selector.adapter = object : ArrayAdapter<String>(this, android.R.layout.simple_spinner_dropdown_item, voiceNames) {
            override fun getView(position: Int, convertView: View?, parent: ViewGroup): View =
                voiceRow(position, convertView, voiceNames, voiceIcons)
            override fun getDropDownView(position: Int, convertView: View?, parent: ViewGroup): View =
                voiceRow(position, convertView, voiceNames, voiceIcons)
        }
        selector.setSelection(maxOf(0, voiceIds.indexOf(settings.getString("selectedVoiceId", selectedVoice))))
        selector.onSelected { index ->
            val voice = voiceIds[index]
            if (voice != settings.getString("selectedVoiceId", selectedVoice)) {
                settings.edit().putString("selectedVoiceId", voice).apply()
            }
        }
        layout.addView(selector)
    }

    private fun buildPackSection(layout: LinearLayout, catalog: VoiceCatalog) {
        layout.section(getString(R.string.section_voice_packs))
        val importButton = Button(this).apply { text = getString(R.string.import_voice_pack); isAllCaps = false }
        importButton.setOnClickListener { packActions.importVoicePack() }
        layout.addView(importButton)
        if (catalog.packs.isEmpty()) {
            layout.addView(TextView(this).apply {
                text = getString(R.string.no_imported_packs); setTextColor(UiPalette.MUTED); setPadding(0, dp(8f), 0, 0)
            })
        }
        for (pack in catalog.packs) {
            val row = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
            val icon = ImageView(this)
            val bitmap = decodePackIcon(pack.iconFile, 96)
            if (bitmap != null) icon.setImageBitmap(bitmap) else icon.setImageResource(R.drawable.voracle_public)
            icon.scaleType = ImageView.ScaleType.CENTER_CROP
            icon.contentDescription = getString(R.string.pack_icon_cd, pack.name)
            row.addView(icon, LinearLayout.LayoutParams(dp(40f), dp(40f)))
            row.addView(TextView(this).apply {
                text = getString(R.string.pack_version_label, pack.name, pack.version); setTextColor(UiPalette.TEXT)
            }, LinearLayout.LayoutParams(0, -2, 1f))
            val deleteButton = Button(this).apply { text = getString(R.string.delete); isAllCaps = false }
            deleteButton.setOnClickListener { packActions.confirmDeletePack(pack) }
            row.addView(deleteButton, LinearLayout.LayoutParams(-2, -2))
            layout.addView(row)
        }
    }

    /** Separate in-app settings page keeps the main controls compact. */
    private fun buildSettingsPage(): ScrollView {
        val extra = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL; setPadding(dp(20f), dp(28f), dp(20f), dp(22f))
        }
        val header = LinearLayout(this).apply { gravity = Gravity.CENTER_VERTICAL }
        val back = TextView(this).apply {
            text = "‹"; textSize = 32f; setTextColor(UiPalette.CYAN); gravity = Gravity.CENTER
            contentDescription = getString(R.string.back_to_controls_cd)
        }
        header.addView(back, LinearLayout.LayoutParams(dp(48f), dp(48f)))
        back.setOnClickListener { showSettings(false) }
        header.addView(TextView(this).apply {
            text = getString(R.string.advanced_settings); textSize = 22f; setTextColor(UiPalette.TEXT)
            setTypeface(null, android.graphics.Typeface.BOLD)
        })
        extra.addView(header)

        extra.section(getString(R.string.section_audio))
        outputRateSelector(extra)
        extra.settingDescription(getString(R.string.output_rate_description))
        if (Build.VERSION.SDK_INT >= 31) {
            extra.addSlider(settings, getString(R.string.audio_buffer_next_start), "buffer", 40, 350, 350, " ms")
            extra.settingDescription(getString(R.string.audio_buffer_description))
        }
        extra.section(getString(R.string.section_breath_gate))
        extra.addView(Switch(this).apply {
            text = getString(R.string.breath_gate); setTextColor(UiPalette.TEXT); textSize = 14f
            isChecked = settings.getBoolean("breathGate", false)
            contentDescription = getString(R.string.breath_gate)
            setOnCheckedChangeListener { _, checked ->
                settings.edit().putBoolean("breathGate", checked).apply()
            }
        })
        extra.addSlider(settings, getString(R.string.breath_attenuation), "breathAttenuation", 0, 40, 16, " dB")
        val environmental = EnvironmentalEffects.choices(this)
        if (environmental.isNotEmpty()) {
            extra.section(getString(R.string.section_effects_experimental))
            extra.addView(TextView(this).apply { text = getString(R.string.env_caption); setTextColor(UiPalette.MUTED) })
            val effects = Spinner(this)
            val labels = ArrayList<String>().apply { add(getString(R.string.no_effect_dry)) }
            val ids = Array(environmental.size + 1) { i -> if (i == 0) "off" else environmental[i - 1].id }
            for (choice in environmental) labels.add(localizedEnvPreset(choice.id, choice.label))
            effects.adapter = ArrayAdapter<String>(
                this, android.R.layout.simple_spinner_item, labels,
            ).apply { setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item) }
            val current = settings.getString("environmentProfile", "off") ?: "off"
            val currentIndex = ids.indexOf(current)
            if (currentIndex >= 0) effects.setSelection(currentIndex)
            val effectControls = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
            effects.onSelected { position ->
                if (ids[position] != settings.getString("environmentProfile", "off")) {
                    settings.edit().putString("environmentProfile", ids[position]).apply()
                }
                populateEnvironmentControls(effectControls, ids[position])
            }
            extra.addView(effects); extra.addView(effectControls)
            populateEnvironmentControls(effectControls, current)
        }
        return ScrollView(this).apply { isFillViewport = true; addView(extra); visibility = View.GONE }
    }

    @RequiresApi(Build.VERSION_CODES.TIRAMISU)
    private fun updateSettingsBack(show: Boolean) {
        if (show) {
            val callback = OnBackInvokedCallback { showSettings(false) }
            settingsBack = callback
            onBackInvokedDispatcher.registerOnBackInvokedCallback(OnBackInvokedDispatcher.PRIORITY_DEFAULT, callback)
        } else if (settingsBack != null) {
            onBackInvokedDispatcher.unregisterOnBackInvokedCallback(settingsBack!!)
            settingsBack = null
        }
    }

    private fun showSettings(show: Boolean) {
        if (Build.VERSION.SDK_INT >= 33 && showingSettings != show) updateSettingsBack(show)
        showingSettings = show
        mainPage?.visibility = if (show) View.GONE else View.VISIBLE
        bottomControls?.visibility = if (show) View.GONE else View.VISIBLE
        settingsPage?.visibility = if (show) View.VISIBLE else View.GONE
    }

    @Deprecated("Legacy back callback required below API 33")
    override fun onBackPressed() {
        if (showingSettings) showSettings(false) else super.onBackPressed()
    }

    private inner class WaveformView : View(this@MainActivity) {
        private val paint = Paint(Paint.ANTI_ALIAS_FLAG)
        private val path = Path()
        private val visualRange = floatArrayOf(0.08f, 0.08f)

        override fun onDraw(canvas: Canvas) {
            super.onDraw(canvas)
            val w = width.toFloat(); val h = height.toFloat()
            paint.color = UiPalette.SURFACE
            canvas.drawRoundRect(0f, context.dp(8f).toFloat(), w, h - context.dp(8f), context.dp(18f).toFloat(), context.dp(18f).toFloat(), paint)
            paint.style = Paint.Style.STROKE; paint.strokeWidth = context.dp(2f).toFloat()
            for (channel in 0 until 2) {
                val samples = if (channel == 0) ConversionState.inputWave else ConversionState.outputWave
                paint.color = if (channel == 0) UiPalette.CYAN else Color.rgb(124, 92, 255)
                path.reset()
                val center = h * if (channel == 0) 0.31f else 0.69f
                val scale = h * 0.17f
                var peak = 0f
                for (sample in samples) peak = maxOf(peak, abs(sample))
                // Display-only auto-gain (output is often quieter than the mic); changes no audio.
                visualRange[channel] = maxOf(0.008f, maxOf(peak, visualRange[channel] * 0.985f))
                val displayGain = 0.85f / visualRange[channel]
                for (i in samples.indices) {
                    val x = if (samples.size <= 1) 0f else i * (w / (samples.size - 1))
                    val y = center - (samples[i] * displayGain).coerceIn(-1f, 1f) * scale
                    if (i == 0) path.moveTo(x, y) else path.lineTo(x, y)
                }
                canvas.drawPath(path, paint)
            }
            paint.style = Paint.Style.FILL
        }
    }

    private fun addInputSelector(layout: LinearLayout) {
        val names = ArrayList<String>()
        val ids = ArrayList<Int>()
        val distinctNames = HashSet<String>()
        names.add(getString(R.string.input_automatic)); ids.add(-1)
        val audio = getSystemService(AudioManager::class.java)
        for (device in audio.getDevices(AudioManager.GET_DEVICES_INPUTS)) {
            val name = device.productName.toString()
            distinctNames.add(name)
            names.add(getString(R.string.input_device_name, name, device.id)); ids.add(device.id)
        }
        if (distinctNames.size <= 1) return // Same product name = same microphone route, not distinct mics.
        val spinner = Spinner(this).apply {
            adapter = ArrayAdapter<String>(this@MainActivity, android.R.layout.simple_spinner_dropdown_item, names)
            background = cardBackground(); contentDescription = getString(R.string.input_selector_cd)
        }
        val position = ids.indexOf(settings.getInt("inputDeviceId", -1))
        spinner.setSelection(if (position < 0) 0 else position)
        spinner.onSelected { index -> settings.edit().putInt("inputDeviceId", ids[index]).apply() }
        layout.addView(spinner, LinearLayout.LayoutParams(dp(148f), dp(44f)))
    }

    private fun updateMonitorIcon() {
        val button = monitorButton ?: return
        val available = VirtualMicControls.active()
        val enabled = available && settings.getBoolean("monitor", false)
        button.setImageResource(if (enabled) R.drawable.voracle_speaker_on else R.drawable.voracle_speaker_off)
        button.setColorFilter(if (enabled) UiPalette.CYAN else UiPalette.MUTED)
        button.alpha = if (available) 1f else 0.45f
        button.contentDescription = when {
            !available -> getString(R.string.monitor_unavailable_cd)
            enabled -> getString(R.string.monitor_disable_cd)
            else -> getString(R.string.monitor_enable_cd)
        }
    }

    private fun outputRateSelector(layout: LinearLayout) {
        layout.addView(TextView(this).apply {
            text = getString(R.string.output_frequency); setTextColor(UiPalette.MUTED); setPadding(0, dp(10f), 0, dp(3f))
        })
        val rates = intArrayOf(8000, 16000, 22050, 24000, 32000, 44100, 48000)
        val labels = arrayOf(
            "8 kHz", "16 kHz", getString(R.string.rate_22050), "24 kHz", "32 kHz", getString(R.string.rate_44100), "48 kHz",
        )
        val selector = Spinner(this)
        selector.adapter = ArrayAdapter<String>(
            this, android.R.layout.simple_spinner_item, labels,
        ).apply { setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item) }
        val current = settings.getInt("outputRateHz", settings.getInt("outputRateKhz", 48) * 1000)
        var selected = rates.size - 1
        for (i in rates.indices) if (rates[i] == current) selected = i
        selector.setSelection(selected)
        selector.onSelected { position ->
            if (settings.getInt("outputRateHz", -1) != rates[position]) {
                settings.edit().putInt("outputRateHz", rates[position]).apply()
            }
        }
        layout.addView(selector)
    }

    private fun populateEnvironmentControls(layout: LinearLayout, id: String) {
        layout.removeAllViews()
        if (id == "off") return
        val k = "env_${id}_"
        layout.addSlider(settings, getString(R.string.env_ambience_volume), k + "ambience", 0, 200, 100, "%")
        layout.addSlider(settings, getString(R.string.env_voice_gain), k + "voice", -12, 6, 0, " dB")
        layout.addSlider(settings, getString(R.string.env_filter_intensity), k + "intensity", 0, 100, 100, "%")
        layout.addSlider(settings, getString(R.string.env_high_pass), k + "hp", 20, 1000, 20, " Hz")
        layout.addSlider(settings, getString(R.string.env_low_pass), k + "lp", 2000, 12000, 12000, " Hz")
        val reset = Button(this).apply { text = getString(R.string.reset) }
        reset.setOnClickListener {
            val edit = settings.edit()
            for (suffix in arrayOf("ambience", "voice", "intensity", "hp", "lp")) edit.remove(k + suffix)
            edit.apply(); populateEnvironmentControls(layout, id)
        }
        layout.addView(reset)
    }

    override fun onStart() { super.onStart(); refresh.run(); VirtualMicControls.show(this, null) }

    override fun onTrimMemory(level: Int) {
        super.onTrimMemory(level)
        if (level >= android.content.ComponentCallbacks2.TRIM_MEMORY_UI_HIDDEN) EnginePreload.releaseIdlePreload(this)
    }

    override fun onStop() { main.removeCallbacks(refresh); super.onStop() }

    private fun virtualReady(): Boolean =
        settings.getBoolean("virtualNotice", false) && VirtualMicControls.shizukuReady()

    private fun enableVirtualNotice() {
        settings.edit().putBoolean("virtualNotice", true).apply()
        val mic = checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED
        val notice = Build.VERSION.SDK_INT >= 33 &&
            checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED
        if (mic || notice) {
            requestPermissions(
                if (Build.VERSION.SDK_INT >= 33) {
                    arrayOf(Manifest.permission.RECORD_AUDIO, Manifest.permission.POST_NOTIFICATIONS)
                } else arrayOf(Manifest.permission.RECORD_AUDIO),
                VIRTUAL_PERMISSIONS,
            )
        } else connectShizuku()
    }

    private fun connectShizuku() {
        when {
            !VirtualMicControls.shizukuConnected() -> {
                ConversionState.status = getString(R.string.status_start_shizuku); ConversionState.statusIsError = true
            }
            !VirtualMicControls.shizukuReady() -> {
                if (!VirtualMicControls.requestShizukuPermission(VIRTUAL_PERMISSIONS)) {
                    ConversionState.status = getString(R.string.status_shizuku_disconnected); ConversionState.statusIsError = true
                }
            }
            else -> {
                ConversionState.status = getString(R.string.status_virtual_in_shade); ConversionState.statusIsError = true
            }
        }
        VirtualMicControls.show(this, null)
    }

    private fun launchService() {
        if (VirtualMicControls.prepared()) VirtualMicControls.begin(this)
        else if (!VirtualMicControls.arming()) startForegroundService(Intent(this, ConversionService::class.java))
    }

    override fun onRequestPermissionsResult(code: Int, permissions: Array<out String>, results: IntArray) {
        super.onRequestPermissionsResult(code, permissions, results)
        if (code == VIRTUAL_PERMISSIONS) { connectShizuku(); return }
        if (code != MIC_PERMISSION) return
        if (checkSelfPermission(Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED) launchService()
        else {
            ConversionState.status = getString(R.string.status_mic_permission_denied); ConversionState.statusIsError = true
        }
    }

    @Suppress("DEPRECATION")
    override fun onActivityResult(code: Int, resultCode: Int, data: Intent?) {
        super.onActivityResult(code, resultCode, data)
        packActions.onActivityResult(code, resultCode, data)
    }

    companion object {
        private const val MIC_PERMISSION = 1
        private const val VIRTUAL_PERMISSIONS = 2
    }
}
