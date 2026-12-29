#!/usr/bin/env python3
"""Monotonicity guards and 1-build grace-window asset pruning for rolling GitHub Releases."""

from __future__ import annotations

import argparse
import json
from pathlib import Path
from typing import Any


def referenced_release_assets(manifest: dict[str, Any]) -> set[str]:
    names: set[str] = set()
    app = manifest.get("app") or {}
    flavors = app.get("flavors") or {}
    for entry in flavors.values():
        if isinstance(entry, dict) and entry.get("asset"):
            names.add(str(entry["asset"]))
    runtime = manifest.get("runtime") or {}
    arm = runtime.get("arm64_v8a")
    if isinstance(arm, dict) and arm.get("asset"):
        names.add(str(arm["asset"]))
    cli = manifest.get("cli")
    if isinstance(cli, dict) and cli.get("asset"):
        names.add(str(cli["asset"]))
    return names


def referenced_pack_assets(manifest: dict[str, Any]) -> set[str]:
    names: set[str] = set()
    tiers = manifest.get("tiers") or {}
    for entry in tiers.values():
        if isinstance(entry, dict) and entry.get("archive"):
            names.add(str(entry["archive"]))
    return names


def check_monotonic_release(incoming: dict[str, Any], existing: dict[str, Any] | None) -> tuple[bool, str]:
    if not existing:
        return True, "No existing release manifest"
    inc_code = int((incoming.get("app") or {}).get("version_code", 0))
    ext_code = int((existing.get("app") or {}).get("version_code", 0))
    if inc_code < ext_code:
        return False, f"Incoming version_code {inc_code} is older than existing {ext_code}"
    return True, f"Incoming version_code {inc_code} >= existing {ext_code}"


def check_monotonic_pack(incoming: dict[str, Any], existing: dict[str, Any] | None) -> tuple[bool, str]:
    if not existing:
        return True, "No existing pack manifest"
    inc_ts = str(incoming.get("generated_at", ""))
    ext_ts = str(existing.get("generated_at", ""))
    if inc_ts and ext_ts and inc_ts < ext_ts:
        return False, f"Incoming generated_at {inc_ts} is older than existing {ext_ts}"
    inc_tv = str((incoming.get("capabilities") or {}).get("truth_version", ""))
    ext_tv = str((existing.get("capabilities") or {}).get("truth_version", ""))
    if inc_tv.isdigit() and ext_tv.isdigit() and int(inc_tv) < int(ext_tv):
        return False, f"Incoming truth_version {inc_tv} is older than existing {ext_tv}"
    return True, f"Incoming pack {incoming.get('version')} is fresh"


def stale_assets(
    attached: list[str],
    manifest_name: str,
    current_assets: set[str],
    previous_assets: set[str],
) -> list[str]:
    keep = {manifest_name} | current_assets | previous_assets
    return sorted(name for name in attached if name not in keep)


def _load_optional(path: Path | None) -> dict[str, Any] | None:
    if path is None or not path.is_file():
        return None
    text = path.read_text(encoding="utf-8").strip()
    if not text:
        return None
    return json.loads(text)


def main() -> int:
    parser = argparse.ArgumentParser(description="Rolling GitHub Release safety helpers")
    sub = parser.add_subparsers(dest="cmd", required=True)

    p_check = sub.add_parser("check-monotonic")
    p_check.add_argument("--kind", required=True, choices=["release", "pack"])
    p_check.add_argument("--incoming", required=True, type=Path)
    p_check.add_argument("--existing", type=Path, default=None)
    p_check.add_argument("--github-output", type=Path, default=None)

    p_stale = sub.add_parser("list-stale")
    p_stale.add_argument("--kind", required=True, choices=["release", "pack"])
    p_stale.add_argument("--manifest-name", required=True)
    p_stale.add_argument("--current", required=True, type=Path)
    p_stale.add_argument("--previous", type=Path, default=None)
    p_stale.add_argument("--attached-json", required=True, type=Path)

    args = parser.parse_args()

    if args.cmd == "check-monotonic":
        incoming = json.loads(args.incoming.read_text(encoding="utf-8"))
        existing = _load_optional(args.existing)
        ok, reason = (
            check_monotonic_release(incoming, existing)
            if args.kind == "release"
            else check_monotonic_pack(incoming, existing)
        )
        print(f"should_publish={'true' if ok else 'false'} ({reason})")
        if args.github_output is not None:
            with args.github_output.open("a", encoding="utf-8") as fp:
                fp.write(f"should_publish={'true' if ok else 'false'}\n")
                fp.write(f"reason={reason}\n")
        return 0

    if args.cmd == "list-stale":
        current = json.loads(args.current.read_text(encoding="utf-8"))
        previous = _load_optional(args.previous) or {}
        attached_raw = json.loads(args.attached_json.read_text(encoding="utf-8"))
        attached = [
            str(item["name"]) if isinstance(item, dict) else str(item)
            for item in attached_raw
        ]
        extractor = referenced_release_assets if args.kind == "release" else referenced_pack_assets
        for name in stale_assets(attached, args.manifest_name, extractor(current), extractor(previous)):
            print(name)
        return 0

    return 2


if __name__ == "__main__":
    raise SystemExit(main())
