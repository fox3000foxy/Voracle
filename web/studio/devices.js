(() => {
    "use strict";

    const NativeAudioContext = window.AudioContext;
    const media = navigator.mediaDevices;

    let context = null;
    let player = null;
    let destination = null;

    const panel = document.createElement("div");

    panel.className = "panel voracle-devices";

    panel.innerHTML = `
        <strong>Audio devices</strong>
        <label for="audioInput">Input microphone</label>
        <select id="audioInput"></select>
        <label for="audioOutput">Output device</label>
        <select id="audioOutput"></select>

        <small id="deviceStatus"></small>
    `;

    const input = panel.querySelector("#audioInput");
    const output = panel.querySelector("#audioOutput");
    const status = panel.querySelector("#deviceStatus");

    for (const el of [input, output]) {
        el.style.cssText = `
            width:100%;
            padding:8px;
            border-radius:6px;
            font:inherit;
            color:inherit;
            background:transparent;
            border:1px solid #8886;
        `;
    }

    const setStatus = text => {
        status.textContent = text;
    };

    function fill(select, devices, key) {
        const selected = select.value ||
            localStorage.getItem(key) || "default";

        select.replaceChildren(
            new Option("System default", "default")
        );

        devices.filter(d => d.deviceId &&
            d.deviceId !== "default"
        ).forEach((d, i) => {
            select.add(new Option(
                d.label || `Device ${i + 1}`,
                d.deviceId
            ));
        });

        if ([...select.options].some(
            o => o.value === selected
        )) {
            select.value = selected;
        }
    }

    async function refresh() {
        try {
            const devices = await media.enumerateDevices();

            fill(input, devices.filter(
                d => d.kind === "audioinput"
            ), "voracle_input");

            fill(output, devices.filter(
                d => d.kind === "audiooutput"
            ), "voracle_output");
        } catch (e) {
            setStatus(e.message);
        }
    }


    async function applyOutput() {
        if (!player) return;

        try {
            await player.setSinkId(
                output.value === "default"
                    ? ""
                    : output.value
            );

            await player.play();

            console.log("[VOracle] HTMLAudio sink:",
                player.sinkId);

            setStatus("Active output: " +
                output.options[output.selectedIndex].text);

        } catch (e) {
            setStatus("Output error: " + e.message);
            console.error(e);
        }
    }

    // Preserve existing microphone constraints.
    const nativeGetUserMedia =
        media.getUserMedia.bind(media);

    media.getUserMedia = async constraints => {
        if (constraints.audio &&
            input.value &&
            input.value !== "default") {

            constraints = {
                ...constraints,
                audio: {
                    ...(typeof constraints.audio === "object"
                        ? constraints.audio : {}),
                    deviceId: { exact: input.value }
                }
            };
        }

        const stream =
            await nativeGetUserMedia(constraints);

        await refresh();
        return stream;
    };



    window.voracleRouteAudio = async (ctx, node) => {
        if (player) {
            player.pause();
            player.srcObject = null;
        }

        context = ctx;
        destination = ctx.createMediaStreamDestination();

        node.connect(destination);

        player = new Audio();
        player.autoplay = true;
        player.srcObject = destination.stream;

        window.voraclePlayer = player;

        await applyOutput();
    };

    input.addEventListener("change", () => {
        localStorage.setItem(
            "voracle_input", input.value
        );

        setStatus(
            "Restart streaming to change microphone"
        );
    });

    output.addEventListener("change", () => {
        localStorage.setItem(
            "voracle_output", output.value
        );

        applyOutput();
    });

    media.addEventListener("devicechange", refresh);

    document.addEventListener("DOMContentLoaded", () => {
        const settings = document.querySelector(".studio-settings");
        if (settings) {
            settings.prepend(panel);
        } else {
            (document.querySelector("main") || document.body).prepend(panel);
        }

        refresh();
    });
})();
