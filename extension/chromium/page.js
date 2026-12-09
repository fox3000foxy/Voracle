(() => {
	if (window.__voracleInjected || !navigator.mediaDevices) return;
	window.__voracleInjected = true;
	const ID = "voracle-virtual-microphone";
	const originalGet = navigator.mediaDevices.getUserMedia.bind(
		navigator.mediaDevices,
	);
	const originalEnum = navigator.mediaDevices.enumerateDevices.bind(
		navigator.mediaDevices,
	);
	let enabled = true;
	let workletUrl = null;
 let bufferMs=350, outputRate=48000;
	let sessionCounter = 0;
	const active = new Set();
	const pending = new Set();
	window.addEventListener("message", (event) => {
		if (
			event.source !== window ||
			event.data?.source !== "voracle-extension" ||
			event.data.type !== "settings"
		)
			return;
		enabled = event.data.enabled === true;
 bufferMs=Math.max(40,Math.min(350,Number(event.data.bufferMs)||350));
 outputRate=[8000,16000,22050,24000,32000,44100,48000].includes(event.data.outputRate)?event.data.outputRate:48000;
		if (
			typeof event.data.workletUrl === "string" &&
			event.data.workletUrl.startsWith("chrome-extension://")
		)
			workletUrl = event.data.workletUrl;
		if (!enabled) {
			for (const token of pending) token.cancelled = true;
			for (const session of [...active]) session.stop();
		}
	});
	window.postMessage({ source: "voracle-page", type: "ready" }, "*");
	navigator.mediaDevices.enumerateDevices = async () => {
		const devices = await originalEnum();
		if (enabled)
			devices.push({
				deviceId: ID,
				groupId: "voracle",
				kind: "audioinput",
				label: "Voracle Virtual Microphone",
				toJSON() {
					return {
						deviceId: this.deviceId,
						groupId: this.groupId,
						kind: this.kind,
						label: this.label,
					};
				},
			});
		return devices;
	};
	const requested = (audio) => {
		if (!audio || typeof audio !== "object") return false;
		const id = audio.deviceId;
		return (
			id === ID ||
			id?.exact === ID ||
			id?.ideal === ID ||
			(Array.isArray(id?.exact) && id.exact.includes(ID))
		);
	};
	navigator.mediaDevices.getUserMedia = async (constraints) => {
		if (!enabled || !requested(constraints?.audio))
			return originalGet(constraints);
		if (!workletUrl)
			throw new DOMException("Voracle extension not ready", "NotReadableError");
		const token = { cancelled: false };
		pending.add(token);
		let physical, camera, context, source, processor, destination, session;
		const sessionId = `voracle-${++sessionCounter}-${Math.random()}`;
		let connected = false;
		let roleOwner = false;
		let onBridge;
		const check = () => {
			if (token.cancelled || !enabled)
				throw new DOMException("Voracle disabled", "AbortError");
		};
		try {
			physical = await originalGet({
				audio: {
					echoCancellation: false,
					noiseSuppression: false,
					autoGainControl: false,
				},
				video: false,
			});
			check();
			if (constraints?.video) {
				camera = await originalGet({ audio: false, video: constraints.video });
				check();
			}
			context = new AudioContext({ sampleRate: 48000 });
            await context.suspend();
			if (context.sampleRate !== 48000)
				throw new Error("Voracle requires 48 kHz");
			await context.audioWorklet.addModule(workletUrl);
			check();
			source = context.createMediaStreamSource(physical);
			processor = new AudioWorkletNode(context, "voracle-processor", {
				numberOfInputs: 1,
				numberOfOutputs: 1,
				outputChannelCount: [1],
 processorOptions:{bufferMs,outputRate},
			});
			destination = context.createMediaStreamDestination();
			source.connect(processor).connect(destination);
			const connectedPromise = new Promise((resolve, reject) => {
				const timeout = setTimeout(
					() => reject(new Error("Voracle WASM initialization timed out")),
					120000,
				);
				onBridge = (event) => {
					if (
						event.source !== window ||
						event.data?.source !== "voracle-bridge" ||
						event.data.sessionId !== sessionId
					)
						return;
					const msg = event.data;
					if (msg.type === "role") {
						roleOwner = msg.owner;
						connected = true;
						clearTimeout(timeout);
						resolve();
					}
					if (msg.type === "error") {
						clearTimeout(timeout);
						reject(new Error(msg.error));
						session?.stop();
					}
					if (msg.type === "audio")
						processor?.port.postMessage({
							type: "audio",
							samples: new Float32Array(msg.samples),
						});
					if (msg.type === "status" && msg.reset)
						processor?.port.postMessage({ type: "clear" });
				};
				window.addEventListener("message", onBridge);
			});
			window.postMessage(
				{ source: "voracle-page", type: "connect", sessionId },
				"*",
			);
			await connectedPromise;
			check();
			const stream = new MediaStream([
				...destination.stream.getAudioTracks(),
				...(camera?.getVideoTracks() || []),
			]);
			let stopped = false;
			session = {
				stop() {
					if (stopped) return;
					stopped = true;
					active.delete(session);
					window.removeEventListener("message", onBridge);
					window.postMessage(
						{ source: "voracle-page", type: "disconnect", sessionId },
						"*",
					);
					processor.port.onmessage = null;
					for (const track of physical.getTracks()) track.stop();
					for (const track of camera?.getTracks() || []) track.stop();
					for (const track of destination.stream.getTracks()) track.stop();
					try {
						source.disconnect();
						processor.disconnect();
					} catch {}
					context.close().catch(() => {});
				},
			};
			active.add(session);
			processor.port.onmessage = (event) => {
				if (event.data.type === "stats") {
					window.__voracleAudioStats = event.data;
					return;
				}
				if (
					stopped ||
					event.data.type !== "capture" ||
					!connected ||
					!roleOwner
				)
					return;
				window.postMessage(
					{
						source: "voracle-page",
						type: "capture",
						sessionId,
						samples: Array.from(event.data.samples),
					},
					"*",
				);
			};
			await context.resume();
            check();
            const track = destination.stream.getAudioTracks()[0];
			const originalStop = track.stop.bind(track);
			track.stop = () => {
				session.stop();
				originalStop();
			};
			physical
				.getAudioTracks()[0]
				?.addEventListener("ended", () => session.stop(), { once: true });
			track.addEventListener("ended", () => session.stop(), { once: true });
			pending.delete(token);
			return stream;
		} catch (error) {
			if (session) session.stop();
			else {
				for (const track of physical?.getTracks() || []) track.stop();
				for (const track of camera?.getTracks() || []) track.stop();
				if (onBridge) window.removeEventListener("message", onBridge);
				window.postMessage(
					{ source: "voracle-page", type: "disconnect", sessionId },
					"*",
				);
				await context?.close().catch(() => {});
			}
			throw error;
		} finally {
			pending.delete(token);
		}
	};
})();
