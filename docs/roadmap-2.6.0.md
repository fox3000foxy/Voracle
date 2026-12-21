# Voracle 2.6.0 - Low Footprint

Prerequisite: validated 2.5.0 architecture refactor. Rebase this branch onto main after 2.5.0 merges. One application, not a separate low-end edition. Preserve audio quality, existing features, offline operation, pack compatibility and all supported platforms.

## 1. Baseline and GUI replacement
- [ ] Benchmark Qt Widgets, FLTK (preferred candidate), Nuklear and Dear ImGui with equivalent controls and refresh policies.
- [ ] Measure private memory/PSS, RSS, CPU, GPU, wakeups, startup, package size and audio latency p50/p95/p99 under foreground, hidden and loaded conditions.
- [ ] Prefer event-driven 2D rendering without mandatory GPU acceleration; stop unnecessary redraws when hidden.
- [ ] Preserve tray, single instance, themes, accessibility, DPI, remote sessions, 16 locales, RTL and complex-script shaping.
- [ ] Remove Qt only after feature parity and measured benefit. Check licenses and static-linking obligations.

## 2. Autonomous native core
- [ ] Decouple controller, settings, pack validation and device management from GUI.
- [ ] Optional GUI, CLI and headless operation; evaluate service mode without requiring extra processes.
- [ ] Share native audio pipeline across Windows, Linux and Android; retain native WASAPI/MMDevice and PulseAudio backends.

## 3. Memory and allocations
- [ ] Profile Beatrice alone and complete application before optimizing.
- [ ] Load selected speaker only; reuse existing shared weights across switches; evaluate read-only memory mapping.
- [ ] Preallocate/reuse scratch and audio buffers; eliminate unnecessary copies and allocations.
- [ ] Release unused effect resources outside real-time path; preserve hot-toggle behavior.
- [ ] Audit ownership, leaks, fragmentation, races and thread lifetimes with sanitizers and long sessions.

## 4. Latency and CPU
- [ ] Eliminate avoidable real-time allocations, blocking locks and polling; optimize queues, synchronization and context switches.
- [ ] Profile SSE2, AVX2 and NEON kernels, resampling, RNNoise, Silero VAD and environmental effects; bypass disabled effects.
- [ ] Determine minimum stable buffers, scheduling and overload recovery; verify sustained vowels and continuity.
- [ ] Measure RTF, deadline misses, underruns, resyncs and actual end-to-end latency; do not trade audio quality for speed.

## 5. Disk and dependencies
- [ ] Audit packaged libraries; test removal of software OpenGL and D3D compiler on real Windows machines including remote sessions.
- [ ] Evaluate selective static linking, LTO, dead-code elimination and resource compression.
- [ ] Evaluate optional minimal download without preinstalled packs alongside full offline distribution; preserve existing packs and licenses.

## 6. Power and startup
- [ ] Defer model and optional resource loading; reduce timers, polling and CPU wakeups.
- [ ] Minimize worker count without harming deadlines; suspend unused processing.
- [ ] Measure Android battery and thermal behavior, desktop idle power and startup.

## 7. Release gates
- [ ] Compare against validated 2.5.0 using identical input, models, pitch, effects and hardware.
- [ ] Test Windows/Linux SSE2, AVX2, ARM64 and Android, including Cassandra, Stella and Galaxy where available.
- [ ] Validate all 15 official voices, imported packs, device hotplug, background conversion, switching, localization and long sessions.
- [ ] Require bit-identical output where deterministic and unchanged; investigate differences and reject unexplained acoustic or functional regressions.
- [ ] Experimental targets: idle memory below 20 MiB (no loaded model, private memory/PSS reported separately), idle CPU near zero, GUI startup below 200 ms, RTF below 1 on defined target hardware, zero avoidable real-time allocations, zero detected leaks, no mandatory dedicated GPU or network, measurable package reduction.
- [ ] Report actual metrics and limitations; targets are not guarantees. Keep Beatrice and audio quality unless separately approved.
- [ ] Publish only after validation; no version bump during roadmap planning.
