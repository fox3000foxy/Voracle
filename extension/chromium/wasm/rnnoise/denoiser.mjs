// RNNoise 0.2, 48 kHz mono, 480 samples/frame (10 ms).
// Jitsi's precompiled synchronous WASM is initialized once per inference worker.
import createModule from './rnnoise-sync.mjs';
export async function createDenoiser() {
  const wasm = await createModule();
  const state = wasm._rnnoise_create(0);
  if (!state) throw new Error('RNNoise state allocation failed');
  const input = wasm._malloc(480 * 4);
  const output = wasm._malloc(480 * 4);
  if (!input || !output) throw new Error('RNNoise buffer allocation failed');
  const empty = new Float32Array(0);
  let remainder = empty;
  return {
    process(samples) {
      let joined = samples;
      if (remainder.length) {
        joined = new Float32Array(remainder.length + samples.length);
        joined.set(remainder);
        joined.set(samples, remainder.length);
      }
      const frames = Math.floor(joined.length / 480);
      const result = new Float32Array(frames * 480);
      for (let frame = 0; frame < frames; frame++) {
        const offset = frame * 480;
        // RNNoise operates on float PCM scaled to 16-bit range.
        const heap = wasm.HEAPF32;
        for (let i = 0; i < 480; i++) heap[(input >> 2) + i] = joined[offset + i] * 32768;
        wasm._rnnoise_process_frame(state, output, input);
        for (let i = 0; i < 480; i++) result[offset + i] = Math.max(-1, Math.min(1, heap[(output >> 2) + i] / 32768));
      }
      remainder = frames * 480 === joined.length ? empty : joined.slice(frames * 480);
      return result;
    },
    reset() { remainder = empty; },
    destroy() { wasm._rnnoise_destroy(state); wasm._free(input); wasm._free(output); },
  };
}
