package com.fox3000foxy.voracle;

import android.Manifest;
import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.util.TypedValue;
import android.widget.Button;
import android.widget.Spinner;
import android.widget.ArrayAdapter;
import android.media.AudioManager;
import android.media.AudioDeviceInfo;
import java.io.File;
import java.io.FileOutputStream;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.Map;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.Switch;
import android.widget.ImageButton;
import android.widget.ImageView;
import android.view.View;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.Color;
import android.graphics.drawable.GradientDrawable;
import android.widget.TextView;

import rikka.shizuku.Shizuku;

public final class MainActivity extends Activity {
    private static final int BG = Color.rgb(11, 15, 20);
    private static final int SURFACE = Color.rgb(19, 26, 34);
    private static final int CYAN = Color.rgb(0, 212, 179);
    private static final int MUTED = Color.rgb(145, 166, 181);
    private static final int TEXT = Color.rgb(230, 238, 245);
    private static final int MIC_PERMISSION = 1;
    private static final int VIRTUAL_PERMISSIONS = 2;
    private static final int IMPORT_PACK = 3;
    private final Handler main = new Handler(Looper.getMainLooper());
    private SharedPreferences settings;
    private ImageButton monitorButton;
    private View waveform;
    private Button virtual;
    private TextView status;
    private View settingsPage;
    private View mainPage;
    private View bottomControls;
    private boolean showingSettings;

    private final Runnable refresh = new Runnable() {
        @Override public void run() {
            String current = ConversionService.status;
            status.setText(ConversionService.active || VirtualMicControls.arming() || ConversionService.statusIsError
                    ? current : ConversionService.engineStatus);
            if (waveform != null) waveform.invalidate();
            if (monitorButton != null) updateMonitorIcon();
            virtual.setText(VirtualMicControls.hasRoute() ? getString(R.string.virtual_disable) :
                    virtualReady() ? getString(R.string.virtual_enable) : getString(R.string.virtual_configure));

            main.postDelayed(this, 50);
        }
    };

    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        settings = getSharedPreferences(ConversionService.PREFERENCES, MODE_PRIVATE);
        if (ConversionService.status == null) ConversionService.status = getString(R.string.status_ready);
        if (ConversionService.engineStatus == null) ConversionService.engineStatus = getString(R.string.status_beatrice_loading);
        // Preload the ONNX engine while the virtual microphone remains off.
        ConversionService.preload(getApplicationContext());
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(BG);
        ScrollView scroll = new ScrollView(this);
        scroll.setFillViewport(false);
        LinearLayout layout = new LinearLayout(this);
        layout.setOrientation(LinearLayout.VERTICAL);
        layout.setPadding(dp(20), dp(28), dp(20), dp(22));
        scroll.addView(layout);
        root.addView(scroll, new LinearLayout.LayoutParams(-1, 0, 1));
        setContentView(root);

        TextView title = new TextView(this);
        title.setText(R.string.app_name); title.setTextSize(27); title.setTextColor(TEXT);
        title.setTypeface(null, android.graphics.Typeface.BOLD);
        LinearLayout titleRow = new LinearLayout(this);
        titleRow.setOrientation(LinearLayout.HORIZONTAL);
        titleRow.setGravity(android.view.Gravity.CENTER_VERTICAL);
        titleRow.addView(title, new LinearLayout.LayoutParams(0, -2, 1));
        addInputSelector(titleRow);
        ImageButton settingsButton = new ImageButton(this);
        settingsButton.setImageResource(R.drawable.voracle_settings);
        settingsButton.setColorFilter(CYAN);
        settingsButton.setScaleType(android.widget.ImageView.ScaleType.CENTER_INSIDE);
        settingsButton.setPadding(dp(12), dp(12), dp(12), dp(12));
        settingsButton.setBackgroundColor(Color.TRANSPARENT);
        settingsButton.setContentDescription(getString(R.string.settings_open_advanced_cd));
        titleRow.addView(settingsButton, new LinearLayout.LayoutParams(dp(48), dp(48)));
        settingsButton.setOnClickListener(v -> showSettings(true));
        layout.addView(titleRow);
        TextView subtitle = new TextView(this);
        subtitle.setText(getString(R.string.subtitle_virtual_mic)); subtitle.setTextSize(11); subtitle.setLetterSpacing(needsLetterSpacing() ? .10f : 0f); subtitle.setTextColor(MUTED);
        subtitle.setPadding(0, dp(3), 0, dp(20)); layout.addView(subtitle);

        LinearLayout hero = new LinearLayout(this);
        hero.setOrientation(LinearLayout.VERTICAL); hero.setGravity(android.view.Gravity.CENTER_HORIZONTAL);
        hero.setPadding(dp(18), dp(18), dp(18), dp(12)); hero.setBackground(cardBackground());
        ImageButton micIcon = new ImageButton(this);
        micIcon.setImageResource(android.R.drawable.ic_btn_speak_now);
        micIcon.setColorFilter(CYAN);
        micIcon.setScaleType(android.widget.ImageView.ScaleType.CENTER_INSIDE);
        micIcon.setPadding(dp(14), dp(14), dp(14), dp(14));
        micIcon.setBackgroundColor(Color.TRANSPARENT);
        micIcon.setClickable(false);
        micIcon.setFocusable(false);
        micIcon.setContentDescription(getString(R.string.virtual_microphone));
        hero.addView(micIcon, new LinearLayout.LayoutParams(dp(64), dp(64)));
        TextView heroTitle = new TextView(this);
        heroTitle.setText(getString(R.string.virtual_microphone)); heroTitle.setTextSize(19);
        heroTitle.setTypeface(null, android.graphics.Typeface.BOLD); heroTitle.setTextColor(TEXT);
        heroTitle.setGravity(android.view.Gravity.CENTER); hero.addView(heroTitle);
        status = new TextView(this);
        status.setTextColor(CYAN); status.setGravity(android.view.Gravity.CENTER);
        status.setPadding(0, dp(8), 0, dp(8)); hero.addView(status);
        waveform = new WaveformView(); hero.addView(waveform, new LinearLayout.LayoutParams(-1, dp(76)));
        android.widget.FrameLayout heroContainer = new android.widget.FrameLayout(this);
        heroContainer.addView(hero, new android.widget.FrameLayout.LayoutParams(-1, -2));
        layout.addView(heroContainer);

