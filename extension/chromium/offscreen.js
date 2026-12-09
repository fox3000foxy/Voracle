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
        monitorAudio(data);
        publishWave("output",new Float32Array(data));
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
        publishWave("input",new Float32Array(buffer));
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

let monitorContext,monitorStream,monitorNode,monitorSource,monitorExternal=false,monitorOn=false,monitorNext=0,monitorGeneration=0;
const scheduled=new Set();
let monitorSettings={inputDevice:"",outputDevice:"",bufferMs:350};
function stopCapture(){monitorNode?.disconnect();monitorSource?.disconnect();monitorStream?.getTracks().forEach(t=>t.stop());monitorNode=monitorSource=monitorStream=null;}
async function configureMonitor(){
 const generation=++monitorGeneration;
 stopCapture();
 if(!monitorOn){for(const source of scheduled)try{source.stop();}catch{};scheduled.clear();await monitorContext?.close();monitorContext=null;monitorNext=0;return;}
 const settings=monitorSettings;
 if(!monitorContext){monitorContext=new AudioContext({sampleRate:48000});await monitorContext.resume();}
 if(monitorContext.setSinkId)await monitorContext.setSinkId(settings.outputDevice||"");
 else if(settings.outputDevice)throw Error("Audio output selection unsupported");
 if(monitorExternal)return;
 const stream=await navigator.mediaDevices.getUserMedia({audio:{deviceId:settings.inputDevice?{exact:settings.inputDevice}:undefined,echoCancellation:false,noiseSuppression:false,autoGainControl:false}});
 if(generation!==monitorGeneration){stream.getTracks().forEach(t=>t.stop());return;}
 monitorStream=stream;monitorSource=monitorContext.createMediaStreamSource(stream);
 await monitorContext.audioWorklet.addModule(chrome.runtime.getURL("monitor-capture.js"));
 if(generation!==monitorGeneration)return;
 monitorNode=new AudioWorkletNode(monitorContext,"monitor-capture");
 monitorNode.port.onmessage=({data})=>{if(ready&&monitorOn&&!monitorExternal){publishWave("input",new Float32Array(data));worker.postMessage(data,[data]);}};
 const mute=monitorContext.createGain();mute.gain.value=0;monitorSource.connect(monitorNode).connect(mute).connect(monitorContext.destination);
}
function monitorAudio(data){
 if(!monitorOn||!monitorContext)return;
 const ctx=monitorContext, samples=new Float32Array(data);
 if(!samples.length)return;
 if(monitorNext<ctx.currentTime)monitorNext=ctx.currentTime+monitorSettings.bufferMs/1000;
 if(monitorNext>ctx.currentTime+0.8)return;
 const buffer=ctx.createBuffer(1,samples.length,48000);buffer.copyToChannel(samples,0);
 const source=ctx.createBufferSource();source.buffer=buffer;source.connect(ctx.destination);scheduled.add(source);source.onended=()=>scheduled.delete(source);source.start(monitorNext);monitorNext+=buffer.duration;
}
chrome.runtime.onMessage.addListener((message,sender,reply)=>{
 if(message.destination!=="offscreen")return;
 if(message.type==="monitor"){monitorOn=message.enabled;monitorExternal=message.external;monitorSettings=message.settings||monitorSettings;configureMonitor().then(()=>reply({ok:true}),async e=>{monitorOn=false;await configureMonitor().catch(()=>{});reply({ok:false,error:String(e)});});return true;}
 if(message.type==="monitorOwner"){monitorExternal=message.external;if(monitorOn)configureMonitor().catch(e=>diagnostic("monitor-error",{error:String(e)}));}
});
chrome.runtime.onMessage.addListener(message=>{if(message.destination==="offscreen"&&message.type==="monitorSettings"){monitorSettings=message.settings;if(monitorOn)configureMonitor().catch(e=>diagnostic("monitor-error",{error:String(e)}));}});

let wavePort=null;
const waveTimes={input:0,output:0};
chrome.runtime.onConnect.addListener(port=>{
 if(port.name!=="voracle-wave")return;
 wavePort=port;port.onDisconnect.addListener(()=>{if(wavePort===port)wavePort=null;});
});
function publishWave(kind,samples){
 if(!wavePort||!samples.length)return;
 const now=performance.now();if(now-waveTimes[kind]<50)return;waveTimes[kind]=now;
 const count=Math.min(96,samples.length), values=[];
 for(let i=0;i<count;i++){const start=Math.floor(i*samples.length/count),end=Math.floor((i+1)*samples.length/count);let peak=0;for(let j=start;j<end;j++)if(Math.abs(samples[j])>Math.abs(peak))peak=samples[j];values.push(peak);}
 try{wavePort.postMessage({kind,values});}catch{wavePort=null;}
}
