// Real-time PCM FIFO with fixed prebuffer and underrun diagnostics.
class VoracleProcessor extends AudioWorkletProcessor {
	constructor(options) {
		super();
		this.ring = new Float32Array(96000);
		this.read = 0;
		this.write = 0;
		this.count = 0;
		this.capture = new Float32Array(960);
		this.captureIndex = 0;
		this.playing = false;
		this.fade = 0;
		this.last = 0;
		this.prebuffer = Math.round(sampleRate * Math.max(40,Math.min(350,options.processorOptions?.bufferMs || 350))/1000);
		this.outputRate=options.processorOptions?.outputRate || 48000;
 this.filterState=0;
 this.filterState2=0;
 this.gapStartFrame = -1;
		this.gapSamples = 0;
		this.maxGapSamples = 0;
		this.gapEvents = 0;
		this.recentGaps = [];
		this.lastSignal = 0;

		this.underruns = 0;
		this.dropped = 0;
		this.overflowEvents = 0;
		this.overflowResetsAvoided = 0;
		this.recentOverflows = [];
		this.tick = 0;
		this.received = 0;
        this.captured = 0;
        this.rendered = 0;
        this.played = 0;
		this.receivedPackets = 0;
		this.firstDropAt = null;
		this.lastDropAt = null;
		this.port.onmessage = ({ data }) => {
			if (data.type === "clear") {
				this.read = this.write = this.count = 0;
				this.playing = false;
				this.gapStartFrame = -1;

				// Fade out from the last audible sample instead of clicking to zero.
				this.fade = Math.min(this.fade, 1);
				return;
			}
			if (data.type !== "audio" || !(data.samples instanceof Float32Array))
				return;
			this.received += data.samples.length;
			this.receivedPackets++;
			for (const sample of data.samples) {
				if (this.count === this.ring.length) {
					if (++this.read === this.ring.length) this.read = 0;
					this.count--;
					this.dropped++;
					this.firstDropAt ??= currentFrame / sampleRate;
					this.lastDropAt = currentFrame / sampleRate;
				}
				this.ring[this.write] = Number.isFinite(sample) ? sample : 0;
				if (++this.write === this.ring.length) this.write = 0;
				this.count++;
			}
			// Experimental 500 ms ceiling: absorb bursty WASM output without truncating speech.
			const limit = 24000;
			if (this.count > limit) {
				const skip = this.count - limit;
				this.read = (this.read + skip) % this.ring.length;
				this.count -= skip;
				this.overflowEvents++;
				if (this.playing) this.overflowResetsAvoided++;
				this.recentOverflows.push({ atSeconds: currentFrame / sampleRate, skippedMs: skip / 48, playing: this.playing });
				if (this.recentOverflows.length > 12) this.recentOverflows.shift();
				this.dropped += skip;
				this.firstDropAt ??= currentFrame / sampleRate;
				this.lastDropAt = currentFrame / sampleRate;
			}
		};
	}
	process(inputs, outputs) {
		const input = inputs[0]?.[0];
		const output = outputs[0]?.[0];
		if (input) {
            this.captured += input.length;
			for (let i = 0; i < input.length; i++) {
				this.capture[this.captureIndex++] = input[i];
				if (this.captureIndex === 960) {
					const packet = this.capture;
					this.capture = new Float32Array(960);
					this.captureIndex = 0;
					this.port.postMessage({ type: "capture", samples: packet }, [
						packet.buffer,
					]);
				}
			}
		}
		if (output) {
            this.rendered += output.length;
			// Recover only after enough new PCM has arrived; never alter playback rate.
			if (!this.playing && this.count >= this.prebuffer) {
				this.playing = true;
				if (this.gapStartFrame >= 0) {
					const duration = Math.max(0, currentFrame - this.gapStartFrame);
					this.gapSamples += duration;
					this.maxGapSamples = Math.max(this.maxGapSamples, duration);
					this.gapEvents++;
					this.recentGaps.push({
						durationMs: (duration * 1000) / sampleRate,
						atSeconds: currentFrame / sampleRate,
						signal: this.lastSignal,
					});
					if (this.recentGaps.length > 12) this.recentGaps.shift();
					this.gapStartFrame = -1;
				}
			}
			for (let i = 0; i < output.length; i++) {
				if (!this.playing || this.count < 2) {
					if (this.playing) {
						this.underruns++;
						this.playing = false;
						this.gapStartFrame = currentFrame;
						this.lastSignal = Math.abs(this.last);
					}
					this.fade = Math.max(0, this.fade - 1 / 240);
					output[i] = this.last * this.fade;
					continue;
				}
				const sample = this.ring[this.read];
				if (++this.read === this.ring.length) this.read = 0;
				this.count--;
                this.played++;
				this.fade = Math.min(1, this.fade + 1 / 240);
				let value=sample;
 if(this.outputRate<sampleRate){const a=1-Math.exp(-2*Math.PI*this.outputRate*0.45/sampleRate);this.filterState+=a*(value-this.filterState);this.filterState2+=a*(this.filterState-this.filterState2);value=this.filterState2;}
 output[i] = value * this.fade;
				this.last = sample;
			}
		}
		if (++this.tick === 100) {
			this.tick = 0;
			this.port.postMessage({
				type: "stats",
				bufferedMs: this.count / 48,
				underruns: this.underruns,
				dropped: this.dropped,
				overflowEvents: this.overflowEvents,
				overflowResetsAvoided: this.overflowResetsAvoided,
				recentOverflows: this.recentOverflows,
				received: this.received,
                captured: this.captured, rendered: this.rendered, played: this.played, frame: currentFrame,
				receivedPackets: this.receivedPackets,
				firstDropAt: this.firstDropAt,
				lastDropAt: this.lastDropAt,
				prebufferMs: this.prebuffer / 48,
				completedGaps: this.gapEvents,
				totalGapMs: this.gapSamples / 48,
				maxGapMs: this.maxGapSamples / 48,
				recentGaps: this.recentGaps,
			});
		}
		return true;
	}
}
registerProcessor("voracle-processor", VoracleProcessor);