        com.fox3000foxy.voracle.engine.VoiceCatalog catalog = new com.fox3000foxy.voracle.engine.VoiceCatalog(this);
        Map<String, String> packNames = new HashMap<>();
        for (com.fox3000foxy.voracle.engine.VoicePackStore.Pack pack : catalog.getPacks())
            packNames.put(pack.getPackId(), pack.getName());
        ArrayList<String> voiceIdList = new ArrayList<>();
        ArrayList<String> voiceNameList = new ArrayList<>();
        for (com.fox3000foxy.voracle.engine.VoiceCatalog.Voice voice : catalog.getVoices()) {
            voiceIdList.add(voice.getId());
            String label = voice.getLabel();
            String packId = voice.getPackId();
            if (packId != null)
                label = getString(R.string.pack_voice_label, packNames.getOrDefault(packId, packId), label);
            voiceNameList.add(label);
        }
        String[] voiceIds = voiceIdList.toArray(new String[0]);
        String[] voiceNames = voiceNameList.toArray(new String[0]);
        // Per-voice icons (validated by VoicePackStore at import): voice icon,
        // else pack icon, else the generic app-icon fallback. Decoded once up
        // front at a small size; the store bounds-checked them at <=512px.
        final android.graphics.Bitmap[] voiceIcons = new android.graphics.Bitmap[catalog.getVoices().size()];
        java.util.Map<String, com.fox3000foxy.voracle.engine.VoicePackStore.Pack> packsById = new HashMap<>();
        for (com.fox3000foxy.voracle.engine.VoicePackStore.Pack pack : catalog.getPacks())
            packsById.put(pack.getPackId(), pack);
        for (int i = 0; i < catalog.getVoices().size(); i++) {
            com.fox3000foxy.voracle.engine.VoiceCatalog.Voice voice = catalog.getVoices().get(i);
            java.io.File icon = voice.getIconFile();
            if (icon == null && voice.getPackId() != null) {
                com.fox3000foxy.voracle.engine.VoicePackStore.Pack pack = packsById.get(voice.getPackId());
                if (pack != null) icon = pack.getIconFile();
            }
            voiceIcons[i] = decodePackIcon(icon, 96);
        }
        String selectedVoice = catalog.resolve(settings.getString("selectedVoiceId",null)).getId();
        settings.edit().putString("selectedVoiceId",selectedVoice).apply();
        if (voiceIds.length > 1) {
        section(layout, getString(R.string.section_voices));
        Spinner voiceSelector = new Spinner(this);
        voiceSelector.setAdapter(new ArrayAdapter<String>(this, android.R.layout.simple_spinner_dropdown_item, voiceNames) {
            @Override public View getView(int position, View convertView, android.view.ViewGroup parent) {
                return voiceRow(position, convertView, voiceNames, voiceIcons);
            }
            @Override public View getDropDownView(int position, View convertView, android.view.ViewGroup parent) {
                return voiceRow(position, convertView, voiceNames, voiceIcons);
            }
        });
        voiceSelector.setSelection(Math.max(0, java.util.Arrays.asList(voiceIds).indexOf(settings.getString("selectedVoiceId",selectedVoice))));
        voiceSelector.setOnItemSelectedListener(new android.widget.AdapterView.OnItemSelectedListener() {
            public void onItemSelected(android.widget.AdapterView<?> parent, android.view.View view, int index, long id) {
                String voice = voiceIds[index];
                if (!voice.equals(settings.getString("selectedVoiceId",selectedVoice))) {
                    settings.edit().putString("selectedVoiceId",voice).apply();
                }
            }
            public void onNothingSelected(android.widget.AdapterView<?> parent) {}
        });
        layout.addView(voiceSelector);
        }
        section(layout, getString(R.string.section_voice_packs));
        Button importButton = new Button(this);
        importButton.setText(getString(R.string.import_voice_pack));
        importButton.setAllCaps(false);
        importButton.setOnClickListener(v -> importVoicePack());
        layout.addView(importButton);
        if (catalog.getPacks().isEmpty()) {
            TextView none = new TextView(this);
            none.setText(getString(R.string.no_imported_packs));
            none.setTextColor(MUTED);
            none.setPadding(0, dp(8), 0, 0);
            layout.addView(none);
        }
        for (com.fox3000foxy.voracle.engine.VoicePackStore.Pack pack : catalog.getPacks()) {
            LinearLayout row = new LinearLayout(this);
            row.setOrientation(LinearLayout.HORIZONTAL);
            row.setGravity(android.view.Gravity.CENTER_VERTICAL);
            ImageView packIcon = new ImageView(this);
            android.graphics.Bitmap packBitmap = decodePackIcon(pack.getIconFile(), 96);
            if (packBitmap != null) packIcon.setImageBitmap(packBitmap);
            else packIcon.setImageResource(R.drawable.voracle_public);
            packIcon.setScaleType(ImageView.ScaleType.CENTER_CROP);
            packIcon.setContentDescription(getString(R.string.pack_icon_cd, pack.getName()));
            row.addView(packIcon, new LinearLayout.LayoutParams(dp(40), dp(40)));
            TextView packLabel = new TextView(this);
            packLabel.setText(getString(R.string.pack_version_label, pack.getName(), pack.getVersion()));
            packLabel.setTextColor(TEXT);
            row.addView(packLabel, new LinearLayout.LayoutParams(0, -2, 1));
            Button deleteButton = new Button(this);
            deleteButton.setText(getString(R.string.delete));
            deleteButton.setAllCaps(false);
            deleteButton.setOnClickListener(v -> confirmDeletePack(pack));
            row.addView(deleteButton, new LinearLayout.LayoutParams(-2, -2));
            layout.addView(row);
        }
        section(layout, getString(R.string.section_controls));
        monitorButton = new ImageButton(this);
        monitorButton.setScaleType(android.widget.ImageView.ScaleType.CENTER_INSIDE);
        monitorButton.setPadding(dp(12), dp(12), dp(12), dp(12));
        monitorButton.setBackgroundColor(android.graphics.Color.TRANSPARENT);
        updateMonitorIcon();
        monitorButton.setOnClickListener(v -> {
            if (!VirtualMicControls.active()) return;
            boolean checked = !settings.getBoolean("monitor", false);
            settings.edit().putBoolean("monitor", checked).apply();
            updateMonitorIcon();
            // Monitoring is a secondary output of the virtual microphone only.
            // Never start or stop the conversion engine from the speaker button.
        });
        android.widget.FrameLayout.LayoutParams monitorParams =
                new android.widget.FrameLayout.LayoutParams(dp(44), dp(44),
                        android.view.Gravity.TOP | android.view.Gravity.END);
        monitorParams.topMargin = dp(8);
        monitorParams.rightMargin = dp(8);
        heroContainer.addView(monitorButton, monitorParams);
        // Compact pitch stepper, opposite the monitoring icon.
        LinearLayout pitchControls = new LinearLayout(this);
        pitchControls.setOrientation(LinearLayout.HORIZONTAL);
        pitchControls.setGravity(android.view.Gravity.CENTER_VERTICAL);
        pitchControls.setPadding(dp(3), 0, dp(3), 0);
        GradientDrawable pitchBackground = new GradientDrawable();
        pitchBackground.setColor(SURFACE);
        pitchBackground.setCornerRadius(dp(10));
        pitchControls.setBackground(pitchBackground);
        TextView pitchValue = new TextView(this);
        pitchValue.setTextColor(TEXT);
        pitchValue.setTextSize(12);
        pitchValue.setGravity(android.view.Gravity.CENTER);
        pitchValue.setMinWidth(dp(38));
        pitchValue.setText(getString(R.string.pitch_value, settings.getInt("pitch", 0)));
        TextView pitchMinus = new TextView(this);
        pitchMinus.setText("−");
        pitchMinus.setTextColor(CYAN);
        pitchMinus.setTextSize(20);
        pitchMinus.setGravity(android.view.Gravity.CENTER);
        pitchMinus.setContentDescription(getString(R.string.pitch_decrease_cd));
        TextView pitchPlus = new TextView(this);
        pitchPlus.setText("+");
        pitchPlus.setTextColor(CYAN);
        pitchPlus.setTextSize(20);
        pitchPlus.setGravity(android.view.Gravity.CENTER);
        pitchPlus.setContentDescription(getString(R.string.pitch_increase_cd));
        pitchMinus.setOnClickListener(v -> {
            int value = Math.max(-12, settings.getInt("pitch", 0) - 1);
            settings.edit().putInt("pitch", value).apply();
            pitchValue.setText(getString(R.string.pitch_value, value));
        });
        pitchPlus.setOnClickListener(v -> {
            int value = Math.min(12, settings.getInt("pitch", 0) + 1);
            settings.edit().putInt("pitch", value).apply();
            pitchValue.setText(getString(R.string.pitch_value, value));
        });
        pitchControls.addView(pitchMinus, new LinearLayout.LayoutParams(dp(32), dp(44)));
        pitchControls.addView(pitchValue, new LinearLayout.LayoutParams(dp(42), dp(44)));
        pitchControls.addView(pitchPlus, new LinearLayout.LayoutParams(dp(32), dp(44)));
        android.widget.FrameLayout.LayoutParams pitchParams =
                new android.widget.FrameLayout.LayoutParams(-2, dp(44),
                        android.view.Gravity.TOP | android.view.Gravity.START);
        pitchParams.topMargin = dp(8);
        pitchParams.leftMargin = dp(8);
        heroContainer.addView(pitchControls, pitchParams);
        settings.edit().putBoolean("voice", true).apply();
        slider(layout, getString(R.string.input_volume), "inputGain", 0, 200, 100, "%");
        slider(layout, getString(R.string.output_volume), "volume", 0, 200, 80, "%");

