const button=document.getElementById("allow"),status=document.getElementById("status");
button.onclick=async()=>{
 button.disabled=true;
 try{
  const stream=await navigator.mediaDevices.getUserMedia({audio:true});
  stream.getTracks().forEach(t=>t.stop());
  if(new URLSearchParams(location.search).get("action")==="monitor"){
   status.textContent="Demarrage du monitoring...";
   const result=await chrome.runtime.sendMessage({destination:"monitor",enabled:true});
   if(!result?.ok)throw Error(result?.error||"Monitoring indisponible");
  }
  status.textContent="Autorisation accordee.";
  const tab=await chrome.tabs.getCurrent();
  if(tab?.id!==undefined)await chrome.tabs.remove(tab.id);
 }catch(e){status.textContent=e.message;button.disabled=false;}
};
