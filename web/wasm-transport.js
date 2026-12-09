window.createVoracleWasmTransport = () => {
    const worker = new Worker(new URL('/wasm-worker.mjs', location.origin), { type: 'module' });
    const transport = {
        readyState: 1,
        bufferedAmount: 0,
        send(data) {
            if (data instanceof ArrayBuffer) {
                this.bufferedAmount += data.byteLength;
                worker.postMessage(data, [data]);
            } else {
                worker.postMessage(JSON.parse(data));
            }
        },
        close() {
            this.readyState = 3;
            worker.terminate();
        }
    };
    worker.onmessage = ({ data }) => {
        if (data.consumed) {
            transport.bufferedAmount -= 960 * 4;
        } else {
            transport.onmessage?.({ data: data instanceof ArrayBuffer ? data : JSON.stringify(data) });
        }
    };
    worker.onerror = event => {
        transport.onmessage?.({ data: JSON.stringify({ error: event.message || 'WASM worker failed' }) });
    };
    return transport;
};
