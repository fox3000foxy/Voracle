const rnnoiseToggle = document.querySelector('#rnnoise');
chrome.storage.local.get({ rnnoise: false, rnnoisePost: true }, ({ rnnoise, rnnoisePost }) => { rnnoiseToggle.checked = rnnoise; document.querySelector("#rnnoisePost").checked = rnnoisePost; });
document.querySelector("#rnnoisePost").addEventListener("change", event => chrome.storage.local.set({ rnnoisePost: event.target.checked }));
rnnoiseToggle.addEventListener('change', () => chrome.storage.local.set({ rnnoise: rnnoiseToggle.checked }));
const voiceSelector = document.querySelector("#voice");
// The packaged selector is generated from the same public voice catalog.
chrome.storage.local.get({selectedVoice:"skye"}).then(({selectedVoice})=>{
 if(Array.from(voiceSelector.options).some(option=>option.value===selectedVoice)) voiceSelector.value=selectedVoice;
});
voiceSelector.onchange=()=>chrome.storage.local.set({selectedVoice:voiceSelector.value});

const defaults = {inputGain:100,volume:80,preStrength:100,postStrength:70,steps:2,bufferMs:350};
chrome.storage.local.get(defaults).then(values=>{
 for(const key of Object.keys(defaults)){
  const input=document.getElementById(key), output=document.getElementById(key+"Value");
  const render=()=>{output.textContent=input.value+(key==="steps"?"":key==="bufferMs"?" ms":"%");};
  input.value=values[key];render();
  input.oninput=render;input.onchange=()=>chrome.storage.local.set({[key]:Number(input.value)});
 }
});
document.getElementById("settingsOpen").onclick=()=>{document.getElementById("controls").hidden=true;document.getElementById("settings").hidden=false;};
document.getElementById("settingsBack").onclick=()=>{document.getElementById("settings").hidden=true;document.getElementById("controls").hidden=false;};

const rate=document.getElementById("outputRate");
chrome.storage.local.get({outputRate:48000}).then(v=>{rate.value=v.outputRate;});
rate.onchange=()=>chrome.storage.local.set({outputRate:Number(rate.value)});

const monitor=document.getElementById("monitor"), status=document.getElementById("monitorStatus");
async function devices(){
 const list=await navigator.mediaDevices.enumerateDevices();
 const saved=await chrome.storage.local.get({inputDevice:"",outputDevice:""});
 for(const [id,kind] of [["inputDevice","audioinput"],["outputDevice","audiooutput"]]){
  const el=document.getElementById(id);
  el.replaceChildren(new Option("Par défaut",""),...list.filter(d=>d.kind===kind&&d.deviceId&&d.deviceId!=="default").map((d,i)=>new Option(d.label||kind+" "+(i+1),d.deviceId)));
  el.value=saved[id];if(el.selectedIndex<0)el.selectedIndex=0;
  el.onchange=()=>chrome.storage.local.set({[id]:el.value});
 }
}
async function requestMicrophone(action){
 const permission=await navigator.permissions.query({name:"microphone"});
 if(permission.state==="granted")return true;
 await chrome.tabs.create({url:chrome.runtime.getURL("permission.html?action="+action)});
 return false;
}
document.getElementById("devices").onclick=async()=>{try{if(await requestMicrophone("devices"))await devices();}catch(e){status.textContent=e.message;}};

devices().catch(e=>status.textContent=e.message);
function renderMonitor(on){monitor.setAttribute("aria-pressed",String(on));monitor.textContent=on?"Arrêter le monitoring":"Activer le monitoring";}
chrome.storage.local.get({monitorEnabled:false}).then(v=>renderMonitor(v.monitorEnabled));
monitor.onclick=async()=>{try{const on=monitor.getAttribute("aria-pressed")!=="true";if(on&&!(await requestMicrophone("monitor")))return;const result=await chrome.runtime.sendMessage({destination:"monitor",enabled:on});if(!result?.ok)throw Error(result?.error||"Monitoring indisponible");renderMonitor(on);status.textContent="";}catch(e){status.textContent=e.message;}};

const waves={input:{canvas:document.getElementById("waveIn"),color:"#00c9b0",time:0},output:{canvas:document.getElementById("waveOut"),color:"#8064ef",time:0}};
function drawWave(w,values=[]){
 const c=w.canvas,ctx=c.getContext("2d");ctx.clearRect(0,0,c.width,c.height);ctx.strokeStyle=w.color;ctx.lineWidth=1.5;ctx.beginPath();
 if(values.length<2){ctx.moveTo(0,c.height/2);ctx.lineTo(c.width,c.height/2);}
 else values.forEach((v,i)=>{const x=i*c.width/(values.length-1),y=c.height/2-Math.max(-1,Math.min(1,v))*c.height*.46;i?ctx.lineTo(x,y):ctx.moveTo(x,y);});
 ctx.stroke();
}
let waveConnection;
function connectWaves(){
 const port=chrome.runtime.connect({name:"voracle-wave-popup"});waveConnection=port;
 port.onMessage.addListener(({kind,values})=>{if(waves[kind]){waves[kind].time=performance.now();drawWave(waves[kind],values);}});
 port.onDisconnect.addListener(()=>{void chrome.runtime.lastError;if(waveConnection===port)waveConnection=null;});
}
for(const w of Object.values(waves))drawWave(w);
connectWaves();
setInterval(()=>{if(!waveConnection)connectWaves();for(const w of Object.values(waves))if(w.time&&performance.now()-w.time>250){w.time=0;drawWave(w);}},250);
