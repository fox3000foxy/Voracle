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
