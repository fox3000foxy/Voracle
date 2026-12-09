postMessage({ phase: "bootstrap" });
import("./wasm-worker-core.mjs")
	.then(() => postMessage({ phase: "core-imported" }))
	.catch((error) =>
		postMessage({
			phase: "core-import-failed",
			error: String(error),
			stack: error?.stack,
		}),
	);
