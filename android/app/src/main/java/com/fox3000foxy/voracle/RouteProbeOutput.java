package com.fox3000foxy.voracle;

import android.util.Log;

import java.io.DataInputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.net.InetAddress;
import java.net.ServerSocket;
import java.net.Socket;
import java.security.MessageDigest;
import java.util.concurrent.ArrayBlockingQueue;

final class RouteProbeOutput implements AutoCloseable {
    private static final int PORT = 39147;
    private static final int TOKEN_BYTES = 32;
    private final ServerSocket server;
    private final ArrayBlockingQueue<byte[]> queue = new ArrayBlockingQueue<>(4);
    private volatile Socket peer;
    private volatile boolean authenticated;
    private final Thread worker;

    static RouteProbeOutput open(File files, int rate) throws IOException {
        File key = new File(files, "route-probe.key");
        if (!key.isFile()) return null;
        if (rate != 48000) throw new IOException("Route probe requires 48 kHz output");
        byte[] token = new byte[TOKEN_BYTES];
        try (DataInputStream input = new DataInputStream(new FileInputStream(key))) {
            input.readFully(token);
            if (input.read() != -1) throw new IOException("Invalid route probe key");
        }
        if (!key.delete()) throw new IOException("Cannot consume route probe key");
        return new RouteProbeOutput(token);
    }

    private RouteProbeOutput(byte[] token) throws IOException {
        server = new ServerSocket(PORT, 1, InetAddress.getByName("127.0.0.1"));
        worker = new Thread(() -> write(token), "voracle-route-probe");
        worker.setDaemon(true);
        worker.start();
    }

    private void write(byte[] token) {
        try (Socket connection = server.accept()) {
            peer = connection;
            if (server.isClosed()) return;
            connection.setSoTimeout(2000);
            connection.setTcpNoDelay(true);
            byte[] received = new byte[TOKEN_BYTES];
            new DataInputStream(connection.getInputStream()).readFully(received);
            if (!MessageDigest.isEqual(token, received)) return;
            Log.i("Voracle", "Virtual microphone probe connected");
            authenticated = true;
            while (!Thread.currentThread().isInterrupted())
                connection.getOutputStream().write(queue.take());
        } catch (IOException error) {
            if (!server.isClosed()) Log.i("Voracle", "Virtual microphone probe disconnected");
        } catch (InterruptedException stopped) {
            Thread.currentThread().interrupt();
        } finally {
            authenticated = false;
        }
    }

    void send(float[] audio) {
        if (!authenticated || audio.length == 0) return;
        byte[] pcm = new byte[2 * audio.length];
        for (int i = 0; i < audio.length; i++) {
            int sample = Math.round(Math.max(-1f, Math.min(1f, audio[i])) * 32767);
            pcm[2 * i] = (byte) sample;
            pcm[2 * i + 1] = (byte) (sample >> 8);
        }
        if (!queue.offer(pcm)) {
            queue.poll();
            queue.offer(pcm);
        }
    }

    @Override public void close() {
        worker.interrupt();
        try { server.close(); } catch (IOException ignored) {}
        Socket connection = peer;
        if (connection != null) {
            try { connection.close(); } catch (IOException ignored) {}
        }
    }
}
