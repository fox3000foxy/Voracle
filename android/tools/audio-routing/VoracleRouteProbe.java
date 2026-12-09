import android.content.Context;
import android.content.ContextWrapper;
import android.content.AttributionSource;
import android.media.AudioFormat;
import android.media.AudioAttributes;
import android.media.AudioManager;
import android.media.AudioTrack;
import android.os.Looper;
import java.lang.reflect.Method;
import java.io.DataInputStream;
import java.io.FileInputStream;
import java.io.IOException;
import java.net.InetSocketAddress;
import java.net.Socket;
import java.util.concurrent.ArrayBlockingQueue;
import java.util.concurrent.atomic.AtomicBoolean;

public class VoracleRouteProbe {
    public static void main(String[] args) throws Exception {
        try {
            run(Integer.parseInt(args[0]), Integer.parseInt(args[1]), args.length == 3 ? args[2] : null);
        } catch (Throwable failure) {
            failure.printStackTrace();
            System.exit(1);
        }
        System.exit(0);
    }

    private static void run(int uid, int seconds, String key) throws Exception {
        Looper.prepareMainLooper();
        Class<?> thread = Class.forName("android.app.ActivityThread");
        Object runtime = thread.getMethod("systemMain").invoke(null);
        Context system = (Context) thread.getMethod("getSystemContext").invoke(runtime);
        Context shell = system.createPackageContext("com.android.shell", 0);
        int shellUid = shell.getApplicationInfo().uid;
        if (shellUid != android.os.Process.myUid()) throw new IllegalStateException("Expected shell UID");
        Context context = new ContextWrapper(shell) {
            @Override public String getOpPackageName() {
                return shell.getPackageName();
            }
            @Override public AttributionSource getAttributionSource() {
                return new AttributionSource.Builder(shellUid).setPackageName(shell.getPackageName()).build();
            }
        };
        AudioManager manager = context.getSystemService(AudioManager.class);

        Class<?> rule = Class.forName("android.media.audiopolicy.AudioMixingRule");
        Class<?> ruleBuilder = Class.forName(rule.getName() + "$Builder");
        Object rules = ruleBuilder.getConstructor().newInstance();
        ruleBuilder.getMethod("setTargetMixRole", int.class).invoke(rules,
                rule.getField("MIX_ROLE_INJECTOR").getInt(null));
        ruleBuilder.getMethod("addMixRule", int.class, Object.class).invoke(rules,
                rule.getField("RULE_MATCH_UID").getInt(null), uid);
        Object builtRules = ruleBuilder.getMethod("build").invoke(rules);

        Class<?> mix = Class.forName("android.media.audiopolicy.AudioMix");
        Class<?> mixBuilder = Class.forName(mix.getName() + "$Builder");
        Object mixes = mixBuilder.getConstructor(rule).newInstance(builtRules);
        mixBuilder.getMethod("setRouteFlags", int.class).invoke(mixes,
                mix.getField("ROUTE_FLAG_LOOP_BACK").getInt(null));
        AudioFormat format = new AudioFormat.Builder().setSampleRate(48000)
                .setChannelMask(AudioFormat.CHANNEL_OUT_STEREO)
                .setEncoding(AudioFormat.ENCODING_PCM_16BIT).build();
        mixBuilder.getMethod("setFormat", AudioFormat.class).invoke(mixes, format);
        Object builtMix = mixBuilder.getMethod("build").invoke(mixes);

        Class<?> policy = Class.forName("android.media.audiopolicy.AudioPolicy");
        Class<?> policyBuilder = Class.forName(policy.getName() + "$Builder");
        Object policies = policyBuilder.getConstructor(Context.class).newInstance(context);
        policyBuilder.getMethod("addMix", mix).invoke(policies, builtMix);
        Object builtPolicy = policyBuilder.getMethod("build").invoke(policies);
        Method unregister = AudioManager.class.getMethod("unregisterAudioPolicyAsync", policy);
        int result = (Integer) AudioManager.class.getMethod("registerAudioPolicy", policy)
                .invoke(manager, builtPolicy);
        if (result != 0) throw new IllegalStateException("registerAudioPolicy: " + result);

        AudioTrack track = null;
        try {
            Method registration = mix.getDeclaredMethod("getRegistration");
            registration.setAccessible(true);
            String address = (String) registration.invoke(builtMix);
            AudioAttributes.Builder attrs = new AudioAttributes.Builder().setUsage(
                    AudioAttributes.class.getField("USAGE_VIRTUAL_SOURCE").getInt(null));
            AudioAttributes.Builder.class.getMethod("addTag", String.class).invoke(attrs, "addr=" + address);
            AudioTrack.Builder output = new AudioTrack.Builder()
                    .setAudioFormat(format)
                    .setAudioAttributes(attrs.build())
                    .setBufferSizeInBytes(48000 * 4 / 10);
            AudioTrack.Builder.class.getMethod("setContext", Context.class).invoke(output, context);
            track = output.build();
            if (track == null || track.getState() != AudioTrack.STATE_INITIALIZED)
                throw new IllegalStateException("Virtual track not initialized");
            track.play();
            System.out.println("Ready for UID " + uid);
            ArrayBlockingQueue<byte[]> pcm = new ArrayBlockingQueue<>(12);
            AtomicBoolean inputClosed = new AtomicBoolean(false);
            if (key != null) {
                Thread pump = new Thread(() -> {
                    try { readLive(key, pcm); }
                    finally { inputClosed.set(true); }
                }, "voracle-pcm");
                pump.setDaemon(true);
                pump.start();
            }
            short[] samples = new short[1920];
            int livePackets = 0;
            long started = System.nanoTime();
            for (int block = 0; block < seconds * 50; block++) {
                byte[] live = pcm.poll();
                if (key != null && live == null && inputClosed.get()) break;
                if (live != null) livePackets++;
                int frequency = block % 100 < 50 ? 660 : 990;
                for (int i = 0; i < 960; i++) {
                    short value;
                    if (key == null) value = (short) Math.round(3500 * Math.sin(2 * Math.PI * frequency * i / 48000));
                    else value = live == null ? 0 : (short) ((live[2*i] & 255) | (live[2*i+1] << 8));
                    samples[2 * i] = samples[2 * i + 1] = value;
                }
                if (key != null && block % 50 == 49)
                    System.out.println("Voracle PCM packets routed: " + livePackets);
                int written = track.write(samples, 0, samples.length, AudioTrack.WRITE_NON_BLOCKING);
                if (written < 0) throw new IllegalStateException("AudioTrack write: " + written);
                long remaining = started + (block + 1) * 20_000_000L - System.nanoTime();
                if (remaining > 0) Thread.sleep(remaining / 1_000_000, (int) (remaining % 1_000_000));
            }
        } finally {
            if (track != null) track.release();
            unregister.invoke(manager, builtPolicy);
        }
    }
    private static void readLive(String key, ArrayBlockingQueue<byte[]> pcm) {
        try {
            byte[] token = new byte[32];
            try (DataInputStream file = new DataInputStream(new FileInputStream(key))) {
                file.readFully(token);
            }
            for (int retry = 0; retry < 1500; retry++) {
                try (Socket source = new Socket()) {
                    try {
                        source.connect(new InetSocketAddress("127.0.0.1", 39147), 500);
                    } catch (IOException notReady) {
                        Thread.sleep(200);
                        continue;
                    }
                    source.getOutputStream().write(token);
                    DataInputStream input = new DataInputStream(source.getInputStream());
                    for (;;) {
                        byte[] packet = new byte[1920];
                        input.readFully(packet);
                        if (!pcm.offer(packet)) {
                            pcm.poll();
                            pcm.offer(packet);
                        }
                    }
                }
            }
        } catch (Exception stopped) {
            System.out.println("Voracle PCM input closed: " + stopped.getClass().getSimpleName());
        }
    }
}
