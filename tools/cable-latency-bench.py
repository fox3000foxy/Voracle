#!/usr/bin/env python3
"""Virtual-cable latency bench for Voracle (no admin, no new driver).

Method (Windows, uses the existing forced-device hooks):
  1. An impulse train is played into a virtual playback endpoint
     (e.g. VB-CABLE Input / VoiceMeeter Input) by a helper player.
  2. Voracle is launched with VORACLE_FORCE_INPUT / VORACLE_FORCE_OUTPUT
     selecting the virtual pair, so the signal passes through the full
     Voracle chain (capture -> resamplers -> Beatrice -> render).
  3. The processed signal is recorded from the pair's other side by a
     helper recorder, and the delay is estimated by cross-correlation
     of the recorded signal against the played impulse train.

This script only *orchestrates* and *analyzes*: playing/recording are
delegated to whatever CLI tools the user already has (see --play-cmd /
--record-cmd), or to offline WAV files when the cable round-trip has
already been captured (`--played played.wav --recorded recorded.wav`
pure-analysis mode). No audio driver is installed or required beyond
the virtual pair the user already uses.

Latency attribution: the end-to-end delay measured here includes the
cable traversals (playback buffer + capture buffer of the virtual
pair), the Voracle userspace chain (frame hop, resampler priming,
Beatrice accumulation, render buffering) and the OS mixer periods.
For the per-stage budget see core/latency-trace.hpp
(VORACLE_LATENCY_TRACE=1) in the Voracle stderr log.

Usage:
  # already captured round-trip:
  cable-latency-bench.py --played played.wav --recorded recorded.wav

  # live (needs sndfile-play/sndfile-record, sox, or ffmpeg):
  cable-latency-bench.py --device-play "CABLE Input" --seconds 6 \\
      --player "sox" --recorder "sox"
"""
import argparse
import math
import shutil
import struct
import subprocess
import sys
import wave


def read_wav(path):
    with wave.open(path, "rb") as w:
        nch, sw, rate, n = w.getnchannels(), w.getsampwidth(), w.getframerate(), w.getnframes()
        raw = w.readframes(n)
    if sw != 2:
        raise SystemExit(f"{path}: expected 16-bit PCM, got sampwidth={sw}")
    vals = struct.unpack(f"<{len(raw)//2}h", raw)
    if nch == 1:
        return list(vals), rate
    return [sum(vals[i:i+nch]) / nch for i in range(0, len(vals), nch)], rate


