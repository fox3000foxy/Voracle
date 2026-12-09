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
async function loadVoices(){
 try {
  const response=await fetch(chrome.runtime.getURL("wasm/assets/voices.json"));
  if(!response.ok) throw new Error("Voice catalog HTTP "+response.status);
  const catalog=await response.json();
  if(!Array.isArray(catalog.voices)||!catalog.voices.length) throw new Error("Empty voice catalog");
  voiceSelector.replaceChildren(...catalog.voices.map(v=>new Option(v.name,v.id)));
  const {selectedVoice}=await chrome.storage.local.get({selectedVoice:"skye"});
  voiceSelector.value=selectedVoice;
  if(!voiceSelector.value) voiceSelector.selectedIndex=0;
 } catch(error){console.error("Voice catalog",error);}
}
voiceSelector.onchange=()=>chrome.storage.local.set({selectedVoice:voiceSelector.value});
loadVoices();

const defaults = {inputGain:100,volume:80,preStrength:100,postStrength:70,steps:2};
chrome.storage.local.get(defaults).then(values=>{
 for(const key of Object.keys(defaults)){
  const input=document.getElementById(key), output=document.getElementById(key+"Value");
  const render=()=>{output.textContent=input.value+(key==="steps"?"":"%");};
  input.value=values[key];render();
  input.oninput=render;input.onchange=()=>chrome.storage.local.set({[key]:Number(input.value)});
 }
});
document.getElementById("settingsOpen").onclick=()=>{document.getElementById("controls").hidden=true;document.getElementById("settings").hidden=false;};
document.getElementById("settingsBack").onclick=()=>{document.getElementById("settings").hidden=true;document.getElementById("controls").hidden=false;};
