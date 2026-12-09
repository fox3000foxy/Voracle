import { loadAsset, loadCatalog } from "./model-assets.mjs";
import * as ort from "./runtime/ort.wasm.min.mjs";
import { createEngine } from "./wasm-engine.mjs";
import { createDenoiser } from "./rnnoise/denoiser.mjs";

let engine;
let catalog;
let denoiser;
let postDenoiser;
let options = { vc: true, steps: 2, rnnoise: false, rnnoisePost: true };
let first = null;
let started = 0;
let packets = 0;
let inputSamples = 0;
let convertedSamples = 0;
let maxOutputSamples = 0;
let outputBursts = 0;
const timings = [];

async function initialize() {
	postMessage({ phase: "core-initialize" });
	catalog = await loadCatalog();
  engine = await createEngine(ort, loadAsset, "skye", catalog);
  denoiser = await createDenoiser();
  postDenoiser = await createDenoiser();
	postMessage({ phase: "warming-models" });
    await engine.warmup();
    postMessage({ ready: true });
}

let pending = initialize();
pending.catch((error) =>
	postMessage({
		error: error.message,
		stack: error.stack,
		phase: "initialization-failed",
	}),
);

self.onmessage = ({ data }) => {
	pending = pending
		.then(async () => {
			if (!(data instanceof ArrayBuffer)) {
                if (data.target && data.target !== (options.target || "skye")) { await engine.close(); engine = await createEngine(ort, loadAsset, data.target, catalog); }
				if ((data.vc !== undefined && options.vc !== data.vc) ||
                    (data.steps !== undefined && options.steps !== data.steps) ||
                    (data.rnnoise !== undefined && options.rnnoise !== data.rnnoise) ||
                    (data.rnnoisePost !== undefined && options.rnnoisePost !== data.rnnoisePost)) {
					engine.reset();
                    denoiser.reset();
                    postDenoiser.reset();
					postMessage({ reset: true });
				}
				options = { ...options, ...data };
				return;
			}
			const start = performance.now();
			if (!started) started = start;
			const input = new Float32Array(data);
            inputSamples += input.length;
            const cleaned = options.rnnoise ? denoiser.process(input) : input;
			const converted = options.vc
				? await engine.process(cleaned, options.steps)
				: input;
			const output = options.rnnoisePost ? postDenoiser.process(converted) : converted;
            if (output.length) {
				if (!output.every(Number.isFinite))
					throw new Error("WASM produced non-finite audio");
				first ??= performance.now() - started;
			}
			const elapsed = performance.now() - start;
			timings.push(elapsed);
			if (timings.length > 100) timings.shift();
			convertedSamples += output.length;
            if (output.length) { maxOutputSamples = Math.max(maxOutputSamples, output.length); outputBursts++; }
            if (output.length) postMessage(output.buffer, [output.buffer]);
			if (++packets % 10 === 0) {
				const sorted = timings.slice().sort((a, b) => a - b);
				postMessage({
					rtf: timings.reduce((sum, ms) => sum + ms, 0) / (20 * timings.length),
					p95: sorted[Math.ceil(sorted.length * 0.95) - 1],
					first,
                    profile: engine.getProfile(),
                    inputSamples, convertedSamples, maxOutputSamples, outputBursts,
                    outputToInputRatio: convertedSamples / Math.max(1, inputSamples),
				});
			}
		})
		.catch((error) => postMessage({ error: error.message }))
		.finally(() => {
			if (data instanceof ArrayBuffer) postMessage({ consumed: true });
		});
};
