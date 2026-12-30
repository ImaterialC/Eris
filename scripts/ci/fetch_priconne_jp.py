"""Acquire Priconne JP and pass only independently verified APKs to the patcher."""

import argparse
import hashlib
import json
import re
import shutil
import subprocess
import tempfile
import urllib.request
import zipfile
from pathlib import Path
from urllib.parse import urlsplit

PACKAGE = "jp.co.cygames.princessconnectredive"
CYGAMES = "69d286e7a8ca9d137707002e3d9e5a3ba192080ea1ff2e436371ba1519b6f764"
LIMIT = 2_000_000_000
VERSION = re.compile(r"[0-9]+(?:[.][0-9]+){1,3}")
API = f"https://tapi.pureapk.com/v3/get_app_his_version?package_name={PACKAGE}&hl=en"
AGENT = "Dalvik/2.1.0 (Linux; U; Android 15; Pixel 4a (5G) Build/BP1A.250505.005); APKPure/3.20.53 (Aegon)"
HEADERS = {
    "User-Agent": AGENT,
    "Ual-Access-Businessid": "projecta",
    "Ual-Access-ProjectA": '{"device_info":{"abis":["arm64-v8a"],"language":"en-US","os_ver":"35"}}',
}


def sha256(path):
    with path.open("rb") as fp:
        return hashlib.file_digest(fp, "sha256").hexdigest()


def select_asset(payload):
    if str(payload.get("retcode", 0)) != "0":
        raise ValueError("APKPure request rejected")
    candidates = []
    for row in payload["version_list"]:
        if not isinstance(row, dict) or row.get("package_name", PACKAGE) != PACKAGE:
            continue
        try:
            asset = row["asset"]
            version, code, size = row["version_name"], str(row["version_code"]), str(asset["size"])
            if not (VERSION.fullmatch(version) and re.fullmatch("[0-9]{1,19}", code)
                    and re.fullmatch("[0-9]{1,10}", size)):
                continue
            url = urlsplit(asset["url"])
            if (asset["type"] in ("APK", "XAPK") and url.scheme == "https"
                    and url.netloc.lower() in ("data.winudf.com", "data.winudf.com:443")
                    and not url.fragment and 0 < int(code) < 2**63 and 0 < int(size) <= LIMIT):
                candidates.append(dict(version=version, code=int(code), size=int(size), url=asset["url"]))
        except (KeyError, TypeError, AttributeError, ValueError):
            continue
    if not candidates:
        raise ValueError("No valid Priconne JP download")
    return max(candidates, key=lambda item: item["code"])


class HttpsRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        if urlsplit(newurl).scheme != "https":
            raise ValueError("Refusing insecure redirect")
        return super().redirect_request(req, fp, code, msg, headers, newurl)


def validate_signer(output, pin):
    # The Google Source Stamp Signer is a separate identity.
    certs = re.findall(r"^Signer #\d+ certificate SHA-256 digest: ([a-fA-F0-9]{64})$", output, re.M)
    if (len(certs) != 1 or certs[0].lower() != pin
            or not re.search(r"^Verified using v[23] scheme .*: true$", output, re.M)):
        raise ValueError("Expected a single pinned v2/v3 APK signer")


def inspect_apk(path, code, version, signer):
    result = subprocess.check_output(
        ["apksigner", "verify", "--verbose", "--print-certs", "--min-sdk-version", "24", path], text=True)
    validate_signer(result, signer)
    badging = subprocess.check_output(["aapt2", "dump", "badging", path], text=True).splitlines()[0]
    attrs = dict(re.findall(r"(\w+)='([^']*)'", badging))
    split = attrs.get("split", "")
    if (not badging.startswith("package: ") or attrs.get("name") != PACKAGE
            or attrs.get("versionCode") != str(code) or attrs.get("versionCodeMajor", "0") != "0"
            or (not split and attrs.get("versionName") != version)):
        raise ValueError("Unexpected package or version on a game split")
    with zipfile.ZipFile(path) as apk:
        names = apk.namelist()
        dex = "classes.dex" in names
        arm = any(n.startswith("lib/arm64-v8a/") and n.endswith(".so") for n in names)
        if dex != (not split) or (split and arm != (split == "config.arm64_v8a")):
            raise ValueError("Invalid base or ABI split")
    return split, arm