def impulse_train(rate, seconds, period_s=0.25, amp=0.5):
    """Impulses every period_s; returns float samples in [-1, 1]."""
    out = [0.0] * int(rate * seconds)
    step = max(1, int(rate * period_s))
    for i in range(step // 2, len(out), step):
        out[i] = amp
    return out


def _envelope(x, rate, hop_ms=5.0):
    hop = max(1, int(rate * hop_ms / 1000.0))
    env = []
    for i in range(0, len(x) - hop + 1, hop):
        s = sum(v * v for v in x[i:i + hop]) / hop
        env.append(math.sqrt(s))
    return env, hop


def first_onset_ms(x, rate, thresh=0.02):
    """First 5 ms hop whose RMS exceeds thresh; None when silent."""
    hop = max(1, rate * 5 // 1000)
    for i in range(0, len(x) - hop + 1, hop):
        rms = math.sqrt(sum(v * v for v in x[i:i + hop]) / hop)
        if rms > thresh:
            return i * 1000.0 / rate
    return None


def estimate_delay_ms(played, recorded, rate, max_lag_ms=2000.0):
    """Delay of recorded vs played. Impulse-peak matching when the
    played signal is sparse and cleanly reproduced; envelope
    correlation otherwise (robust through a vocoder, which regenerates
    phase but preserves the amplitude envelope timing)."""
    peak_r = max(abs(v) for v in recorded) if recorded else 0.0
    if peak_r < 1e-3:
        raise SystemExit(
            "recorded signal is (near-)silent: check the virtual-cable "
            "routing (which strip feeds the recorded bus) before blaming latency")
    # --- impulse-peak method (sparse played signal) ---
    peak_p = max(abs(v) for v in played) if played else 0.0
    impulses = []
    if peak_p > 0.05:
        thresh_p = 0.4 * peak_p
        for i in range(1, len(played) - 1):
            if abs(played[i]) >= thresh_p and abs(played[i]) >= abs(played[i-1]) and abs(played[i]) >= abs(played[i+1]):
                impulses.append(i)
    peaks = []
    if peak_r > 0.01:
        thresh_r = 0.4 * peak_r
        for i in range(1, len(recorded) - 1):
            if abs(recorded[i]) >= thresh_r and abs(recorded[i]) >= abs(recorded[i-1]) and abs(recorded[i]) >= abs(recorded[i+1]):
                peaks.append(i)
    max_lag = int(rate * max_lag_ms / 1000.0)
    delays = []
    sparse = len(impulses) < len(played) / 1000.0 + 20
    if sparse and impulses and peaks:
        for pk in peaks:
            cand = [pk - im for im in impulses if 0 <= pk - im <= max_lag]
            if cand:
                delays.append(min(cand, key=lambda d: abs(d - (delays[-1] if delays else d))))
        if len(delays) >= 3:
            delays.sort()
            spread = delays[-1] - delays[0]
            median = delays[len(delays) // 2]
            if spread * 1000.0 / rate < 5.0:
                return median * 1000.0 / rate, f"impulse peaks: {len(peaks)}, matched {len(delays)}, median lag {median} samples"
    # --- onset method (best when the played signal starts quiet) ---
    on_p = first_onset_ms(played, rate) if played else None
    on_r = first_onset_ms(recorded, rate) if recorded else None
    if on_p is not None and on_r is not None and on_p > 100.0:
        return on_r - on_p, f"first onset: played {on_p:.1f}ms recorded {on_r:.1f}ms"
    # --- envelope correlation (vocoder-safe fallback) ---
    env_p, hop = _envelope(played, rate)
    env_r, _ = _envelope(recorded, rate)
    max_hops = int(max_lag_ms / 5.0)
    best = (-2.0, 0)
    ep = math.sqrt(sum(v * v for v in env_p)) or 1.0
    for lag in range(0, min(max_hops, len(env_r) - 1)):
        seg = env_r[lag:lag + len(env_p)]
        if len(seg) < len(env_p):
            break
        er = math.sqrt(sum(v * v for v in seg)) or 1.0
        c = sum(x * y for x, y in zip(env_p, seg)) / (ep * er)
        if c > best[0]:
            best = (c, lag)
    return best[1] * hop * 1000.0 / rate, f"envelope correlation r={best[0]:.3f} at lag {best[1]} hops ({best[1]*hop} samples)"


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--played", help="WAV with the signal sent into the cable")
    ap.add_argument("--recorded", help="WAV captured after the Voracle chain")
    ap.add_argument("--offset-ms", type=float, default=0.0,
                    help="known capture->playback start offset in the recording (cablebench roundtrip: playStartCaptureSamples*1000/capRate)")
    ap.add_argument("--seconds", type=float, default=6.0, help="live capture length")
    ap.add_argument("--rate", type=int, default=48000)
    ap.add_argument("--device-play", help="virtual playback device (informational)")
    ap.add_argument("--device-record", help="virtual capture device (informational)")
    ap.add_argument("--player", help="player command prefix, e.g. sox (must accept raw stdin via '--')")
    ap.add_argument("--recorder", help="recorder command prefix writing WAV to stdout ")
    args = ap.parse_args(argv)

    if args.played and args.recorded:
        played, rate_p = read_wav(args.played)
        recorded, rate_r = read_wav(args.recorded)
        if rate_p != rate_r:
            # Linear-resample the recording onto the played rate (the
            # virtual endpoints often run at 44100 while Voracle runs
            # 48 kHz); delay in ms is preserved by construction.
            n_out = int(len(recorded) * rate_p / rate_r)
            resampled = [0.0] * n_out
            for i in range(n_out):
                pos = i * rate_r / rate_p
                j = int(pos)
                a = recorded[j] if j < len(recorded) else 0.0
                b = recorded[j + 1] if j + 1 < len(recorded) else 0.0
                resampled[i] = a + (pos - j) * (b - a)
            recorded = resampled
            rate_r = rate_p
        delay, note = estimate_delay_ms(played, recorded, rate_r)
        delay -= args.offset_ms
        print(f"delay={delay:.2f}ms ({note}; offset {args.offset_ms:.1f}ms removed) rate={rate_r}")
        return 0

    if args.player and args.recorder:
        for tool in (args.player.split()[0], args.recorder.split()[0]):
            if shutil.which(tool) is None:
                raise SystemExit(f"tool not found: {tool}")
        signal = impulse_train(args.rate, args.seconds)
        raw = b"".join(struct.pack("<h", int(max(-1.0, min(1.0, v)) * 32767)) for v in signal)
        play_cmd = args.player.split() + ["-t", "raw", "-r", str(args.rate), "-e", "signed", "-b", "16", "-c", "1", "-"]
        rec_cmd = args.recorder.split() + ["-t", "wav", "-r", str(args.rate), "-e", "signed", "-b", "16", "-c", "1", "-"]
        proc_rec = subprocess.Popen(rec_cmd, stdout=subprocess.PIPE)
        proc_play = subprocess.Popen(play_cmd, stdin=subprocess.PIPE)
        try:
            proc_play.stdin.write(raw)
            proc_play.stdin.close()
        finally:
            out, _ = proc_rec.communicate()
        proc_play.wait()
        with open("cable-bench-recorded.wav", "wb") as f:
            f.write(out)
        with wave.open("cable-bench-played.wav", "wb") as w:
            w.setnchannels(1); w.setsampwidth(2); w.setframerate(args.rate)
            w.writeframes(raw)
        recorded, rate = read_wav("cable-bench-recorded.wav")
        delay, note = estimate_delay_ms(signal, recorded, rate)
        print(f"delay={delay:.2f}ms ({note}) rate={rate} device-play={args.device_play} device-record={args.device_record}")
        print("wrote cable-bench-played.wav / cable-bench-recorded.wav")
        return 0

    ap.error("give --played/--recorded (analysis) or --player/--recorder (live)")
    return 2


if __name__ == "__main__":
    sys.exit(main())
