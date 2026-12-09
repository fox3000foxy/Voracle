(() => {
    let socket = null;
    let lastConfig = null;

    const send = WebSocket.prototype.send;

    function settings() {
        return {
            vocoder: document.getElementById("vocoderHD").value,
            past: Number(document.getElementById("vocoderPast").value),
            future: Number(
                document.getElementById("vocoderFuture").value
            )
        };
    }

    WebSocket.prototype.send = function(data) {
        if (typeof data === "string") {
            try {
                const c = JSON.parse(data);

                if ("vc" in c || "steps" in c) {
                    socket = this;
                    lastConfig = c;

                    data = JSON.stringify({
                        ...c,
                        ...settings()
                    });
                }
            } catch {}
        }

        return send.call(this, data);
    };

    window.addEventListener("DOMContentLoaded", () => {
        const panel = document.createElement("div");

        panel.style.cssText = `
            padding:16px;
            margin:12px;
            border:1px solid #555;
            border-radius:12px;
            display:flex;
            flex-wrap:wrap;
            align-items:center;
            gap:12px;
        `;

        panel.innerHTML = `
            <strong>Inference engine</strong>

            <select id="vocoderHD">
    <option value="full_cpp_int8" selected>
        Full C++ INT8 - 22.05 kHz
    </option>
    <option value="full_cpp">
        Full C++ FP32 - 22.05 kHz
    </option>
</select>

            
    <label>Past context (FreeV)</label>
    <select id="vocoderPast">
        <option value="4">4 frames</option>
        <option value="8" selected>8 frames</option>
        <option value="12">12 frames</option>
        <option value="16">16 frames</option>
        <option value="24">24 frames</option>
        <option value="30">30 frames</option>
    </select>

    <label>Future context (frames)</label>
    <select id="vocoderFuture">
        <option value="0">0</option>
        <option value="4" selected>4</option>
        <option value="8">8</option>
        <option value="12">12</option>
        <option value="16">16</option>
        <option value="23">23</option>
        <option value="30">30</option>
    </select>

        `;

        document.body.prepend(panel);

        panel.addEventListener("change", () => {
            if (
                socket &&
                socket.readyState === WebSocket.OPEN &&
                lastConfig
            ) {
                socket.send(JSON.stringify({
                    ...lastConfig,
                    ...settings()
                }));
            }
        });
    });
})();
