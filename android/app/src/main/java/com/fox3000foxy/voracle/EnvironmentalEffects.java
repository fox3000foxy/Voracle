package com.fox3000foxy.voracle;

import android.content.Context;
import android.util.Log;
import org.json.JSONArray;
import org.json.JSONObject;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.security.MessageDigest;
import java.util.ArrayList;
import java.util.List;

/** Optional experimental local Ogg Opus post-treatment for converted voice.
 * Prepared recordings are bundled in standard builds.
 */
public final class EnvironmentalEffects implements AutoCloseable {
    private static final String TAG = "VoracleEnv";
    private static final String ROOT = "environmental";
    private static boolean nativeReady;
    static {
        try { System.loadLibrary("voracle_environment"); nativeReady = true; }
        catch (LinkageError failure) { Log.w(TAG, "Native environmental mixer unavailable", failure); }
    }

    public static final class Choice {
        public final String id;
        public final String label;
        public Choice(String id, String label) { this.id = id; this.label = label; }
    }

    private long handle;
    private String profile;
    private int[] previous = {-1,-99,-1,-1,-1};
    private native void nativeAdjust(long handle,float a,float v,float w,float hp,float lp);
    private EnvironmentalEffects(long handle) { this.handle = handle; }
    private native long nativeCreate(String path, float voiceGainDb, float ambienceGainDb, float lowpassHz, int outputRate);
    private native void nativeProcess(long handle, float[] samples);
    private native long nativeUnderflows(long handle);
    private native void nativeDestroy(long handle);

    private static String assetText(Context context, String path) throws Exception {
        try (InputStream input = context.getAssets().open(path)) {
            return new String(input.readAllBytes(), java.nio.charset.StandardCharsets.UTF_8);
        }
    }

    public static List<Choice> choices(Context context) {
        ArrayList<Choice> choices = new ArrayList<>();
        if (!nativeReady) return choices;
        try {
            JSONArray entries = new JSONObject(assetText(context, ROOT + "/manifest.json"))
                    .getJSONArray("presets");
            for (int i = 0; i < entries.length(); i++) {
                JSONObject item = entries.getJSONObject(i);
                String id = item.getString("id");
                if (!id.matches("[a-z][a-z0-9_]{0,40}")) continue;
                JSONObject cfg = new JSONObject(assetText(context, ROOT + "/profiles/" + id + ".json"));
                String assetName = cfg.getString("asset");
                if (!assetName.matches("environmental/ambiences/[a-zA-Z0-9_.-]+[.]opus")) continue;
                try (InputStream ignored = context.getAssets().open(assetName)) {
                    choices.add(new Choice(id, item.getString("label")));
                }
            }
        } catch (Exception failure) {
            Log.w(TAG, "Ambiences not available", failure);
        }
        return choices;
    }

    private static String sha256(File file) throws Exception {
        MessageDigest md = MessageDigest.getInstance("SHA-256");
        try (InputStream input = new FileInputStream(file)) {
            byte[] buf = new byte[16384]; int n;
            while ((n = input.read(buf)) >= 0) if (n > 0) md.update(buf, 0, n);
        }
        StringBuilder text = new StringBuilder(64);
        for (byte b : md.digest()) text.append(String.format(java.util.Locale.ROOT, "%02x", b & 0xff));
        return text.toString();
    }

    /** Call on the conversion/control worker, never on a real-time mic callback. */
    public static EnvironmentalEffects open(Context context, String id, int outputRate) throws Exception {
        if (!nativeReady || id == null || "off".equals(id)) return null;
        if (outputRate != 24000 && outputRate != 48000) return null;
        if (!id.matches("[a-z][a-z0-9_]{0,40}")) return null;
        boolean approved = false;
        for (Choice choice : choices(context)) if (choice.id.equals(id)) { approved = true; break; }
        if (!approved) return null;
        JSONObject cfg = new JSONObject(assetText(context, ROOT + "/profiles/" + id + ".json"));
        if (!id.equals(cfg.getString("id")) || cfg.getInt("sample_rate") != 24000)
            throw new IllegalArgumentException(context.getString(R.string.error_unsupported_env_profile));
        String assetName = cfg.getString("asset");
        if (!assetName.matches("environmental/ambiences/[a-zA-Z0-9_.-]+[.]opus"))
            throw new IllegalArgumentException(context.getString(R.string.error_invalid_env_path));
        String hash = cfg.getString("sha256");
        if (!hash.matches("[0-9a-f]{64}")) throw new IllegalArgumentException(context.getString(R.string.error_missing_sha256));
        File destination = new File(context.getFilesDir(), "environmental/" + id + "-" + hash.substring(0, 12) + "-" + new File(assetName).getName());
        File parent = destination.getParentFile();
        if (!parent.isDirectory() && !parent.mkdirs()) throw new java.io.IOException(context.getString(R.string.error_create_env_dir));
        if (!destination.isFile() || destination.length() != cfg.getLong("asset_size_bytes") || !hash.equals(sha256(destination))) {
            File tmp = new File(parent, destination.getName() + ".tmp");
            try {
                try (InputStream input = context.getAssets().open(assetName);
                     FileOutputStream out = new FileOutputStream(tmp)) {
                    byte[] buf = new byte[16384]; int n;
                    while ((n = input.read(buf)) >= 0) if (n > 0) out.write(buf, 0, n);
                }
                if (tmp.length() != cfg.getLong("asset_size_bytes") || !hash.equals(sha256(tmp)))
                    throw new java.io.IOException(context.getString(R.string.error_ambience_checksum));
                if (destination.exists() && !destination.delete())
                    throw new java.io.IOException(context.getString(R.string.error_cannot_replace_ambience));
                if (!tmp.renameTo(destination)) throw new java.io.IOException(context.getString(R.string.error_cannot_cache_ambience));
            } finally { tmp.delete(); }
        }
        EnvironmentalEffects effect = new EnvironmentalEffects(0);
        effect.handle = effect.nativeCreate(destination.getAbsolutePath(),
                (float) cfg.optDouble("voice_gain_db", 0),
                (float) cfg.optDouble("ambience_gain_db", -45),
                (float) cfg.optDouble("voice_ambience_lowpass_hz", 0), outputRate);
        if (effect.handle == 0) throw new java.io.IOException(context.getString(R.string.error_opus_start));
        effect.profile = id;
        String prefix = "env_" + id + "_";
        effect.preferenceKeys = new String[]{prefix+"ambience",prefix+"voice",prefix+"intensity",prefix+"hp",prefix+"lp"};
        return effect;
    }

    private String[] preferenceKeys;

    /** Inference worker only. Applies to 24 or 48 kHz mono float output in-place. */
    public void process(float[] audio, android.content.SharedPreferences prefs) {
        if (handle == 0 || audio.length == 0) return;
        int a=prefs.getInt(preferenceKeys[0],100), v=prefs.getInt(preferenceKeys[1],0), w=prefs.getInt(preferenceKeys[2],100), hp=prefs.getInt(preferenceKeys[3],20), lp=prefs.getInt(preferenceKeys[4],12000);
        if(a!=previous[0]||v!=previous[1]||w!=previous[2]||hp!=previous[3]||lp!=previous[4]){
            nativeAdjust(handle,a,v,w,hp,lp);
            previous[0]=a;previous[1]=v;previous[2]=w;previous[3]=hp;previous[4]=lp;
        }
        nativeProcess(handle,audio);
    }
    public long underflows() { return handle == 0 ? 0 : nativeUnderflows(handle); }
    @Override public void close() {
        long previous = handle; handle = 0;
        if (previous != 0) nativeDestroy(previous);
    }
}
