# Unified native Voracle roadmap

The public repository is the shared source of truth for Android, Windows and Linux.
Private voice assets, branding and artifacts remain outside this repository.

## Migration
- [x] Remove legacy web and extension sources (retain history).
- [x] Port native Beatrice memory optimizations and ARM NEON.
- [x] Port Android environmental renderer, controls and ambience assets.
- [x] Export public multispeaker weights and integrate native JNI.
- [ ] Validate Android build, all voices, pitch, switching, ambience and audio routing.
- [ ] Remove obsolete ONNX assets, notices and preparation scripts where no longer needed.

## Priority: lossless multispeaker weight deduplication
- [ ] Inventory byte-identical tensors and speaker-specific embeddings and projected attention K/V.
- [ ] Measure baseline: 271 MiB native public weights, APK size, load time, RSS/PSS and RTF.
- [ ] Define a versioned shared-weight format with explicit speaker records and validated bounds.
- [ ] Export common tensors once; retain exact FP32 speaker-specific data.
- [ ] Update native loader and Android packaging; keep legacy reader until migration is validated.
- [ ] Compare all 15 voices against the existing native format on identical input and pitch; require bit-identical output on the same deterministic backend or investigate every discrepancy.
- [ ] Measure package size, switching latency, memory, sustained RTF and audio continuity.
- [ ] Consider FP16/INT8 only as a separate experiment after lossless validation.

## Desktop parity
- [ ] Port audio queue, lifecycle and memory improvements to Windows and Linux.
- [ ] Integrate environmental renderer and matching controls.
- [ ] Validate desktop builds, routing and all voices.

## Build variants and distribution
- [ ] Load voice IDs, labels, speaker indices and pitch defaults from a validated catalog.
- [ ] Hide selector for a single voice; migrate unavailable saved selections.
- [ ] Inject variant models, title and icon at build time; keep one Android application ID.
- [ ] Verify signing certificate compatibility and monotonic version codes.
- [ ] Build public artifacts in public CI; build private artifacts only in access-restricted private CI using a pinned reviewed public commit.
- [ ] Audit repository access, workflow permissions, logs, caches and artifacts for private asset leakage.
- [ ] Verify model and ambience redistribution rights and attribution.
- [ ] Run cross-platform regression tests before release.