def verify_archive(archive, directory, code, version, signer=CYGAMES, patched=False):
    if not 0 < archive.stat().st_size <= LIMIT:
        raise ValueError("Invalid game size")
    with zipfile.ZipFile(archive) as outer:
        entries = [e for e in outer.infolist() if e.filename.lower().endswith(".apk")]
        if "AndroidManifest.xml" in outer.namelist() and not patched:
            paths = [archive]
        else:
            if (not 1 <= len(entries) <= 16 or len({e.filename for e in entries}) != len(entries)
                    or sum(e.file_size for e in entries) > LIMIT or (patched and len(outer.infolist()) != len(entries))):
                raise ValueError("Malformed or oversized XAPK")
            paths = []
            for i, entry in enumerate(entries):
                path = directory / f"input{i}.apk"
                with outer.open(entry) as src, path.open("xb") as dest:
                    shutil.copyfileobj(src, dest, 262144)
                paths.append(path)
    splits = {}
    for path in paths:
        split, arm = inspect_apk(path, code, version, signer)
        if split in splits:
            raise ValueError("Duplicate split")
        splits[split] = arm
        if patched:
            subprocess.run(["zipalign", "-c", "-P", "16", "4", path], check=True)
    merged = len(splits) == 1 and splits.get("")
    split_pair = splits.get("") is False and splits.get("config.arm64_v8a")
    if not (merged or split_pair):
        raise ValueError("Missing base or matching arm64-v8a libraries")
    return paths


def unchanged(previous, code, runtime, bridge):
    if not previous:
        return False
    if code < previous["game_version_code"]:
        raise ValueError("Refusing game downgrade")
    return (code, runtime, bridge) == (
        previous["game_version_code"], previous["runtime_sha256"], previous["bridge_dex_sha256"])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--previous", type=Path)
    parser.add_argument("--runtime", type=Path, required=True)
    parser.add_argument("--bridge", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--github-output", type=Path, required=True)
    args = parser.parse_args()
    http = urllib.request.build_opener(HttpsRedirect())
    with http.open(urllib.request.Request(API, headers=HEADERS), timeout=60) as response:
        data = response.read(4_194_305)
        if len(data) > 4_194_304:
            raise ValueError("Oversized APKPure response")
        asset = select_asset(json.loads(data))
    previous = json.loads(args.previous.read_text()) if args.previous else None
    skip = unchanged(previous, asset["code"], sha256(args.runtime), sha256(args.bridge))
    print(f"Priconne JP {asset['version']} ({asset['code']}), unchanged={skip}")
    if not skip:
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            archive = directory / "stock.apk"
            request = urllib.request.Request(asset["url"], headers={"User-Agent": AGENT})
            with http.open(request, timeout=120) as response, archive.open("xb") as dest:
                remaining = asset["size"]
                while block := response.read(262144):
                    remaining -= len(block)
                    if remaining < 0:
                        raise ValueError("Oversized stock download")
                    dest.write(block)
                if remaining:
                    raise ValueError("Incomplete stock download")
            paths = verify_archive(archive, directory, asset["code"], asset["version"])
            # Canonical paths and contents prevent discrepancies between ZIP readers.
            with zipfile.ZipFile(args.output, "x") as verified:
                for path in paths:
                    verified.write(path, path.name)
    with args.github_output.open("a", encoding="utf-8") as out:
        print(f"skip={str(skip).lower()}\ncode={asset['code']}\nversion={asset['version']}", file=out)


if __name__ == "__main__":
    main()
