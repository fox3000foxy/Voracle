class VOracleProcessor extends AudioWorkletProcessor {
    constructor() {
        super();

        this.capture = new Float32Array(960);
        this.position = 0;

        this.ring = new Float32Array(96000);
        this.read = 0;
        this.write = 0;
        this.count = 0;

        this.prebuffer = 11520;
        this.fraction = 0;
        this.speed = 1.0;
        this.playing = false;
        this.monitor = true;
        this.underruns = 0;
        this.dropped = 0;
        this.tick = 0;

        this.port.onmessage = ({data}) => {
            if (data.reset) {
                this.read = this.write = this.count = 0;
                this.playing = false;
                this.underruns = this.dropped = 0;
                this.fraction = 0;
                this.speed = 1.0;
                return;
            }

            if (data.bufferMs !== undefined) {
                this.prebuffer = sampleRate*data.bufferMs/1000;
                return;
            }

            if (data.monitor !== undefined) {
                this.monitor = data.monitor;
                return;
            }

            for (const x of data) {
                if (this.count === this.ring.length) {
                    this.read = (this.read+1)%this.ring.length;
                    this.count--;
                    this.dropped++;
                }

                this.ring[this.write] = x;
                this.write = (this.write+1)%this.ring.length;
                this.count++;
            }

            const limit = this.prebuffer + sampleRate*0.80;

            while (this.count > limit) {
                this.read = (this.read+1)%this.ring.length;
                this.count--;
                this.dropped++;
            }
        };
    }

    process(inputs, outputs) {
        const input = inputs[0]?.[0];
        const output = outputs[0]?.[0];

        if (input) {
            for (const x of input) {
                this.capture[this.position++] = x;

                if (this.position === 960) {
                    const packet = this.capture;

                    this.port.postMessage(
                        packet, [packet.buffer]
                    );

                    this.capture = new Float32Array(960);
                    this.position = 0;
                }
            }
        }

        if (output) {
            const target = this.prebuffer + sampleRate*0.08;
            const error = (this.count-target)/sampleRate;

            const desired = Math.max(
                0.99, Math.min(1.01, 1+error*0.05)
            );

            this.speed += (desired-this.speed)*0.02;

            if (this.count >= this.prebuffer)
                this.playing = true;

            for (let i=0; i<output.length; i++) {
                if (this.playing && this.count) {
                    const next = (this.read+1)%this.ring.length;
                    const a = this.ring[this.read];
                    const b = this.count > 1
                        ? this.ring[next] : a;

                    output[i] = this.monitor
                        ? a+(b-a)*this.fraction : 0;

                    this.fraction += this.speed;

                    while (this.fraction >= 1 && this.count) {
                        this.read = (this.read+1)%this.ring.length;
                        this.count--;
                        this.fraction--;
                    }
                } else {
                    if (this.playing) this.underruns++;
                    this.playing = false;
                    output[i] = 0;
                }
            }
        }

        if (++this.tick >= 100) {
            this.tick = 0;

            this.port.postMessage({
                buffer: this.count/sampleRate*1000,
                underruns: this.underruns,
                dropped: this.dropped
            });
        }

        return true;
    }
}

registerProcessor("voracle", VOracleProcessor);
