import * as ort from './runtime/ort.wasm.min.mjs';
import { createEngine } from './wasm-engine.mjs';
import { loadAsset, loadCatalog } from './model-assets.mjs';

let engine;
let catalog;
let options = { vc: true, steps: 2 };
let first = null;
let started = 0;
let packets = 0;
const timings = [];

async function initialize() {
  catalog = await loadCatalog();
  engine = await createEngine(ort, loadAsset, "skye", catalog);
  postMessage({ ready: true });
}

let pending = initialize();
pending.catch(error => postMessage({ error: error.message }));

self.onmessage = ({ data }) => {
  pending = pending.then(async () => {
    if (!(data instanceof ArrayBuffer)) {
      if (data.target && data.target !== (options.target || "skye")) { await engine.close(); engine = await createEngine(ort, loadAsset, data.target, catalog); }
      if (options.vc !== data.vc || options.steps !== data.steps) {
        engine.reset();
        postMessage({ reset: true });
      }
      options = { ...options, ...data };
      return;
    }
    const start = performance.now();
    if (!started) started = start;
    const input = new Float32Array(data);
    const output = options.vc ? await engine.process(input, options.steps) : input;
    if (output.length) {
      if (!output.every(Number.isFinite)) throw new Error('WASM produced non-finite audio');
      first ??= performance.now() - started;
    }
    const elapsed = performance.now() - start;
    timings.push(elapsed);
    if (timings.length > 100) timings.shift();
    if (output.length) postMessage(output.buffer, [output.buffer]);
    if (++packets % 10 === 0) {
      const sorted = timings.slice().sort((a, b) => a - b);
      postMessage({
        rtf: timings.reduce((sum, ms) => sum + ms, 0) / (20 * timings.length),
        p95: sorted[Math.ceil(sorted.length * 0.95) - 1], first,
      });
    }
  }).catch(error => postMessage({ error: error.message })).finally(() => {
    if (data instanceof ArrayBuffer) postMessage({ consumed: true });
  });
};
