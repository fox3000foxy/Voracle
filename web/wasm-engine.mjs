import { OutputResampler } from './wasm-audio.mjs';


const cacheNames = Array.from({ length: 8 }, (_, i) =>
  (i % 2 ? 'v_cache' : 'k_cache') + Math.floor(i / 2));

function gaussian() {
  return Math.sqrt(-2 * Math.log(1 - Math.random())) * Math.cos(2 * Math.PI * Math.random());
}

export async function createEngine(ort, readAsset, voice = "skye", catalog = null) {
  const tensor = (data, dims) => new ort.Tensor('float32', data, dims);
  const scalar = value => new ort.Tensor('int64', BigInt64Array.of(BigInt(value)), []);
  const zeros = dims => tensor(new Float32Array(dims.reduce((a, b) => a * b, 1)), dims);
  const profile = catalog?.voices.find(v => v.id === voice);
  if (catalog && !profile) throw new Error('Unknown voice');
  if (profile && profile.vocoder.type !== 'vocos') throw new Error('Unsupported vocoder');
  const vocoderAsset = profile?.vocoder.asset.split('/').at(-1) || 'vocos.onnx';
  const bytes = new DataView(await readAsset(profile?.embedding.asset || 'voices/' + voice + '.f32'));
  if (bytes.byteLength !== 1024) throw new Error('Invalid VoxCore embedding');
  const speaker = Float32Array.from({ length: 256 }, (_, i) => bytes.getFloat32(i * 4, true));
  if (!speaker.every(Number.isFinite)) throw new Error('Non-finite VoxCore embedding');
  const spks = tensor(speaker, [1, 256]);
  const sessions = {};
  ort.env.wasm.numThreads = 1;
  ort.env.wasm.wasmPaths = new URL('./runtime/', import.meta.url).href;
  for (const name of ['gtm', 'fbank', 'asr', 'dit', 'vocos']) {
    sessions[name] = await ort.InferenceSession.create(
      new Uint8Array(await readAsset(name === 'vocos' ? vocoderAsset : name + '.onnx')), { executionProviders: ['wasm'] });
  }
  const memory = await sessions.gtm.run({ spks });
  await sessions.gtm.release();

  let samples, frames, asrOffset, attention, convolution, previous, ditOffset;
  let cache, noise, melCache, overlap, resampler, inputTail, bnBuffer;

  function reset() {
    samples = [];
    frames = [];
    asrOffset = 8;
    attention = zeros([6, 4, 8, 128]);
    convolution = zeros([6, 1, 256, 8]);
    previous = [];
    ditOffset = 0;
    cache = cacheNames.map(() => zeros([1, 2, 0, 64]));
    noise = [];
    melCache = [];
    bnBuffer = [];
    overlap = [];
    resampler = new OutputResampler(16000);
    inputTail = [0, 0];
  }

  async function decode(mel, output) {
    const n = mel.length / 80;
    const c = melCache.length / 80;
    const count = n + c;
    const packed = new Float32Array(80 * count);
    for (let m = 0; m < 80; m++) {
      for (let t = 0; t < c; t++) packed[m * count + t] = (melCache[t * 80 + m] + 1) / 2;
      for (let t = 0; t < n; t++) packed[m * count + c + t] = (mel[t * 80 + m] + 1) / 2;
    }
    melCache = mel.slice(-160);
    const { wav } = await sessions.vocos.run({ mel: tensor(packed, [1, 80, count]) });
    const audio = wav.data.slice();
    for (let i = 0; i < overlap.length; i++) {
      const a = i / 159;
      audio[i] = overlap[i] * (1-a) + audio[i] * a;
    }
    overlap = audio.slice(-160);
    output.push(...resampler.push(audio.subarray(0, audio.length - 160)));
  }

  async function process(input, steps) {
    for (let i = 0; i < input.length; i += 3) {
      // Short FIR for the experimental 48 kHz to 16 kHz path.
      const a = i ? input[i - 2] : inputTail[0];
      const b = i ? input[i - 1] : inputTail[1];
      samples.push((a + 4 * b + 6 * input[i] + 4 * input[i + 1] + input[i + 2]) / 16);
    }
    inputTail = input.slice(-2);
    const windows = Math.floor((samples.length - 400) / 160) + 1;
    if (windows <= 0) return new Float32Array();
    const packed = Float32Array.from({ length: windows * 400 }, (_, i) =>
      samples[Math.floor(i / 400) * 160 + i % 400] * 32768);
    samples.splice(0, windows * 160);
    const { fbank } = await sessions.fbank.run({ frames: tensor(packed, [windows, 400]) });
    frames.push(...fbank.data);
    const output = [];

    while (frames.length >= 19 * 80) {
      if (asrOffset >= 4000) asrOffset = Math.max(8, asrOffset - 4000);
      const { bn, new_att_cache, new_cnn_cache } = await sessions.asr.run({
        xs: tensor(Float32Array.from(frames.slice(0, 19 * 80)), [1, 19, 80]),
        offset: scalar(asrOffset), required_cache_size: scalar(8),
        att_cache: attention, cnn_cache: convolution,
      });
      attention = new_att_cache;
      convolution = new_cnn_cache;
      asrOffset += 4;
      frames.splice(0, 16 * 80);
      const encoded = [...previous, ...bn.data];
      previous = bn.data.slice(-256);
      const length = encoded.length / 256;
      const cond = Float32Array.from({ length: 16 * 256 }, (_, i) => {
        const pos = (Math.floor(i / 256) + 1) * (length - 1) / 16;
        const left = Math.floor(pos);
        const right = Math.min(left + 1, length - 1);
        const d = i % 256;
        return encoded[left * 256 + d] * (1 - pos + left) + encoded[right * 256 + d] * (pos - left);
      });

      bnBuffer.push(...cond);
    }
    while (bnBuffer.length >= 16 * 256) {
      const cond = Float32Array.from(bnBuffer.slice(0, 16 * 256));
      bnBuffer.splice(0, 12 * 256);
      if (ditOffset >= 4000) {
        ditOffset = 0;
        cache = cacheNames.map(() => zeros([1, 2, 0, 64]));
      }
      const x = Float32Array.from({ length: 16 * 80 }, gaussian);
      x.set(noise);
      noise = x.slice(-4 * 80);
      const feeds = {
        x: tensor(x, [1, 16, 80]), cond: tensor(cond, [1, 16, 256]),
        spks, ...memory, offset: scalar(ditOffset),
        ...Object.fromEntries(cacheNames.map((name, i) => [name, cache[i]])),
      };
      for (let step = 0; step < steps; step++) {
        feeds.t = tensor(Float32Array.of(1 - step / steps), [1]);
        feeds.r = tensor(Float32Array.of(1 - (step + 1) / steps), [1]);
        const result = await sessions.dit.run(feeds);
        for (let i = 0; i < x.length; i++) x[i] -= result.u.data[i] / steps;
        if (step === steps - 1) cache = cacheNames.map(name => result['new_' + name]);
      }
      ditOffset += 12;
      await decode(x.subarray(0, 12 * 80), output);
    }
    return Float32Array.from(output);
  }

  reset();
  return { process, reset, getProfile: () => ({}), warmup: async () => { await process(new Float32Array(9600), 2); reset(); }, close: async () => { for (const [name, session] of Object.entries(sessions)) if (name !== "gtm") await session.release(); } };
}
