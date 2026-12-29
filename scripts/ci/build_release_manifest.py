#!/usr/bin/env python3
"""Generate and validate eris-release.json for ImaterialC/Eris-Release GitHub Releases."""

from __future__ import annotations

import argparse
import datetime
import hashlib
import json
import re
from pathlib import Path
from typing import Any


ASSET_RE = re.compile(r"^[A-Za-z0-9._-]+$")
SHA256_RE = re.compile(r"^[0-9a-f]{64}$")
COMMIT_RE = re.compile(r"^[0-9a-f]{40}$")
SEMVER_RE = re.compile(r"^[0-9]+\.[0-9]+\.[0-9]+$")


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as fp:
        for chunk in iter(lambda: fp.read(131072), b""):
            h.update(chunk)
    return h.hexdigest()


def asset_entry(path: Path) -> dict[str, Any]:
    if not path.is_file():
        raise FileNotFoundError(f"Missing release asset: {path}")
    name = path.name
    if not ASSET_RE.fullmatch(name):
        raise ValueError(f"Invalid release asset filename: {name!r}")
    size = path.stat().st_size
    if size <= 0:
        raise ValueError(f"Release asset is empty: {path}")
    return {
        "asset": name,
        "size_bytes": size,
        "sha256": sha256_file(path),
    }


def validate_manifest(manifest: dict[str, Any], schema_path: Path | None = None) -> None:
    if manifest.get("schema_version") != 1:
        raise ValueError("schema_version must be 1")
    if manifest.get("channel") not in ("stable", "nightly"):
        raise ValueError(f"Invalid channel: {manifest.get('channel')!r}")
    if not ASSET_RE.fullmatch(str(manifest.get("tag", ""))):
        raise ValueError(f"Invalid tag: {manifest.get('tag')!r}")
    if not COMMIT_RE.fullmatch(str(manifest.get("commit_sha", ""))):
        raise ValueError(f"Invalid commit_sha: {manifest.get('commit_sha')!r}")
    app = manifest["app"]
    if not isinstance(app["version_code"], int) or app["version_code"] < 1:
        raise ValueError("app.version_code must be a positive integer")
    if not SHA256_RE.fullmatch(str(app["signer_sha256"])):
        raise ValueError(f"Invalid app.signer_sha256: {app['signer_sha256']!r}")
    flavors = app["flavors"]
    for key in ("senbei", "agpl_free"):
        entry = flavors[key]
        if not ASSET_RE.fullmatch(entry["asset"]) or not SHA256_RE.fullmatch(entry["sha256"]) or entry["size_bytes"] < 1:
            raise ValueError(f"Invalid flavor entry: {key}")
    if not SHA256_RE.fullmatch(flavors["senbei"]["senbei_jni_sha256"]):
        raise ValueError("Invalid senbei_jni_sha256")
    runtime = manifest["runtime"]
    if not SEMVER_RE.fullmatch(str(runtime["version"])):
        raise ValueError(f"Invalid runtime.version: {runtime['version']!r}")
    arm = runtime["arm64_v8a"]
    if not ASSET_RE.fullmatch(arm["asset"]) or not SHA256_RE.fullmatch(arm["sha256"]) or arm["size_bytes"] < 1:
        raise ValueError("Invalid runtime.arm64_v8a entry")

    if schema_path is not None and schema_path.is_file():
        try:
            import jsonschema

            schema = json.loads(schema_path.read_text(encoding="utf-8"))
            jsonschema.validate(instance=manifest, schema=schema)
        except ImportError:
            pass


def build_manifest(args: argparse.Namespace) -> dict[str, Any]:
    published_at = args.published_at or datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    signer_sha = args.signer_sha256.strip().lower().replace(":", "")
    senbei_entry = asset_entry(args.senbei_apk)
    senbei_entry["senbei_jni_sha256"] = sha256_file(args.senbei_jni)

    manifest: dict[str, Any] = {
        "schema_version": 1,
        "channel": args.channel,
        "tag": args.tag,
        "commit_sha": args.commit_sha.strip().lower(),
        "published_at": published_at,
        "release_url": f"https://github.com/ImaterialC/Eris-Release/releases/tag/{args.tag}",
        "notes": (args.notes or "").strip(),
        "app": {
            "version_name": args.version_name.strip(),
            "version_code": args.version_code,
            "signer_sha256": signer_sha,
            "flavors": {
                "senbei": senbei_entry,
                "agpl_free": asset_entry(args.agpl_free_apk),
            },
        },
        "runtime": {
            "version": args.runtime_version.strip(),
            "commit_sha": args.commit_sha.strip().lower(),
            "arm64_v8a": asset_entry(args.runtime_arm64),
        },
    }
    if args.patcher_cli is not None:
        manifest["cli"] = asset_entry(args.patcher_cli)
    validate_manifest(manifest, args.schema)
    return manifest


def main() -> int:
    parser = argparse.ArgumentParser(description="Build and validate eris-release.json")
    parser.add_argument("--channel", required=True, choices=["stable", "nightly"])
    parser.add_argument("--tag", required=True)
    parser.add_argument("--commit-sha", required=True)
    parser.add_argument("--version-name", required=True)
    parser.add_argument("--version-code", required=True, type=int)
    parser.add_argument("--runtime-version", required=True)
    parser.add_argument("--signer-sha256", required=True)
    parser.add_argument("--senbei-apk", required=True, type=Path)
    parser.add_argument("--senbei-jni", required=True, type=Path)
    parser.add_argument("--agpl-free-apk", required=True, type=Path)
    parser.add_argument("--runtime-arm64", required=True, type=Path)
    parser.add_argument("--patcher-cli", type=Path, default=None)
    parser.add_argument("--notes", default="")
    parser.add_argument("--published-at", default=None)
    parser.add_argument("--schema", type=Path, default=None)
    parser.add_argument("--out", required=True, type=Path)
    args = parser.parse_args()

    manifest = build_manifest(args)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    print(f"Wrote {args.out} ({manifest['channel']} {manifest['tag']} versionCode={manifest['app']['version_code']})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
