import * as ort from './runtime/ort.wasm.min.mjs';
import { readFile } from 'node:fs/promises';
import { createEngine } from './wasm-engine.mjs';
const root = new URL('../android/app/src/main/assets/', import.meta.url);
const catalog = JSON.parse(await readFile(new URL('voices.json', root)));
const readAsset = async name => {
  const b = await readFile(new URL(name.includes('/') ? name : 'models_int8/'+name, root));
  return b.buffer.slice(b.byteOffset,b.byteOffset+b.byteLength);
};
const raw = await readFile(process.argv[2]);
const input = new Float32Array(raw.buffer,raw.byteOffset,raw.length/4);
const engine = await createEngine(ort,readAsset,process.argv[3] || 'skye',catalog);
let samples=0,peak=0; const start=performance.now();
for(let i=0;i+960<=input.length;i+=960){
 const out=await engine.process(input.subarray(i,i+960),2);
 for(const x of out){if(!Number.isFinite(x))throw Error('nonfinite');peak=Math.max(peak,Math.abs(x));}
 samples+=out.length;
}
console.log(JSON.stringify({samples,peak,rtf:(performance.now()-start)/1000/(input.length/48000)}));
await engine.close();
if(!samples)process.exitCode=1;
