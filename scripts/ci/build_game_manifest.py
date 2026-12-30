"""Verify Track B contents and generate the rolling game release manifest."""

import argparse
import hashlib
import json
import re
import tempfile
import zipfile
from pathlib import Path

from fetch_priconne_jp import CYGAMES, LIMIT, PACKAGE, VERSION, sha256, verify_archive
from prune_rolling_assets import stale_assets

SHA = re.compile("[0-9a-f]{64}")
STAMPED = re.compile(r"eris-priconne-jp-[0-9]+(?:[.][0-9]+){1,3}-r[1-9][0-9]*[.]xapk")


def validate(manifest, pin):
    xapk = manifest["xapk"]
    version, revision = manifest["game_version_name"], manifest["build_revision"]
    numbers = (revision, manifest["game_version_code"], xapk["size_bytes"])
    if (type(manifest["schema_version"]) is not int or manifest["schema_version"] != 1
            or manifest["package_name"] != PACKAGE or manifest["storage_mode"] != "android_media"
            or not VERSION.fullmatch(version) or not VERSION.fullmatch(manifest["runtime_version"])
            or not all(type(n) is int and 0 < n < 2**63 for n in numbers)
            or xapk["size_bytes"] > LIMIT or xapk["asset"] != f"eris-priconne-jp-{version}-r{revision}.xapk"
            or not all(SHA.fullmatch(h) for h in (pin, xapk["sha256"], manifest["runtime_sha256"],
                                                  manifest["bridge_dex_sha256"]))
            or pin == CYGAMES or manifest["signer_sha256"] != pin):
        raise ValueError("Invalid game release or dedicated signing certificate changed")
    return manifest


def build(code, version, runtime_version, runtime, bridge, signer, archive, previous):
    if previous is not None:
        validate(previous, signer)
        if code < previous["game_version_code"]:
            raise ValueError("Refusing game downgrade")
    revision = previous["build_revision"] + 1 if previous is not None else 1
    return validate({
        "schema_version": 1,
        "package_name": PACKAGE,
        "game_version_name": version,
        "game_version_code": code,
        "build_revision": revision,
        "runtime_version": runtime_version,
        "runtime_sha256": sha256(runtime),
        "bridge_dex_sha256": sha256(bridge),
        "signer_sha256": signer,
        "storage_mode": "android_media",
        "xapk": {
            "asset": f"eris-priconne-jp-{version}-r{revision}.xapk",
            "size_bytes": archive.stat().st_size,
            "sha256": sha256(archive),
        },
    }, signer)


def check_payload(paths, manifest):
    runtimes, bridges = [], []
    for path in paths:
        with zipfile.ZipFile(path) as apk:
            for entry in apk.infolist():
                if entry.filename == "lib/arm64-v8a/liberis.so":
                    with apk.open(entry) as stream:
                        runtimes.append(hashlib.file_digest(stream, "sha256").hexdigest())
                if re.fullmatch(r"classes[0-9]+[.]dex", entry.filename) and entry.file_size <= 262144:
                    bridges.append(hashlib.sha256(apk.read(entry)).hexdigest())
    if runtimes != [manifest["runtime_sha256"]] or manifest["bridge_dex_sha256"] not in bridges:
        raise ValueError("Patched game lacks the current runtime or bridge")


def stale_game_assets(attached, current, previous):
    return stale_assets([name for name in attached if STAMPED.fullmatch(name)],
                        "eris-game.json", {current["xapk"]["asset"]},
                        {previous["xapk"]["asset"]} if previous else set())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--signer", required=True)
    parser.add_argument("--previous", type=Path)
    cmd = parser.add_subparsers(dest="command", required=True)
    cmd.add_parser("check-key")
    prune = cmd.add_parser("list-stale")
    prune.add_argument("--attached", type=Path, required=True)
    create = cmd.add_parser("build")
    create.add_argument("--code", type=int, required=True)
    create.add_argument("--version", required=True)
    create.add_argument("--runtime-version", required=True)
    for name in ("runtime", "bridge", "archive"):
        create.add_argument("--" + name, type=Path, required=True)
    args = parser.parse_args()
    if not SHA.fullmatch(args.signer) or args.signer == CYGAMES:
        raise ValueError("Invalid Track B signer")
    previous = validate(json.loads(args.previous.read_text()), args.signer) if args.previous else None
    if args.command == "check-key":
        return
    output = Path("eris-game.json")
    if args.command == "list-stale":
        current = validate(json.loads(output.read_text()), args.signer)
        attached = json.loads(args.attached.read_text())
        for asset in stale_game_assets(attached, current, previous):
            print(asset)
        return
    manifest = build(args.code, args.version, args.runtime_version, args.runtime, args.bridge,
                     args.signer, args.archive, previous)
    with tempfile.TemporaryDirectory() as tmp:
        paths = verify_archive(args.archive, Path(tmp), args.code, args.version, args.signer, patched=True)
        check_payload(paths, manifest)
    args.archive.rename(manifest["xapk"]["asset"])
    output.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
