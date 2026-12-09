// The virtual device is always advertised. The engine is started only when
// a page explicitly requests the Voracle device through getUserMedia().
const publish = async () => { const {bufferMs,outputRate}=await chrome.storage.local.get({bufferMs:350,outputRate:48000}); window.postMessage({
    source: "voracle-extension",
    type: "settings",
    enabled: true, bufferMs, outputRate,
    workletUrl: chrome.runtime.getURL("processor.js"),
}, "*"); };
chrome.storage.onChanged.addListener((changes,area)=>{if(area==="local"&&(changes.bufferMs||changes.outputRate))publish();});
window.addEventListener("message", (event) => {
	if (
		event.source === window &&
		event.data?.source === "voracle-page" &&
		event.data.type === "ready"
	)
		publish();
});
publish();

// Transport between the MAIN-world media hook and the extension coordinator.
const audioPorts = new Map();
window.addEventListener("message", (event) => {
	if (event.source !== window || event.data?.source !== "voracle-page") return;
	const { type, sessionId, samples } = event.data;
	if (type === "connect" && !audioPorts.has(sessionId)) {
		const port = chrome.runtime.connect({ name: "voracle-audio" });
		audioPorts.set(sessionId, port);
		port.onMessage.addListener((data) =>
			window.postMessage({ source: "voracle-bridge", sessionId, ...data }, "*"),
		);
		port.onDisconnect.addListener(() => {
			audioPorts.delete(sessionId);
			window.postMessage(
				{
					source: "voracle-bridge",
					sessionId,
					type: "error",
					error: "Engine disconnected",
				},
				"*",
			);
		});
		port.postMessage({ type: "subscribe" });
	} else if (type === "capture" && audioPorts.has(sessionId)) {
		audioPorts.get(sessionId).postMessage({ type: "capture", samples });
	} else if (type === "disconnect" && audioPorts.has(sessionId)) {
		audioPorts.get(sessionId).disconnect();
		audioPorts.delete(sessionId);
	}
});
