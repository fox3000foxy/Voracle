class MonitorCapture extends AudioWorkletProcessor {
 constructor(){super();this.packet=new Float32Array(960);this.index=0;}
 process(inputs){for(const sample of inputs[0]?.[0]||[]){this.packet[this.index++]=sample;if(this.index===960){this.port.postMessage(this.packet.buffer,[this.packet.buffer]);this.packet=new Float32Array(960);this.index=0;}}return true;}
}
registerProcessor("monitor-capture",MonitorCapture);
