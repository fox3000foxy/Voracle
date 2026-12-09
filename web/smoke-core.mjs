export async function smoke(ort, readModel, report, speaker = new Float32Array(256).fill(1 / 16)) {
  if (speaker.length !== 256 || !speaker.every(Number.isFinite)) {
    throw new Error('Expected 256 finite speaker embedding values.');
  }
  ort.env.wasm.numThreads = 1;

  function floats(dims, value = 0) {
    const size = dims.reduce((product, dim) => product * dim, 1);
    return new ort.Tensor('float32', new Float32Array(size).fill(value), dims);
  }

  function scalar(value) {
    return new ort.Tensor('int64', BigInt64Array.of(value), []);
  }

  async function run(name, feeds) {
    const bytes = await readModel(name);
    const loadStart = performance.now();
    const session = await ort.InferenceSession.create(bytes, { executionProviders: ['wasm'] });
    const loadMs = performance.now() - loadStart;
    try {
      let output;
      const timings = [];
      for (let iteration = 0; iteration < 6; iteration++) {
        const start = performance.now();
        output = await session.run(feeds);
        if (iteration) timings.push(performance.now() - start);
      }
      for (const [key, tensor] of Object.entries(output)) {
        if (!tensor.data.length || !tensor.data.every(Number.isFinite)) {
          throw new Error(name + ' produced an invalid tensor: ' + key);
        }
      }
      timings.sort((a, b) => a - b);
      report({
        model: name, loadMs: Math.round(loadMs), medianMs: +timings[2].toFixed(2),
        outputs: Object.fromEntries(Object.entries(output).map(([key, tensor]) => [key, tensor.dims])),
      });
      return output;
    } finally {
      await session.release();
    }
  }

  const { fbank } = await run('fbank', { frames: floats([19, 400]) });
  await run('asr', {
    xs: new ort.Tensor('float32', fbank.data, [1, 19, 80]),
    offset: scalar(8n), required_cache_size: scalar(8n),
    att_cache: floats([6, 4, 8, 128]), cnn_cache: floats([6, 1, 256, 8]),
  });

  const spks = new ort.Tensor('float32', speaker, [1, 256]);
  const { k_mem, v_mem } = await run('gtm', { spks });
  const ditFeeds = {
    x: floats([1, 16, 80]), t: floats([1], 1), r: floats([1], 0.5),
    cond: floats([1, 16, 256]), spks, k_mem, v_mem, offset: scalar(0n),
  };
  for (let layer = 0; layer < 4; layer++) {
    ditFeeds['k_cache' + layer] = floats([1, 2, 0, 64]);
    ditFeeds['v_cache' + layer] = floats([1, 2, 0, 64]);
  }
  await run('dit', ditFeeds);
  await run('vocos', { mel: floats([1, 80, 16]) });
}
