const rnnoiseToggle = document.querySelector('#rnnoise');
chrome.storage.local.get({ rnnoise: false, rnnoisePost: true }, ({ rnnoise, rnnoisePost }) => { rnnoiseToggle.checked = rnnoise; document.querySelector("#rnnoisePost").checked = rnnoisePost; });
document.querySelector("#rnnoisePost").addEventListener("change", event => chrome.storage.local.set({ rnnoisePost: event.target.checked }));
rnnoiseToggle.addEventListener('change', () => chrome.storage.local.set({ rnnoise: rnnoiseToggle.checked }));
const logs = document.querySelector("#logs");
async function refresh() {
	const { debugLog = [] } = await chrome.storage.local.get({ debugLog: [] });
	logs.textContent =
		debugLog.map((x) => JSON.stringify(x)).join("\n") || "Aucun diagnostic";
}
document.querySelector("#refresh").onclick = refresh;
document.querySelector("#copy").onclick = async () => {
	const { debugLog = [] } = await chrome.storage.local.get({ debugLog: [] });
	await navigator.clipboard.writeText(JSON.stringify(debugLog, null, 2));
};
document.querySelector("#clear").onclick = async () => {
	await chrome.storage.local.remove(["debugLog", "wasmDiagnostic", "wasmBoot"]);
	await refresh();
};
refresh();


const voiceSelector = document.querySelector("#voice");
fetch(chrome.runtime.getURL("wasm/assets/voices.json")).then(r=>r.json()).then(async catalog=>{
 for(const voice of catalog.voices) voiceSelector.add(new Option(voice.name,voice.id));
 const {selectedVoice} = await chrome.storage.local.get({selectedVoice:"skye"});
 voiceSelector.value=selectedVoice;
 voiceSelector.onchange=()=>chrome.storage.local.set({selectedVoice:voiceSelector.value});
});
