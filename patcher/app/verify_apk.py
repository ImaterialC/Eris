"""Inspect the actual APK payloads after packaging and shrinking. Run from repository root."""

import argparse
from pathlib import Path
import re
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
from zipfile import ZIP_STORED, ZipFile


JNI = "lib/arm64-v8a/libsenbei_jni.so"
RUNTIME = "assets/runtime/arm64-v8a/liberis.so"
BRIDGE = "dev/imaterial/cornelia/eris/bridge/eris-bridge.dex"
SIGNER_SHA_RE = re.compile(r"Signer #1 certificate SHA-256 digest:\s*([0-9a-fA-F]{64})")
PLATFORM_XML_CLASS = re.compile(
    r"(?:android\.content\.res\.XmlResourceParser|android\.util\.AttributeSet|"
    r"(?:org\.xmlpull\.v1|org\.xml\.sax|org\.w3c\.dom|javax\.xml\.parsers)\.\S+)"
)


def verify_r8_mapping(mapping: Path) -> None:
    # Only class headers identify program classes. Framework references in
    # method signatures are expected, and DEX names may already be obfuscated.
    found_class = False
    with mapping.open(encoding="utf-8") as lines:
        for line in lines:
            if line.startswith("#") or line[0].isspace() or not line.rstrip().endswith(":"):
                continue
            original, arrow, _ = line.partition(" -> ")
            if not arrow:
                continue
            found_class = True
            if PLATFORM_XML_CLASS.fullmatch(original):
                raise ValueError(f"R8 processed platform XML class {original} as app code in {mapping}")
    if not found_class:
        raise ValueError(f"No R8 class mappings found in {mapping}")


def verify_signature(apk: Path, apksigner: str) -> str:
    proc = subprocess.run(
        [apksigner, "verify", "--verbose", "--print-certs", "--min-sdk-version", "24", str(apk)],
        capture_output=True,
        text=True,
        check=False,
    )
    if proc.returncode != 0:
        raise ValueError(f"apksigner verify failed for {apk}:\n{proc.stdout}\n{proc.stderr}")
    match = SIGNER_SHA_RE.search(proc.stdout)
    if not match:
        raise ValueError(f"Could not extract Signer #1 SHA-256 digest from apksigner output:\n{proc.stdout}")
    return match.group(1).lower()


def verify(apk: Path, include_senbei: bool) -> None:
    with ZipFile(apk) as archive, TemporaryDirectory() as tmp:
        names = archive.namelist()
        if names.count(BRIDGE) != 1 or names.count(RUNTIME) != 1:
            raise ValueError("Expected exactly one bridge DEX and runtime")
        dex = archive.read(BRIDGE)
        if not dex.startswith(b"dex\n") or b"Ldev/imaterial/cornelia/eris/bridge/ErisDocumentsProvider;" not in dex:
            raise ValueError("Invalid or outdated bridge DEX")
        runtime = archive.extract(RUNTIME, tmp)
        subprocess.run([sys.executable, "runtime/scripts/verify_elf_16kb.py",
                        "--abi", "arm64-v8a", "--readelf", "readelf", runtime], check=True)
        libraries = [name for name in names if name.split("/")[-1] == "libsenbei_jni.so"]
        if libraries != ([JNI] if include_senbei else []):
            raise ValueError(f"Unexpected Senbei payload {libraries}")
        if include_senbei:
            info = archive.getinfo(JNI)
            # Local extra fields include padding omitted from the central directory.
            with apk.open("rb") as stream:
                stream.seek(info.header_offset + 26)
                name_len, extra_len = struct.unpack("<HH", stream.read(4))
                offset = stream.tell() + name_len + extra_len
            if info.compress_type != ZIP_STORED or offset % 16384:
                raise ValueError("Senbei must be stored and 16 KB aligned")
            subprocess.run([sys.executable, "patcher/senbei-bridge/scripts/verify_senbei_elf.py",
                            "--readelf", "readelf", archive.extract(JNI, tmp)], check=True)
    print(f"Verified {apk} (Senbei included = {include_senbei})")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--senbei", required=True, choices=["true", "false"])
    parser.add_argument("--verify-signature", action="store_true")
    parser.add_argument("--apksigner", default="apksigner")
    parser.add_argument("--write-signer-sha", type=Path, default=None)
    parser.add_argument("--r8-mapping", type=Path)
    parser.add_argument("apk", type=Path)
    args = parser.parse_args()
    if args.r8_mapping is not None:
        verify_r8_mapping(args.r8_mapping)
    verify(args.apk, args.senbei == "true")
    if args.verify_signature:
        digest = verify_signature(args.apk, args.apksigner)
        print(f"Verified APK signature SHA-256: {digest}")
        if args.write_signer_sha is not None:
            args.write_signer_sha.parent.mkdir(parents=True, exist_ok=True)
            args.write_signer_sha.write_text(digest + "\n", encoding="utf-8")
