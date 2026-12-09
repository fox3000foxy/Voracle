# Voracle WebAssembly

Install the pinned dependencies with `npm ci`. Start a local static server from
this directory with `python3 -m http.server 8080 --bind 127.0.0.1` and open
`http://127.0.0.1:8080`. Place the five `models_int8` ONNX files (fbank,
asr, gtm, dit, freev) and the VoxCore embedding in the ignored `assets/`
directory. The embedding is `selected_voice.f32`, 256 little-endian float32
values extracted from `selected_voice.npy`. Click **Test VoxCore** to download
the assets and run inference in the browser.

Run the same probe from Node with `npm run smoke -- /path/to/models_int8`.

The probe runs FBank, ASR, GTM, DiT and FreeV with one WASM thread and reports
the median of five calls after a warm-up. It uses synthetic inputs with the
native engine's initial tensor shapes and checks that outputs are finite.
The measurements are per graph. End-to-end conversion will need the native
streaming state, resampling, FreeV iSTFT and an audio fixture for parity.

## Voracle Studio

Open `/static/` (WASM is the default; `?backend=native` selects the native backend) on the same server to use the Studio interface
with the local VoxCore engine. A dedicated Web Worker runs the ONNX graphs,
and the existing AudioWorklet handles mic capture and playback. The mic
requires a secure context, so use HTTPS or a localhost tunnel.

VoxCore, ODE steps, voice conversion bypass, monitoring, recording and
buffer controls are available. RNNoise and pitch correction are disabled.
The current input FIR and output linear resampler differ from the native
filters, and audio parity with the native engine has yet to be verified.
