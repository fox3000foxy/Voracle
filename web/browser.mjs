import * as ort from './node_modules/onnxruntime-web/dist/ort.wasm.min.mjs';
import { smoke } from './smoke-core.mjs';
import { loadAsset } from './model-assets.mjs';

const button = document.querySelector('#run');
const results = document.querySelector('#results');

button.addEventListener('click', async () => {
  button.disabled = true;
  results.textContent = 'Loading VoxCore…\n';
  try {
    const bytes = new DataView(await loadAsset('voices/skye.f32'));
    if (bytes.byteLength !== 256 * 4) throw new Error('Invalid VoxCore embedding size.');
    const speaker = Float32Array.from({ length: 256 }, (_, index) => bytes.getFloat32(index * 4, true));
    await smoke(ort, async name => {
      results.textContent += 'Loading ' + name + '…\n';
      return new Uint8Array(await loadAsset(name + '.onnx'));
    }, ({ model, loadMs, medianMs }) => {
      results.textContent += model + ' — load ' + loadMs + ' ms, inference ' + medianMs + ' ms\n';
    }, speaker);
    results.textContent += 'All models passed.';
  } catch (error) {
    results.textContent += error.message;
  } finally {
    button.disabled = false;
  }
});
