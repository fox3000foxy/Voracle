package com.fox3000foxy.voracle;

import android.content.Context;
import java.io.*;
import java.security.MessageDigest;
import org.json.*;

final class PublicAssets {
    static JSONObject catalog(Context c) throws Exception {
        try (InputStream in = c.getAssets().open("voices.json")) {
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            byte[] b = new byte[4096]; int n;
            while ((n = in.read(b)) != -1) out.write(b, 0, n);
            return new JSONObject(out.toString("UTF-8"));
        }
    }
    static synchronized void prepare(Context c, String voice) throws IOException {
        try {
            JSONObject catalog = catalog(c);
            JSONObject models = catalog.getJSONObject("models");
            for (String key : new String[]{"asr","dit","fbank","gtm","vocos"})
                extract(c, models.getJSONObject(key), new File(c.getFilesDir(), "models_int8/"+key+".onnx"));
            JSONArray voices = catalog.getJSONArray("voices");
            for (int i=0;i<voices.length();i++) {
                JSONObject v=voices.getJSONObject(i);
                if (voice.equals(v.getString("id"))) {
                    if (!"vocos".equals(v.getJSONObject("vocoder").getString("type"))) throw new IOException("Unsupported vocoder");
                    extract(c,v.getJSONObject("embedding"),new File(c.getFilesDir(),"voices/"+voice+".f32"));
                    return;
                }
            }
            throw new IOException("Unknown voice");
        } catch (Exception e) { throw new IOException("Public assets",e); }
    }
    private static void extract(Context c, JSONObject item, File dest) throws Exception {
        String expected=item.getString("sha256");
        if(dest.isFile() && dest.length()==item.getLong("size") && expected.equals(hash(dest))) return;
        dest.getParentFile().mkdirs();
        File tmp=new File(dest.getPath()+".tmp");
        try {
            try(InputStream in=c.getAssets().open(item.getString("asset")); OutputStream out=new FileOutputStream(tmp)) {
                byte[] b=new byte[65536];int n;while((n=in.read(b))!=-1)out.write(b,0,n);
            }
            if(tmp.length()!=item.getLong("size") || !expected.equals(hash(tmp))) throw new IOException("Asset checksum");
            if(!tmp.renameTo(dest)) throw new IOException("Asset rename");
        } finally { tmp.delete(); }
    }
    private static String hash(File f) throws Exception {
        MessageDigest d=MessageDigest.getInstance("SHA-256");
        try(InputStream in=new FileInputStream(f)){byte[] b=new byte[65536];int n;while((n=in.read(b))!=-1)d.update(b,0,n);}
        StringBuilder s=new StringBuilder();for(byte b:d.digest())s.append(String.format(java.util.Locale.ROOT,"%02x",b&255));return s.toString();
    }
}
