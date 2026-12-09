// Chrome extension messaging uses JSON serialization, so audio must be a plain array.
// A preallocated copy avoids the iterator/boxing overhead of Array.from().
const serializeAudio = (buffer) => {
    const samples = new Float32Array(buffer);
    const result = new Array(samples.length);
    for (let i = 0; i < samples.length; i++) result[i] = samples[i];
    return result;
};

const diagnostic = (phase, details = {}) => {
	chrome.runtime
		.sendMessage({
			destination: "diagnostics",
			entry: { time: new Date().toISOString(), phase, ...details },
		})
		.catch(() => {});
};
diagnostic("offscreen-start");
// Extension-owned invisible document: one persistent worker, multiple subscribers.
const worker = new Worker(chrome.runtime.getURL("wasm/wasm-worker.mjs"), {
	type: "module",
});
let ready = false;
let audioSettings={inputGain:100,volume:80,preStrength:100,postStrength:70,steps:2};
let selectedVoice = "skye";
let rnnoiseEnabled = false;
let rnnoisePostEnabled = true;
let outputSamples = 0;
let outputPackets = 0;
let maxOutputPacket = 0;
let lastReport = performance.now();
worker.onmessage = ({ data }) => {
	if (data instanceof ArrayBuffer) {
		outputSamples += data.byteLength / 4;
		outputPackets++;
        maxOutputPacket = Math.max(maxOutputPacket, data.byteLength / 4);
		if (performance.now() - lastReport > 3000) {
			diagnostic("worker-audio-count", { outputSamples, outputPackets, maxOutputPacket });
			lastReport = performance.now();
		}
	}
	if (data?.ready || data?.error || data?.phase || data?.reset)
		diagnostic("worker-message", data);
	else if (data?.rtf && data?.profile)
		diagnostic("inference-metrics", data);

	if (data?.consumed) return;
	if (data?.ready) {
		ready = true;
        diagnostic("ready-forward-attempt");
		worker.postMessage({ vc: true, ...audioSettings, target: selectedVoice, rnnoise: rnnoiseEnabled, rnnoisePost: rnnoisePostEnabled });
	}
	chrome.runtime
		.sendMessage({
			destination: "clients",
			payload:
				data instanceof ArrayBuffer
					? { type: "audio", samples: serializeAudio(data) }
					: data?.error
						? { type: "error", error: data.error }
						: { type: "status", ...data },
		})
        .then(() => { if (data?.ready) diagnostic("ready-forward-success"); })
		.catch((error) => { if (data?.ready) diagnostic("ready-forward-failure", {error: String(error)}); });
};
worker.onmessageerror = () => diagnostic("worker-message-error");
worker.onerror = (event) => {
	diagnostic("worker-error", {
		message: event.message,
		filename: event.filename,
		lineno: event.lineno,
	});
	chrome.runtime
		.sendMessage({
			destination: "clients",
			payload: { type: "error", error: event.message },
		})
		.catch(() => {});
};
chrome.runtime.onMessage.addListener((message) => {
	if (message.destination !== "offscreen") return;
	if (message.type === "capture" && ready) {
		const buffer = new Float32Array(message.samples).buffer;
		worker.postMessage(buffer, [buffer]);
	}
	if (message.type === "probe" && ready)
		chrome.runtime
			.sendMessage({
				destination: "clients",
				payload: { type: "status", ready: true },
			})
			.catch(() => {});
	if (message.type === "reset") worker.postMessage({ vc: true, ...audioSettings, target: selectedVoice, rnnoise: rnnoiseEnabled, rnnoisePost: rnnoisePostEnabled });
    if (message.type === "settings") {
        selectedVoice = message.target || selectedVoice;
        rnnoiseEnabled = message.rnnoise === true;
        rnnoisePostEnabled = message.rnnoisePost !== false;
        for(const k of Object.keys(audioSettings)) if(message[k]!==undefined) audioSettings[k]=message[k];
        worker.postMessage({ ...audioSettings, target: selectedVoice, rnnoise: rnnoiseEnabled, rnnoisePost: rnnoisePostEnabled });
    }
});
