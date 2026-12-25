#!/usr/bin/env python3
"""Verify ELF64 AArch64, 16 KB PT_LOAD alignment, DT_NEEDED whitelist, and JNI exports for libsenbei_jni.so."""

from __future__ import annotations

import argparse
import re
import subprocess
import sys
from pathlib import Path

ALLOWED_DT_NEEDED = {
    "libc.so",
    "libdl.so",
    "libm.so",
    "liblog.so",
}

REQUIRED_EXPORTS = {
    "Java_dev_imaterial_cornelia_eris_unpack_SenbeiNative_nativeIsProtectedLibrary",
    "Java_dev_imaterial_cornelia_eris_unpack_SenbeiNative_nativeUnpackLibrary",
}

MIN_PAGE_ALIGN = 16384  # 16 KB (0x4000)


def run_readelf(readelf: str, args: list[str], so_path: Path) -> str:
    res = subprocess.run(
        [readelf, *args, str(so_path)],
        check=True,
        capture_output=True,
        text=True,
    )
    return res.stdout


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("so_path", type=Path, help="Path to libsenbei_jni.so")
    parser.add_argument("--readelf", default="llvm-readelf", help="Path to llvm-readelf / readelf")
    args = parser.parse_args()

    if not args.so_path.is_file():
        print(f"[FAIL] Missing shared library: {args.so_path}", file=sys.stderr)
        return 1

    errors: list[str] = []

    header = run_readelf(args.readelf, ["-h"], args.so_path)
    if "Machine:" not in header or "AArch64" not in header:
        errors.append("Unexpected ELF machine (expected AArch64)")

    phdrs = run_readelf(args.readelf, ["-l", "-W"], args.so_path)
    load_count = 0
    for line in phdrs.splitlines():
        stripped = line.strip()
        if not stripped.startswith("LOAD"):
            continue
        load_count += 1
        align_str = stripped.split()[-1]
        try:
            align = int(align_str, 16) if align_str.startswith("0x") else int(align_str)
        except ValueError:
            errors.append(f"Could not parse PT_LOAD alignment from: {stripped}")
            continue
        if align < MIN_PAGE_ALIGN:
            errors.append(f"PT_LOAD #{load_count} has p_align=0x{align:x} (< 0x{MIN_PAGE_ALIGN:x})")
    if load_count == 0:
        errors.append("No PT_LOAD program headers found")

    dyn = run_readelf(args.readelf, ["-d", "-W"], args.so_path)
    needed = re.findall(r"Shared library:\s*\[([^\]]+)\]", dyn)
    unexpected = sorted(set(needed) - ALLOWED_DT_NEEDED)
    if unexpected:
        errors.append(f"Disallowed DT_NEEDED libraries: {unexpected}")

    dynsyms = run_readelf(args.readelf, ["--dyn-syms", "-W"], args.so_path)
    exported: set[str] = set()
    for line in dynsyms.splitlines():
        parts = line.split()
        if len(parts) < 8:
            continue
        bind, vis, ndx, name = parts[4], parts[5], parts[6], parts[7]
        if ndx == "UND" or vis != "DEFAULT" or bind not in {"GLOBAL", "WEAK"}:
            continue
        sym_name = name.split("@", 1)[0]
        if sym_name:
            exported.add(sym_name)

    missing = sorted(REQUIRED_EXPORTS - exported)
    if missing:
        errors.append(f"Missing required JNI exports: {missing}")

    if errors:
        print(f"[FAIL] {args.so_path}:", file=sys.stderr)
        for err in errors:
            print(f"  - {err}", file=sys.stderr)
        return 1

    print(
        f"[PASS] {args.so_path}: {load_count} PT_LOAD >= 16 KB, "
        f"DT_NEEDED={sorted(needed)}, required JNI exports verified."
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
