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
- [x] Load voice IDs, labels, speaker indices and pitch defaults from a validated catalog.
- [x] Hide selector for a single voice; migrate unavailable saved selections.
- [x] Single fixed-identity application: no build-time editions or app-name/application-ID/icon overrides; native optimizations retained.
- [ ] Verify signing certificate compatibility and monotonic version codes.
- [ ] Build public artifacts in public CI; build private artifacts only in access-restricted private CI using a pinned reviewed public commit.
- [ ] Audit repository access, workflow permissions, logs, caches and artifacts for private asset leakage.
- [ ] Verify model and ambience redistribution rights and attribution.
- [ ] Run cross-platform regression tests before release.

## Runtime voice packs / official Flamingo (2.4.2)
- [x] Runtime pack importers (Android + desktop) with strict ZIP/catalog/model validation; built-ins are non-deletable.
- [x] Canonical runtime ZIP converted from the pinned official pack with `tools/official-flamingo-pack.py`; original ZIP untouched.
- [x] Reserved pack id `official-flamingo` refused at import/scan/delete, so built-in Flamingo voices are never duplicated or deleted.
- [x] Optional `icon.png` / `icons/<voice_id>.png` in the runtime pack format (PNG only, ≤512×512, ≤1 MiB, header-validated), rendered in pack management and the voice selector with a generic fallback; iconless packs stay compatible.
- [x] CI pins the official ZIP by SHA-256 and stages built-in catalog/models from it; release signing retained; version 2.4.2 (code 20).

## Localization (2.4.3)
- [ ] Automatically select the UI language from the Android device locale and the desktop system locale.
- [ ] Fall back to English when the locale is unsupported or a translation is missing.
- [ ] Externalize UI strings using Android string resources and Qt translation catalogs.
- [ ] Test locale changes, regional variants and English fallback on Android and desktop.
