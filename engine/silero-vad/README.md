# Silero VAD breath gate core (shared desktop/Android engine)

Dependency-free C++17 reimplementation of the Silero VAD v5.1.2 (16 kHz
branch) inference plus the streaming post-Beatrice breath gate built on it.
Weights are compiled in (`silero_weights.cpp`, generated) — no ONNX Runtime
at runtime on either platform. See `docs/breath-gate-live-settings.md` for
design, parity numbers, and the ORT evaluation that led here.

- `silero_vad.hpp/.cpp` — streaming VAD: 512-sample chunks @16 kHz with
  64-sample context and [h, c] LSTM state, official OnnxWrapper protocol.
- `breath_gate.hpp/.cpp` — pilot-validated gate: hysteresis 0.60/0.35,
  30 ms lookahead, 120 ms hangover, 5/25 ms attack/release, adjustable
  attenuation floor (0-40 dB), 70 ms lookahead ring, bit-exact bypass.
- `generate_weights.py` — regenerates `silero_weights.cpp` from the pinned
  ONNX file (SHA-256 checked; refuses anything else):
  `generate_weights.py <silero_vad_v5.1.2.onnx> silero_weights.cpp`
- `LICENSE` — MIT, Copyright (c) 2020-present Silero Team. The model file
  itself is not vendored; only weights extracted from the pinned release.