        section(layout, getString(R.string.section_noise));
        LinearLayout noiseRow = new LinearLayout(this);
        noiseRow.setOrientation(LinearLayout.HORIZONTAL);
        noiseCard(noiseRow, getString(R.string.noise_input), "pre", "preStrength", false, 100);
        noiseCard(noiseRow, getString(R.string.noise_output), "post", "postStrength", true, 70);
        layout.addView(noiseRow);

        // A separate in-app settings page keeps the main controls compact.
        ScrollView settingsScroll = new ScrollView(this);
        settingsScroll.setFillViewport(true);
        LinearLayout extra = new LinearLayout(this);
        extra.setOrientation(LinearLayout.VERTICAL);
        extra.setPadding(dp(20), dp(28), dp(20), dp(22));
        settingsScroll.addView(extra);
        LinearLayout settingsHeader = new LinearLayout(this);
        settingsHeader.setGravity(android.view.Gravity.CENTER_VERTICAL);
        TextView back = new TextView(this);
        back.setText("‹");
        back.setTextSize(32);
        back.setTextColor(CYAN);
        back.setGravity(android.view.Gravity.CENTER);
        back.setContentDescription(getString(R.string.back_to_controls_cd));
        settingsHeader.addView(back, new LinearLayout.LayoutParams(dp(48), dp(48)));
        back.setOnClickListener(v -> showSettings(false));
        TextView settingsTitle = new TextView(this);
        settingsTitle.setText(getString(R.string.advanced_settings));
        settingsTitle.setTextSize(22);
        settingsTitle.setTextColor(TEXT);
        settingsTitle.setTypeface(null, android.graphics.Typeface.BOLD);
        settingsHeader.addView(settingsTitle);
        extra.addView(settingsHeader);
        section(extra, getString(R.string.section_audio));
        outputRateSelector(extra);
        settingDescription(extra, getString(R.string.output_rate_description));
        if (Build.VERSION.SDK_INT >= 31) {
            slider(extra, getString(R.string.audio_buffer_next_start), "buffer", 40, 350, 350, " ms");
            settingDescription(extra, getString(R.string.audio_buffer_description));
        }
        {
            java.util.List<EnvironmentalEffects.Choice> environmental = EnvironmentalEffects.choices(this);
            if (!environmental.isEmpty()) {
                section(extra, getString(R.string.section_effects_experimental));
                TextView caption = new TextView(this);
                caption.setText(getString(R.string.env_caption));
                caption.setTextColor(MUTED);
                extra.addView(caption);
                Spinner effects = new Spinner(this);
                ArrayList<String> labels = new ArrayList<>();
                labels.add(getString(R.string.no_effect_dry));
                String[] ids = new String[environmental.size() + 1];
                ids[0] = "off";
                for (int i = 0; i < environmental.size(); i++) {
                    labels.add(localizedEnvPreset(environmental.get(i).id, environmental.get(i).label));
                    ids[i + 1] = environmental.get(i).id;
                }
                ArrayAdapter<String> effectAdapter = new ArrayAdapter<>(this,
                        android.R.layout.simple_spinner_item, labels);
                effectAdapter.setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item);
                effects.setAdapter(effectAdapter);
                String current = settings.getString("environmentProfile", "off");
                for (int i = 0; i < ids.length; i++)
                    if (ids[i].equals(current)) { effects.setSelection(i); break; }
                LinearLayout effectControls = new LinearLayout(this);
                effectControls.setOrientation(LinearLayout.VERTICAL);
                effects.setOnItemSelectedListener(new android.widget.AdapterView.OnItemSelectedListener() {
                    @Override public void onItemSelected(android.widget.AdapterView<?> parent, View view, int position, long id) {
                        if (!ids[position].equals(settings.getString("environmentProfile", "off")))
                            settings.edit().putString("environmentProfile", ids[position]).apply();
                        populateEnvironmentControls(effectControls, ids[position]);
                    }
                    @Override public void onNothingSelected(android.widget.AdapterView<?> parent) {}
                });
                extra.addView(effects);
                extra.addView(effectControls);
                populateEnvironmentControls(effectControls, current);
            }
        }
        settingsScroll.setVisibility(View.GONE);
        root.addView(settingsScroll, new LinearLayout.LayoutParams(-1, 0, 1));
        mainPage = scroll;
        settingsPage = settingsScroll;

        LinearLayout bottom = new LinearLayout(this);
        bottom.setPadding(dp(20), dp(10), dp(20), dp(16)); bottom.setBackgroundColor(BG);
        virtual = new Button(this);
        virtual.setAllCaps(false); virtual.setTextSize(15);
        virtual.setText(getString(R.string.virtual_enable)); virtual.setTextColor(Color.rgb(4, 33, 29));
        virtual.setBackground(tintedBackground());
        virtual.setOnClickListener(v -> {
            if (VirtualMicControls.hasRoute()) VirtualMicControls.finish(this, null, true);
            else if (virtualReady()) {
                if (ConversionService.active) {
                    ConversionService.status = getString(R.string.status_switching_to_virtual); ConversionService.statusIsError = false;
                    startService(new Intent(this, ConversionService.class)
                            .setAction(ConversionService.STOP));
                    final long deadline = android.os.SystemClock.uptimeMillis() + 8000;
                    final Runnable[] wait = new Runnable[1];
                    wait[0] = () -> {
                        if (!ConversionService.active) VirtualMicControls.arm(this);
                        else if (android.os.SystemClock.uptimeMillis() < deadline)
                            main.postDelayed(wait[0], 100);
                        else { ConversionService.status = getString(R.string.status_conversion_still_active); ConversionService.statusIsError = true; }
                    };
                    main.postDelayed(wait[0], 100);
                } else VirtualMicControls.arm(this);
            }
            else enableVirtualNotice();
        });
        bottom.addView(virtual, new LinearLayout.LayoutParams(-1, dp(56)));
        root.addView(bottom);
        bottomControls = bottom;
    }

    private Object settingsBack;
    @android.annotation.TargetApi(33)
    private void updateSettingsBack(boolean show) {
        if (show) {
            android.window.OnBackInvokedCallback callback = () -> showSettings(false);
            settingsBack = callback;
            getOnBackInvokedDispatcher().registerOnBackInvokedCallback(
                    android.window.OnBackInvokedDispatcher.PRIORITY_DEFAULT, callback);
        } else if (settingsBack != null) {
            getOnBackInvokedDispatcher().unregisterOnBackInvokedCallback(
                    (android.window.OnBackInvokedCallback) settingsBack);
            settingsBack = null;
        }
    }

    private void showSettings(boolean show) {
        if (Build.VERSION.SDK_INT >= 33 && showingSettings != show) updateSettingsBack(show);
        showingSettings = show;
        mainPage.setVisibility(show ? View.GONE : View.VISIBLE);
        bottomControls.setVisibility(show ? View.GONE : View.VISIBLE);
        settingsPage.setVisibility(show ? View.VISIBLE : View.GONE);
    }

    // Android 8-12 require the legacy back callback.
    @SuppressWarnings("deprecation")
    @Override public void onBackPressed() {
        if (showingSettings) showSettings(false);
        else super.onBackPressed();
    }

    private GradientDrawable cardBackground() {
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(SURFACE);
        bg.setCornerRadius(dp(14));
        bg.setStroke(dp(1), Color.rgb(39, 56, 70));
        return bg;
    }

    private GradientDrawable tintedBackground() {
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(CYAN);
        bg.setCornerRadius(dp(14));
        return bg;
    }

    private void section(LinearLayout layout, String heading) {
        TextView label = new TextView(this);
        label.setText(heading);
        label.setTextSize(12);
        label.setLetterSpacing(needsLetterSpacing() ? .10f : 0f);
        label.setTypeface(null, android.graphics.Typeface.BOLD);
        label.setTextColor(CYAN);
        label.setPadding(0, dp(24), 0, dp(12));
        layout.addView(label);
    }

    // Ambience preset labels are bundled in assets/environmental/manifest.json;
    // map known ids to localized string resources, fall back to the asset label.
    private String localizedEnvPreset(String id, String fallback) {
        switch (id) {
            case "home": return getString(R.string.env_preset_home);
            case "outdoor_forest": return getString(R.string.env_preset_outdoor_forest);
            case "outdoor_wind": return getString(R.string.env_preset_outdoor_wind);
            case "outdoor_windy": return getString(R.string.env_preset_outdoor_windy);
            case "outdoor_rain": return getString(R.string.env_preset_outdoor_rain);
            case "outdoor_umbrella": return getString(R.string.env_preset_outdoor_umbrella);
            case "outdoor_summer_rain": return getString(R.string.env_preset_outdoor_summer_rain);
            case "outdoor_meadow": return getString(R.string.env_preset_outdoor_meadow);
            case "outdoor_forest_wind": return getString(R.string.env_preset_outdoor_forest_wind);
            case "outdoor_puddles": return getString(R.string.env_preset_outdoor_puddles);
            default: return fallback;
        }
    }

    // Letter-spacing breaks joining Arabic script (and is meaningless for
    // other non-Latin scripts); only apply it to Latin-script headings.
    private boolean needsLetterSpacing() {
        String loc = getResources().getConfiguration().getLocales().get(0).toLanguageTag();
        return !(loc.startsWith("ar") || loc.startsWith("fa") || loc.startsWith("ur")
                || loc.startsWith("hi") || loc.startsWith("zh") || loc.startsWith("ja")
                || loc.startsWith("ko") || loc.startsWith("th"));
    }

    private int dp(float value) {
        return Math.round(value * getResources().getDisplayMetrics().density);
    }

    private final class WaveformView extends View {
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Path path = new Path();
        private final float[] visualRange = {0.08f, 0.08f};
        WaveformView() { super(MainActivity.this); }
        @Override protected void onDraw(Canvas canvas) {
            super.onDraw(canvas);
            float w = getWidth(), h = getHeight();
            paint.setColor(SURFACE);
            canvas.drawRoundRect(0, dp(8), w, h - dp(8), dp(18), dp(18), paint);
            paint.setStyle(Paint.Style.STROKE);
            paint.setStrokeWidth(dp(2));
            for (int channel = 0; channel < 2; channel++) {
                float[] samples = channel == 0 ? ConversionService.inputWave : ConversionService.outputWave;
                paint.setColor(channel == 0 ? CYAN : Color.rgb(124, 92, 255));
                path.reset();
                float center = h * (channel == 0 ? .31f : .69f);
                float scale = h * .17f;
                float peak = 0f;
                for (float sample : samples) peak = Math.max(peak, Math.abs(sample));
                // Separate visual auto-gain: Beatrice's output is often quieter than the mic.
                // This changes only the display, never the audio signal.
                visualRange[channel] = Math.max(0.008f,
                        Math.max(peak, visualRange[channel] * 0.985f));
                float displayGain = 0.85f / visualRange[channel];
                for (int i = 0; i < samples.length; i++) {
                    float x = samples.length <= 1 ? 0 : i * (w / (samples.length - 1));
                    float y = center - Math.max(-1f, Math.min(1f, samples[i] * displayGain)) * scale;
                    if (i == 0) path.moveTo(x, y); else path.lineTo(x, y);
                }
                canvas.drawPath(path, paint);
            }
            paint.setStyle(Paint.Style.FILL);
        }
    }

    private void addInputSelector(LinearLayout layout) {
        ArrayList<String> names = new ArrayList<>();
        ArrayList<Integer> ids = new ArrayList<>();
        java.util.HashSet<String> distinctNames = new java.util.HashSet<>();
        names.add(getString(R.string.input_automatic));
        ids.add(-1);
        AudioManager audio = getSystemService(AudioManager.class);
        for (AudioDeviceInfo device : audio.getDevices(AudioManager.GET_DEVICES_INPUTS)) {
            String name = device.getProductName().toString();
            distinctNames.add(name);
            names.add(getString(R.string.input_device_name, name, device.getId()));
            ids.add(device.getId());
        }
        // Multiple Android routes with the same product name are not distinct microphones.
        if (distinctNames.size() <= 1) return;
        Spinner spinner = new Spinner(this);
        ArrayAdapter<String> adapter = new ArrayAdapter<>(this,
                android.R.layout.simple_spinner_dropdown_item, names);
        spinner.setAdapter(adapter);
        spinner.setBackground(cardBackground());
        spinner.setContentDescription(getString(R.string.input_selector_cd));
        int selected = settings.getInt("inputDeviceId", -1);
        int position = ids.indexOf(selected);
        spinner.setSelection(position < 0 ? 0 : position);
        spinner.setOnItemSelectedListener(new android.widget.AdapterView.OnItemSelectedListener() {
            @Override public void onItemSelected(android.widget.AdapterView<?> parent,
                    android.view.View view, int index, long id) {
                settings.edit().putInt("inputDeviceId", ids.get(index)).apply();
            }
            @Override public void onNothingSelected(android.widget.AdapterView<?> parent) {}
        });
        layout.addView(spinner, new LinearLayout.LayoutParams(dp(148), dp(44)));
    }

    private void updateMonitorIcon() {
        boolean available = VirtualMicControls.active();
        boolean enabled = available && settings.getBoolean("monitor", false);
        monitorButton.setImageResource(enabled ? R.drawable.voracle_speaker_on : R.drawable.voracle_speaker_off);
        monitorButton.setColorFilter(enabled ? CYAN : MUTED);
        monitorButton.setAlpha(available ? 1f : .45f);
        monitorButton.setContentDescription(!available ? getString(R.string.monitor_unavailable_cd) :
                enabled ? getString(R.string.monitor_disable_cd) : getString(R.string.monitor_enable_cd));
    }

    private void settingDescription(LinearLayout layout, String description) {
        TextView detail = new TextView(this);
        detail.setText(description);
        detail.setTextSize(12);
        detail.setTextColor(MUTED);
        detail.setLineSpacing(dp(2), 1f);
        detail.setPadding(dp(4), dp(2), dp(4), dp(16));
        layout.addView(detail);
    }

    private void outputRateSelector(LinearLayout layout) {
        TextView caption = new TextView(this);
        caption.setText(getString(R.string.output_frequency));
        caption.setTextColor(MUTED);
        caption.setPadding(0, dp(10), 0, dp(3));
        layout.addView(caption);
        final int[] rates = {8000, 16000, 22050, 24000, 32000, 44100, 48000};
        final String[] labels = {"8 kHz", "16 kHz", getString(R.string.rate_22050), "24 kHz", "32 kHz", getString(R.string.rate_44100), "48 kHz"};
        Spinner selector = new Spinner(this);
        ArrayAdapter<String> adapter = new ArrayAdapter<>(this,
                android.R.layout.simple_spinner_item, labels);
        adapter.setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item);
        selector.setAdapter(adapter);
        int current = settings.getInt("outputRateHz",
                settings.getInt("outputRateKhz", 48) * 1000);
        int selected = rates.length - 1;
        for (int i = 0; i < rates.length; i++) if (rates[i] == current) selected = i;
        selector.setSelection(selected);
        selector.setOnItemSelectedListener(new android.widget.AdapterView.OnItemSelectedListener() {
            @Override public void onItemSelected(android.widget.AdapterView<?> parent, View view,
                                                 int position, long id) {
                if (settings.getInt("outputRateHz", -1) != rates[position])
                    settings.edit().putInt("outputRateHz", rates[position]).apply();
            }
            @Override public void onNothingSelected(android.widget.AdapterView<?> parent) {}
        });
        layout.addView(selector);
    }

    private void noiseCard(LinearLayout row, String title, String toggleKey,
                           String strengthKey, boolean initial, int defaultStrength) {
        LinearLayout card = new LinearLayout(this);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setPadding(dp(10), dp(12), dp(10), dp(10));
        card.setBackground(cardBackground());
        LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(0, -2, 1);
        if (row.getChildCount() != 0) params.leftMargin = dp(10);
        row.addView(card, params);

        Switch enabled = new Switch(this);
        enabled.setText(title);
        enabled.setTextColor(TEXT);
        enabled.setTextSize(14);
        enabled.setChecked(settings.getBoolean(toggleKey, initial));
        card.addView(enabled, new LinearLayout.LayoutParams(-1, dp(44)));

        int strength = Math.max(0, Math.min(100,
                Math.round(settings.getInt(strengthKey, defaultStrength) / 10f) * 10));
        TextView value = new TextView(this);
        value.setText(strength + "%");
        value.setTextColor(MUTED);
        value.setGravity(android.view.Gravity.CENTER);
        card.addView(value);
        SeekBar bar = new SeekBar(this);
        bar.setMax(10);
        bar.setProgress(strength / 10);
        bar.setProgressTintList(android.content.res.ColorStateList.valueOf(CYAN));
        bar.setThumbTintList(android.content.res.ColorStateList.valueOf(CYAN));
        bar.setContentDescription(getString(R.string.noise_strength_cd, title));
        bar.setEnabled(enabled.isChecked());
        bar.setAlpha(enabled.isChecked() ? 1f : .4f);
        card.addView(bar);
        enabled.setOnCheckedChangeListener((button, checked) -> {
            settings.edit().putBoolean(toggleKey, checked).apply();
            bar.setEnabled(checked);
            bar.setAlpha(checked ? 1f : .4f);
        });
        bar.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override public void onStartTrackingTouch(SeekBar b) {}
            @Override public void onStopTrackingTouch(SeekBar b) {}
            @Override public void onProgressChanged(SeekBar b, int progress, boolean fromUser) {
                int percent = progress * 10;
                value.setText(percent + "%");
                if (fromUser) settings.edit().putInt(strengthKey, percent).apply();
            }
        });
    }

    private void toggle(LinearLayout layout, String label, String key, boolean initial) {
        Switch control = new Switch(this);
        control.setText(label);
        control.setTextColor(TEXT);
        control.setPadding(dp(14), dp(13), dp(14), dp(13));
        control.setBackground(cardBackground());
        control.setChecked(settings.getBoolean(key, initial));
        control.setOnCheckedChangeListener((button, checked) -> settings.edit().putBoolean(key, checked).apply());
        LinearLayout.LayoutParams controlParams = new LinearLayout.LayoutParams(-1, -2);
        controlParams.bottomMargin = dp(8);
        layout.addView(control, controlParams);
    }

    private void populateEnvironmentControls(LinearLayout layout, String id) {
        layout.removeAllViews();
        if ("off".equals(id)) return;
        String k = "env_" + id + "_";
        slider(layout,getString(R.string.env_ambience_volume),k+"ambience",0,200,100,"%");
        slider(layout,getString(R.string.env_voice_gain),k+"voice",-12,6,0," dB");
        slider(layout,getString(R.string.env_filter_intensity),k+"intensity",0,100,100,"%");
        slider(layout,getString(R.string.env_high_pass),k+"hp",20,1000,20," Hz");
        slider(layout,getString(R.string.env_low_pass),k+"lp",2000,12000,12000," Hz");
        Button reset = new Button(this);
        reset.setText(getString(R.string.reset));
        reset.setOnClickListener(v -> {
            var edit=settings.edit();
            for(String suffix:new String[]{"ambience","voice","intensity","hp","lp"}) edit.remove(k+suffix);
            edit.apply();
            populateEnvironmentControls(layout,id);
        });
        layout.addView(reset);
    }

    private void slider(LinearLayout layout, String label, String key, int min, int max,
                        int initial, String unit) {
        TextView caption = new TextView(this);
        final int step = ("inputGain".equals(key) || "volume".equals(key)) ? 5 : 1;
        int value = Math.max(min, Math.min(max,
                min + Math.round((settings.getInt(key, initial) - min) / (float) step) * step));
        caption.setText(label + ": " + value + unit);
        caption.setTextColor(MUTED);
        caption.setPadding(0, dp(10), 0, dp(3));
        layout.addView(caption);
        SeekBar control = new SeekBar(this);
        control.setProgressTintList(android.content.res.ColorStateList.valueOf(CYAN));
        control.setThumbTintList(android.content.res.ColorStateList.valueOf(CYAN));
        control.setMax((max - min) / step);
        control.setProgress((value - min) / step);
        control.setContentDescription(label);
        control.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override public void onStartTrackingTouch(SeekBar bar) {}
            @Override public void onStopTrackingTouch(SeekBar bar) {}
            @Override public void onProgressChanged(SeekBar bar, int progress, boolean fromUser) {
                int current = min + progress * step;
                caption.setText(label + ": " + current + unit);
                if (fromUser) settings.edit().putInt(key, current).apply();
            }
        });
        layout.addView(control);
    }

    @Override protected void onStart() {
        super.onStart();
        refresh.run();
        VirtualMicControls.show(this, null);
    }

    @Override public void onTrimMemory(int level) {
        super.onTrimMemory(level);
        if (level >= android.content.ComponentCallbacks2.TRIM_MEMORY_UI_HIDDEN)
            ConversionService.releaseIdlePreload(this);
    }

    @Override protected void onStop() {
        main.removeCallbacks(refresh);
        super.onStop();
    }

    private boolean virtualReady() {
        return settings.getBoolean("virtualNotice", false) && VirtualMicControls.shizukuReady();
    }

    private void enableVirtualNotice() {
        settings.edit().putBoolean("virtualNotice", true).apply();
        boolean mic = checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED;
        boolean notice = Build.VERSION.SDK_INT >= 33 &&
                checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED;
        if (mic || notice) {
            requestPermissions(Build.VERSION.SDK_INT >= 33 ?
                    new String[]{Manifest.permission.RECORD_AUDIO, Manifest.permission.POST_NOTIFICATIONS} :
                    new String[]{Manifest.permission.RECORD_AUDIO}, VIRTUAL_PERMISSIONS);
        } else {
            connectShizuku();
        }
    }

    private void connectShizuku() {
        if (!VirtualMicControls.shizukuConnected()) {
            ConversionService.status = getString(R.string.status_start_shizuku); ConversionService.statusIsError = true;
        } else if (!VirtualMicControls.shizukuReady()) {
            if (!VirtualMicControls.requestShizukuPermission(VIRTUAL_PERMISSIONS))
                ConversionService.status = getString(R.string.status_shizuku_disconnected); ConversionService.statusIsError = true;
        } else {
            ConversionService.status = getString(R.string.status_virtual_in_shade); ConversionService.statusIsError = true;
        }
        VirtualMicControls.show(this, null);
    }

    private void requestStart() {
        boolean microphone = checkSelfPermission(Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED;
        boolean notification = Build.VERSION.SDK_INT >= 33 &&
                checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED &&
                !settings.getBoolean("notificationAsked", false);
        if (notification) {
            settings.edit().putBoolean("notificationAsked", true).apply();
            requestPermissions(new String[]{Manifest.permission.RECORD_AUDIO, Manifest.permission.POST_NOTIFICATIONS},
                    MIC_PERMISSION);
        } else if (!microphone) {
            requestPermissions(new String[]{Manifest.permission.RECORD_AUDIO}, MIC_PERMISSION);
        } else {
            launchService();
        }
    }

    private void launchService() {
        if (VirtualMicControls.prepared()) VirtualMicControls.begin(this);
        else if (!VirtualMicControls.arming()) startForegroundService(new Intent(this, ConversionService.class));
    }

    @Override public void onRequestPermissionsResult(int code, String[] permissions, int[] results) {
        super.onRequestPermissionsResult(code, permissions, results);
        if (code == VIRTUAL_PERMISSIONS) {
            connectShizuku();
            return;
        }
        if (code != MIC_PERMISSION) return;
        if (checkSelfPermission(Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED) launchService();
        else { ConversionService.status = getString(R.string.status_mic_permission_denied); ConversionService.statusIsError = true; }
    }

    // ---- Runtime voice packs ----

    /** Bounds-checked, downsampled decode of a store-validated pack icon. */
    private static android.graphics.Bitmap decodePackIcon(java.io.File file, int maxPx) {
        if (file == null || !file.isFile()) return null;
        try {
            android.graphics.BitmapFactory.Options bounds = new android.graphics.BitmapFactory.Options();
            bounds.inJustDecodeBounds = true;
            android.graphics.BitmapFactory.decodeFile(file.getAbsolutePath(), bounds);
            if (bounds.outWidth <= 0 || bounds.outHeight <= 0) return null;
            if (bounds.outWidth > com.fox3000foxy.voracle.engine.VoicePackStore.MAX_ICON_DIMENSION
                    || bounds.outHeight > com.fox3000foxy.voracle.engine.VoicePackStore.MAX_ICON_DIMENSION)
                return null;
            int sample = 1;
            while (bounds.outWidth / (sample * 2) >= maxPx && bounds.outHeight / (sample * 2) >= maxPx)
                sample *= 2;
            android.graphics.BitmapFactory.Options options = new android.graphics.BitmapFactory.Options();
            options.inSampleSize = sample;
            return android.graphics.BitmapFactory.decodeFile(file.getAbsolutePath(), options);
        } catch (Exception e) {
            return null;
        }
    }

    private View voiceRow(int position, View convertView, String[] labels, android.graphics.Bitmap[] icons) {
        LinearLayout row;
        ImageView icon;
        TextView label;
        if (convertView instanceof LinearLayout && ((LinearLayout) convertView).getChildCount() == 2
                && ((LinearLayout) convertView).getChildAt(0) instanceof ImageView) {
            row = (LinearLayout) convertView;
            icon = (ImageView) row.getChildAt(0);
            label = (TextView) row.getChildAt(1);
        } else {
            row = new LinearLayout(this);
            row.setOrientation(LinearLayout.HORIZONTAL);
            row.setGravity(android.view.Gravity.CENTER_VERTICAL);
            icon = new ImageView(this);
            icon.setScaleType(ImageView.ScaleType.CENTER_CROP);
            row.addView(icon, new LinearLayout.LayoutParams(dp(36), dp(36)));
            label = new TextView(this);
            label.setTextColor(TEXT);
            label.setPadding(dp(10), 0, 0, 0);
            row.addView(label, new LinearLayout.LayoutParams(0, -2, 1));
        }
        android.graphics.Bitmap bitmap = position < icons.length ? icons[position] : null;
        if (bitmap != null) icon.setImageBitmap(bitmap);
        else icon.setImageResource(R.drawable.voracle_public);
        icon.setContentDescription(null);
        label.setText(labels[position]);
        return row;
    }

    private void importVoicePack() {
        Intent picker = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        picker.addCategory(Intent.CATEGORY_OPENABLE);
        picker.setType("application/zip");
        try {
            startActivityForResult(picker, IMPORT_PACK);
        } catch (Exception e) {
            android.widget.Toast.makeText(this, getString(R.string.no_file_picker), android.widget.Toast.LENGTH_SHORT).show();
        }
    }

    @Override protected void onActivityResult(int code, int result, Intent data) {
        super.onActivityResult(code, result, data);
        if (code != IMPORT_PACK || result != RESULT_OK || data == null || data.getData() == null) return;
        Uri uri = data.getData();
        // Copy off the UI thread: packs can be up to 2 GiB uncompressed.
        new Thread(() -> {
            File tmp = null;
            try {
                tmp = File.createTempFile("pack-import-", ".zip", getCacheDir());
                try (java.io.InputStream in = getContentResolver().openInputStream(uri);
                     FileOutputStream out = new FileOutputStream(tmp)) {
                    if (in == null) throw new java.io.IOException(getString(R.string.status_cannot_read_file));
                    byte[] buffer = new byte[64 * 1024];
                    int n;
                    while ((n = in.read(buffer)) >= 0) out.write(buffer, 0, n);
                }
                com.fox3000foxy.voracle.engine.VoicePackStore store =
                        new com.fox3000foxy.voracle.engine.VoicePackStore(
                                new File(getFilesDir(), "voice-packs"),
                                (id, args) -> getString(id, args));
                com.fox3000foxy.voracle.engine.VoicePackStore.Pack pack = store.importZip(tmp);
                // A fresh adapter is required before the new voices resolve.
                ConversionService.releaseIdlePreload(this);
                main.post(() -> restartActivity());
                main.post(() -> android.widget.Toast.makeText(MainActivity.this,
                        getString(R.string.imported_pack, pack.getName()), android.widget.Toast.LENGTH_LONG).show());
            } catch (Exception e) {
                final String message = e.getMessage() == null ? e.getClass().getSimpleName() : e.getMessage();
                main.post(() -> android.widget.Toast.makeText(MainActivity.this,
                        getString(R.string.import_failed, message), android.widget.Toast.LENGTH_LONG).show());
            } finally {
                if (tmp != null) tmp.delete();
            }
        }, "voracle-pack-import").start();
    }

    private void restartActivity() {
        finish();
        startActivity(new Intent(this, MainActivity.class));
    }

    private void confirmDeletePack(com.fox3000foxy.voracle.engine.VoicePackStore.Pack pack) {
        new AlertDialog.Builder(this)
                .setTitle(getString(R.string.delete_pack_title))
                .setMessage(getString(R.string.delete_pack_message, pack.getName()))
                .setPositiveButton(getString(R.string.delete), (dialog, which) -> deleteVoicePack(pack))
                .setNegativeButton(getString(R.string.cancel), null)
                .show();
    }

    private void deleteVoicePack(com.fox3000foxy.voracle.engine.VoicePackStore.Pack pack) {
        new Thread(() -> {
            boolean deleted;
            try {
                com.fox3000foxy.voracle.engine.VoicePackStore store =
                        new com.fox3000foxy.voracle.engine.VoicePackStore(
                                new File(getFilesDir(), "voice-packs"),
                                (id, args) -> getString(id, args));
                deleted = store.delete(pack.getPackId());
            } catch (Exception e) {
                deleted = false;
            }
            if (deleted) {
                // Fall back to a built-in voice if the selection belonged to this pack.
                String selected = settings.getString("selectedVoiceId", null);
                if (selected != null && selected.startsWith(pack.getPackId() + ":")) {
                    String fallback = new com.fox3000foxy.voracle.engine.VoiceCatalog(MainActivity.this).getDefaultVoice().getId();
                    settings.edit().putString("selectedVoiceId", fallback).apply();
                }
                ConversionService.releaseIdlePreload(this);
                main.post(() -> restartActivity());
            } else {
                main.post(() -> android.widget.Toast.makeText(MainActivity.this,
                        getString(R.string.could_not_delete_pack), android.widget.Toast.LENGTH_SHORT).show());
            }
        }, "voracle-pack-delete").start();
    }

}
