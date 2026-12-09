// MV3 coordinator. A single offscreen document owns the WASM runtime.
let creating;
async function ensureOffscreen() {
	if (await chrome.offscreen.hasDocument()) {attachWaveRelay();return;}
	creating ??= chrome.offscreen
		.createDocument({
			url: "offscreen.html",
			reasons: ["WORKERS","USER_MEDIA","AUDIO_PLAYBACK"],
			justification:
				"Keep one shared Voracle WASM inference worker for active virtual microphones.",
		})
		.finally(() => {
			creating = null;
		});
	await creating;
 attachWaveRelay();
}
// Do not initialize WASM at browser startup. The first virtual microphone
// subscription triggers ensureOffscreen(), and subsequent clients share it.
const clients = new Map();
const debug = (phase, detail = {}) =>
	chrome.storage.local.get({ coordinatorLog: [] }, ({ coordinatorLog }) => {
		coordinatorLog.push({ time: Date.now(), phase, ...detail });
		chrome.storage.local.set({ coordinatorLog: coordinatorLog.slice(-60) });
	});
let owner = null;
let engineReady = false;
const waiters = new Set();
let selectedVoice = "skye";
let rnnoiseEnabled = false;
let rnnoisePostEnabled = true;
chrome.storage.local.get({rnnoise:false,rnnoisePost:true,selectedVoice:"skye"}).then(({rnnoise,rnnoisePost,selectedVoice:voice}) => {selectedVoice=voice;rnnoiseEnabled=rnnoise===true;rnnoisePostEnabled=rnnoisePost!==false;}).catch(()=>{});
let audioSettings={inputGain:100,volume:80,preStrength:100,postStrength:70,steps:2};
chrome.storage.local.get(audioSettings).then(v=>{audioSettings=v;syncSettings();});
function syncSettings() {
    chrome.runtime.sendMessage({destination:"offscreen",type:"settings",...audioSettings,target:selectedVoice,rnnoise:rnnoiseEnabled,rnnoisePost:rnnoisePostEnabled}).catch(()=>{});
}
chrome.storage.onChanged.addListener((changes, area) => {
    if (area !== "local" || (!changes.rnnoise && !changes.rnnoisePost && !changes.selectedVoice && !Object.keys(audioSettings).some(k=>changes[k]))) return;
    if(changes.selectedVoice) selectedVoice=changes.selectedVoice.newValue;
    if(changes.rnnoise) rnnoiseEnabled = changes.rnnoise.newValue === true;
    if(changes.rnnoisePost) rnnoisePostEnabled = changes.rnnoisePost.newValue !== false;
    for(const k of Object.keys(audioSettings)) if(changes[k]) audioSettings[k]=changes[k].newValue;
    syncSettings();
});
chrome.runtime.onConnect.addListener((port) => {
	if (port.name !== "voracle-audio") return;
	const id = `${port.sender?.tab?.id ?? "tab"}:${port.sender?.frameId ?? 0}:${Math.random()}`;
	clients.set(id, port);
	debug("connect", { id });
	port.onMessage.addListener(async (message) => {
		if (message.type === "subscribe") {
			debug("subscribe", { id });
			if (!owner) owner = id;
			try {
				await ensureOffscreen();
                chrome.runtime.sendMessage({destination:"offscreen",type:"monitorOwner",external:true}).catch(()=>{});
                syncSettings();
				// The service worker may have restarted while the offscreen worker stayed alive.
				chrome.runtime
					.sendMessage({ destination: "offscreen", type: "probe" })
					.catch(() => {});
				if (engineReady)
					port.postMessage({ type: "role", owner: owner === id });
				else waiters.add(id);
				debug("subscribed", { id, engineReady });
			} catch (error) {
				debug("offscreen-error", { error: String(error) });
				port.postMessage({ type: "error", error: String(error) });
			}
		} else if (message.type === "capture" && owner === id) {
			chrome.runtime
				.sendMessage({
					destination: "offscreen",
					type: "capture",
					samples: message.samples,
				})
				.catch(() => {});
		}
	});
	port.onDisconnect.addListener(() => {
		debug("disconnect", { id, lastError: chrome.runtime.lastError?.message });
		clients.delete(id);
		waiters.delete(id);
		if (owner === id) {
			owner = clients.keys().next().value ?? null;
			if (owner) clients.get(owner)?.postMessage({ type: "role", owner: true });
		}
		if (!clients.size) chrome.runtime.sendMessage({destination:"offscreen",type:"monitorOwner",external:false}).catch(()=>{});
		if (!clients.size)
			chrome.runtime
				.sendMessage({ destination: "offscreen", type: "reset" })
				.catch(() => {});
	});
});
chrome.runtime.onMessage.addListener((message) => {
	if (message.destination !== "clients") return;
    if (message.payload?.ready) debug("ready-received", {clients: clients.size, waiters: waiters.size});
	if (message.payload?.type === "status" && message.payload.ready) {
		engineReady = true;
        syncSettings();
		debug("engine-ready", { waiters: waiters.size, clients: clients.size });
		for (const id of waiters)
			clients.get(id)?.postMessage({ type: "role", owner: owner === id });
		waiters.clear();
	}
	for (const port of clients.values()) {
		try {
			port.postMessage(message.payload);
		} catch {}
	}
});

chrome.storage.onChanged.addListener((changes,area)=>{
 if(area==="local"&&(changes.inputDevice||changes.outputDevice||changes.bufferMs))
 chrome.storage.local.get({inputDevice:"",outputDevice:"",bufferMs:350}).then(settings=>chrome.runtime.sendMessage({destination:"offscreen",type:"monitorSettings",settings})).catch(()=>{});
});
let logChain = Promise.resolve();
chrome.runtime.onMessage.addListener((message) => {
	if (message.destination !== "diagnostics") return;
	logChain = logChain
		.then(async () => {
			const { debugLog = [] } = await chrome.storage.local.get({
				debugLog: [],
			});
			debugLog.push(message.entry);
			await chrome.storage.local.set({ debugLog: debugLog.slice(-100) });
		})
		.catch(() => {});
});

chrome.runtime.onMessage.addListener((message,sender,reply)=>{
 if(message.destination!=="monitor")return;
 (async()=>{await ensureOffscreen();syncSettings();const result=await chrome.runtime.sendMessage({destination:"offscreen",type:"monitor",enabled:message.enabled,external:!!owner,settings:await chrome.storage.local.get({inputDevice:"",outputDevice:"",bufferMs:350})});if(!result?.ok)throw Error(result?.error||"Monitoring failed");await chrome.storage.local.set({monitorEnabled:message.enabled});return {ok:true};})().then(reply,e=>reply({ok:false,error:String(e)}));return true;
});

const waveClients=new Set();
let waveRelay=null;
function attachWaveRelay(){
 if(waveRelay||!waveClients.size)return;
 chrome.offscreen.hasDocument().then(exists=>{
  if(!exists||waveRelay||!waveClients.size)return;
  const port=chrome.runtime.connect({name:"voracle-wave"});waveRelay=port;
  port.onMessage.addListener(data=>{for(const client of waveClients)try{client.postMessage(data);}catch{}});
  port.onDisconnect.addListener(()=>{void chrome.runtime.lastError;if(waveRelay===port)waveRelay=null;});
 }).catch(()=>{});
}
chrome.runtime.onConnect.addListener(port=>{
 if(port.name!=="voracle-wave-popup")return;
 waveClients.add(port);attachWaveRelay();
 port.onDisconnect.addListener(()=>{waveClients.delete(port);if(!waveClients.size&&waveRelay){waveRelay.disconnect();waveRelay=null;}});
});
