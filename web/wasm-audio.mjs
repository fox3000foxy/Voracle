const fftSize = 1024;
const hop = 256;
const window = Float64Array.from({ length: fftSize }, (_, i) =>
  0.5 - 0.5 * Math.cos(2 * Math.PI * i / fftSize));
const reversed = Uint16Array.from({ length: fftSize }, (_, i) =>
  parseInt(i.toString(2).padStart(10, '0').split('').reverse().join(''), 2));

export function istft(real, imag, frames) {
  const size = fftSize + (frames - 1) * hop;
  const audio = new Float64Array(size);
  const weights = new Float64Array(size);
  const re = new Float64Array(fftSize);
  const im = new Float64Array(fftSize);

  for (let frame = 0; frame < frames; frame++) {
    for (let i = 0; i < fftSize; i++) {
      const bin = i <= 512 ? i : fftSize - i;
      re[reversed[i]] = real[bin * frames + frame];
      im[reversed[i]] = i === 0 || i === 512 ? 0 :
        imag[bin * frames + frame] * (i < 512 ? 1 : -1);
    }
    for (let width = 2; width <= fftSize; width *= 2) {
      const half = width / 2;
      for (let i = 0; i < half; i++) {
        const angle = 2 * Math.PI * i / width;
        const cos = Math.cos(angle);
        const sin = Math.sin(angle);
        for (let a = i; a < fftSize; a += width) {
          const b = a + half;
          const x = re[b] * cos - im[b] * sin;
          const y = re[b] * sin + im[b] * cos;
          re[b] = re[a] - x;
          im[b] = im[a] - y;
          re[a] += x;
          im[a] += y;
        }
      }
    }
    for (let i = 0; i < fftSize; i++) {
      audio[frame * hop + i] += re[i] * window[i] / fftSize;
      weights[frame * hop + i] += window[i] ** 2;
    }
  }

  return Float32Array.from({ length: size - fftSize }, (_, i) =>
    audio[i + 512] / Math.max(weights[i + 512], 1e-11));
}

export class OutputResampler {
  constructor(rate = 22050) { this.rate = rate; }
  previous = 0;
  position = 1;

  push(input) {
    const samples = [];
    while (this.position <= input.length) {
      const right = Math.ceil(this.position);
      const left = right - 1;
      const a = left ? input[left - 1] : this.previous;
      samples.push(a + (input[right - 1] - a) * (this.position - left));
      this.position += this.rate / 48000;
    }
    this.position -= input.length;
    this.previous = input.at(-1) ?? this.previous;
    return Float32Array.from(samples);
  }
}
