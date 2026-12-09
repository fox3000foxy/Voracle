import { readFile } from 'node:fs/promises';
import { join } from 'node:path';
import * as ort from 'onnxruntime-web/wasm';
import { smoke } from './smoke-core.mjs';

const modelDirectory = process.argv[2];
if (!modelDirectory) {
  console.error('Usage: npm run smoke -- /path/to/models_int8');
  process.exit(2);
}

await smoke(ort, name => readFile(join(modelDirectory, name + '.onnx')), result => {
  console.log(JSON.stringify(result));
}).catch(error => {
  console.error(error.message);
  process.exitCode = 1;
});
