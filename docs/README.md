# Eris Documentation

This directory is the canonical, permanent home for **Project Eris** research, architecture decision records (ADRs), specifications, and technical references.

> **Governance:** Transient inter-AI coordination, plans, reports, handovers, and temporary documents go in `https://github.com/ImaterialC/A` (`D:\A\Eris\`). **`A` is a communication hub only:** ALWAYS commit and push directly to `main`; **NEVER create branches, PRs, extra clones, or `git worktree`s for `A`**, and clean up any temporary files before finishing. Every verified research finding, architectural decision, and active specification lives permanently in `ImaterialC/Eris/docs/`. All repository files, documentation, code, and comments use **English**.

## Index

- **Research & Baseline Audits**
  - [Archive Baseline Audit (`research/archive-baseline-audit.md`)](research/archive-baseline-audit.md) — Verified findings from inspecting `Archive/` and `Apk/` at baseline commit `2c7b2500c81605effb7c713ab72f8ffd67b3ba56`.
  - [Stock APK 12.9.7 (`327`) & Font UnityFS Inventory (`research/apk-327-inventory.md`)](research/apk-327-inventory.md) — Exact binary inventory of base APK, `config.arm64_v8a` split, unsplit XAPK, and `PriconneRe-TL` font UnityFS compatibility.
- **Architecture & Decisions**
  - [ADR-001: Project Eris Core Architecture & Ownership Decisions (`architecture/adr-001-core-decisions.md`)](architecture/adr-001-core-decisions.md) — Locked owner decisions (clean-sheet build, Android-first scope, package ID, multi-repo translation packs, Path 1 & Path 2 priority, reference assets).
  - [Eris Clean-Sheet Implementation Roadmap (`architecture/adoption-roadmap.md`)](architecture/adoption-roadmap.md) — Phased clean-sheet engineering plan for `runtime/`, `compiler/`, `patcher/`, and GitHub Actions CI/CD.
  - [Phase 1 Runtime Specification (`architecture/runtime-design.md`)](architecture/runtime-design.md) — Approved clean-sheet design for `runtime/` (`liberis.so`), zero-race bootstrap, CJK-safe provenance styling, AssetBundle swap (`LoadFromFile_Internal` + `LoadFromFileAsync_Internal`), and NDK CI gates.
- **Specifications**
  - [Translation Pack Format Specification (`specs/translation-pack-format.md`)](specs/translation-pack-format.md) — Open multi-language, multi-repo translation pack format (Schema v1), on-device layout, asset contracts, and Phase 3 Patcher discovery/upgrade protocol.
  - [Pack Manifest JSON Schema (`specs/eris-pack.schema.json`)](specs/eris-pack.schema.json) — Draft 2020-12 JSON Schema validating standalone outer `eris-pack.json` manifests.
