# Eris Documentation

This directory is the canonical, permanent home for **Project Eris** research, architecture decision records (ADRs), specifications, and technical references.

> **Governance:** Transient inter-AI coordination messages (e.g., via `ImaterialC/A`) are strictly temporary couriers and are **not** part of Eris. Every verified research finding, architectural decision, and active plan lives permanently in `ImaterialC/Eris/docs/`. All repository files, documentation, code, and comments use **English**.

## Index

- **Research & Baseline Audits**
  - [Archive Baseline Audit (`research/archive-baseline-audit.md`)](research/archive-baseline-audit.md) — Verified findings from inspecting `Archive/` and `Apk/` at commit `2c7b2500c81605effb7c713ab72f8ffd67b3ba56`.
- **Architecture & Decisions**
  - [ADR-001: Project Eris Core Architecture & Ownership Decisions (`architecture/adr-001-core-decisions.md`)](architecture/adr-001-core-decisions.md) — Locked owner decisions (clean-sheet build, Android-first scope, package ID, multi-repo translation packs, installation paths, and reference assets).
  - [Eris Clean-Sheet Implementation Roadmap (`architecture/adoption-roadmap.md`)](architecture/adoption-roadmap.md) — Phased clean-sheet engineering plan for `runtime/`, `compiler/`, `patcher/`, optional `zygisk/`, and GitHub Actions CI/CD.
