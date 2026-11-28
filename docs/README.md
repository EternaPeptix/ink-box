# BetterXen Documentation

## Getting Started & Architecture

- [Project README](../README.md) — Overview, quick start, `bx-cli` commands, and verified scope.
- [Roadmap](roadmap.md) — Single authoritative plan (Milestones M0–M6) and completion gates.
- [Parallel Track Architecture](architecture/parallel-tracks.md) — 6-track directory ownership, ABI freeze rule, and multi-agent Git workflow.
- [Wave 1 Parallel Backlog](issues/wave-1-backlog.md) — Non-overlapping starter issues across Tracks A–F.
- [M3 Parallel Backlog](issues/m3-wave-backlog.md) — Non-overlapping M3 lanes for Branch D1 shader lowering, tiling and telemetry.
- [Frozen ABI Contracts](../abi/README.md) — Cross-DLL C headers (`abi/include/`) and canonical `.def` export tables (`abi/defs/`).
- [Synthetic Conformance Suite](../tests/conformance/README.md) — Auto-discovered PE32+ conformance binaries.
- [Maintainer Testing Guide](maintainer-testing.md) — Build, acceptance, expected graphics, known limitations and cleanup for the hybrid runtime.
- [Changelog](../CHANGELOG.md) — Unreleased and historical changes.

## Architecture Decision Records

- [ADR 0005: CrossOver-based hybrid direction](adr/0005-crossover-hybrid-direction.md) — Pivot to CrossOver + Rosetta 2 + D3DMetal as the external foundation.
- [ADR 0006: Retire in-tree native-first workspace](adr/0006-retire-in-tree-native-workspace.md) — Retirement of paused native code/scripts/docs from `main` (preserved at Git tag `native-first-final`).
- [ADR 0007: API-set win32_bridge shims under CrossOver](adr/0007-api-set-shims-under-crossover.md) — Accepted: CrossOver answers the six API-set import names itself, so the shims are not loaded for static imports.
- [ADR 0008: M2 Shader Format Gate](adr/0008-m2-shader-format-gate.md) — Proposed: Branch D1 (DXIL through D3DMetal, with the measured wave64 and 64-bit-atomic gaps as M3 work); ACCC-only containers refused with `E_NOTIMPL` until a lawful format source exists.
- [ADR 0009: Xbox-layout D3D12 objects](adr/0009-xbox-layout-d3d12-objects.md) — Proposed: `d3d12_xs` gives titles objects with the Xbox object layout and function-table order (generated from the Xbox header), hosting the PC proxies; Phase 1 covers the device chain and the objects it creates.

## Research, Testing & Licensing

- [Hybrid Workloads & Measurement Protocol](testing/hybrid-workloads.md) — Original Windows workloads, receipt fields, timing conventions, and negative controls.
- [M3 Acceptance Runner](testing/m3-acceptance.md) — One command that runs the whole M3 exit-gate fixture set on a CrossOver host and writes a receipt, with exit 2 for UNAVAILABLE.
- [D3D12 Multi-Queue Conformance](testing/d3d12-multiqueue.md) — COPY → COMPUTE → DIRECT fence ordering, byte-exact readback, and missing-wait control.
- [XCRDAPI BCPack Conformance](testing/xcrdapi-bcpack.md) — Byte-exact builtin-table BC1 round-trip through `IDStorageQueueX`, malformed-stream and unsupported-format gates, and the live receipt.
- [CrossOver Licensing & Redistribution Boundaries](research/crossover-licensing.md) — Per-component license review for CrossOver, Wine, DXMT, DXVK, VKD3D-Proton, MoltenVK, D3DMetal, and Rosetta 2.
- [Upstream Research Registry](research/upstream-registry.md) & [Component Reuse Matrix](research/component-reuse-matrix.md) — Public upstream evaluation and provenance screening.
- [Primary-Source Verification (2026-11-25)](research/primary-source-verification-2026-11-25.md) & [Hybrid Backlog Research Record](research/hybrid-backlog-research-2026-11-25.md) — Vendor documentation verification notes.
- [Runtime Integration Source Review](research/maintainer-upstream-review.md) and its [reference revisions](research/maintainer-reference-heads.json) — Upstream source inspected for the supervised runtime; nothing adopted.
- [Upstream Take Inventory (2026-11-29)](research/upstream-take-inventory-2026-11-29.md) — What on upstream `main` is worth taking into our fork, with the XG rewrite flagged as a regression risk.
- [M3](testing/m3-acceptance.md), [M4](testing/m4-acceptance.md) and [M5](testing/m5-acceptance.md) acceptance runners — what each milestone receipt runs, how to reproduce it, and what each receipt does **not** show.
- [Diagnosing a Run That Got Slow](testing/slow-runs.md) — The two measured host causes (GPU wired-memory eviction, App Nap), how to tell them apart from the kernel log, and why `bx-cli` only reports them.
- [Lowering WaveSize(64) to 32 Lanes: Design Note](research/wave64-lowering-design.md) — Three problems (whole-wave reductions, lockstep loops, everything else), where the code goes, how it would be evidenced, and why refusal stays the fallback.
- [VIctory / Halfwave Adaptation Audit (2026-12-01)](research/victory-halfwave-adaptation-audit.md) — What a comparable GPL-3.0 console-on-Apple-Silicon stack does differently, ranked by value to us (wave64 lowering instead of refusal, host slow-state diagnosis, `RTS0` root signatures), with the licence/provenance rule for any port.
- [ViMac Adaptation Audit (2026-12-02)](research/vimac-adaptation-audit.md) — The 18 GB-tuned fork of the same stack: measured D3DMetal behaviour we lacked (host-sized memory budget, freed GPU memory staying in the process, 50 ms draw endings, a queue that ignores submissions while reporting `S_OK`), the atomic-lock *rounds* design for our unfinished 64-bit lane, and why its native Metal backend is not applicable (ADR 0005).
- [Public Technical References](research/sources.md), [Xbox GDK Notes](research/xbox-gdk.md), [RDNA 2 Notes](research/rdna2.md), and [Shader Containers](research/shader-containers.md) — Public specification references for shim and shader work.

## Governance, Security & Legal

- [Engineering & Agent Rules](../AGENTS.md) (`CLAUDE.md` symlink) — Mandatory rules for human contributors and coding agents.
- [Contributing Guidelines](../CONTRIBUTING.md) — Claiming, verification, clean-room policy, and DCO sign-off.
- [Claims & Evidence Classes](claims.toml) — Evidence classification definitions (classes A–D, U).
- [Legal Scope](legal.md), [Dependency Licensing](licenses.md), and [Third-Party Notices](../THIRD_PARTY_NOTICES.md) — Input policy, attribution, and redistribution boundaries.
- [Threat Model](threat-model.md) & [Security Policy](../SECURITY.md) — Isolation boundaries and vulnerability reporting.
