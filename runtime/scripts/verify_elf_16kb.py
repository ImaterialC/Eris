#!/usr/bin/env python3
"""Verify ELF64 ABI, 16 KB PT_LOAD alignment, DT_NEEDED, and symbol exports for liberis.so."""

from __future__ import annotations

import argparse
import re
import subprocess
import sys
from pathlib import Path

EXPECTED_MACHINE = {
    "arm64-v8a": "AArch64",
    "x86_64": "Advanced Micro Devices X86-64",
}

ALLOWED_DT_NEEDED = {
    "liblog.so",
    "libdl.so",
    "libz.so",
    "libm.so",
    "libc.so",
}

REQUIRED_EXPORTS = {
    "JNI_OnLoad",
    "eris_configure_paths",
    "eris_get_version",
    "eris_get_status_json",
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
    parser.add_argument("so_path", type=Path, help="Path to liberis.so")
    parser.add_argument("--abi", required=True, choices=sorted(EXPECTED_MACHINE.keys()))
    parser.add_argument("--readelf", default="llvm-readelf", help="Path to llvm-readelf / readelf")
    args = parser.parse_args()

    if not args.so_path.is_file():
        print(f"[FAIL] Missing shared library: {args.so_path}", file=sys.stderr)
        return 1

    errors: list[str] = []

    # 1. Machine type check
    header = run_readelf(args.readelf, ["-h"], args.so_path)
    expected_machine = EXPECTED_MACHINE[args.abi]
    if f"Machine:" not in header or expected_machine not in header:
        errors.append(f"Unexpected ELF machine for {args.abi} (expected '{expected_machine}')")

    # 2. 16 KB PT_LOAD alignment check
    phdrs = run_readelf(args.readelf, ["-l", "-W"], args.so_path)
    load_count = 0
    for line in phdrs.splitlines():
        stripped = line.strip()
        if not stripped.startswith("LOAD"):
            continue
        load_count += 1
        parts = stripped.split()
        align_str = parts[-1]
        try:
            align = int(align_str, 16) if align_str.startswith("0x") else int(align_str)
        except ValueError:
            errors.append(f"Could not parse PT_LOAD alignment from: {stripped}")
            continue
        if align < MIN_PAGE_ALIGN:
            errors.append(f"PT_LOAD #{load_count} has p_align=0x{align:x} (< 0x{MIN_PAGE_ALIGN:x})")
    if load_count == 0:
        errors.append("No PT_LOAD program headers found")

    # 3. DT_NEEDED whitelist (reject libc++_shared.so or unexpected libs)
    dyn = run_readelf(args.readelf, ["-d", "-W"], args.so_path)
    needed = re.findall(r"Shared library:\s*\[([^\]]+)\]", dyn)
    unexpected = sorted(set(needed) - ALLOWED_DT_NEEDED)
    if unexpected:
        errors.append(f"Disallowed DT_NEEDED libraries: {unexpected}")

    # 4. Exported dynamic symbols whitelist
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
    extra = sorted(exported - REQUIRED_EXPORTS)
    if missing:
        errors.append(f"Missing required exports: {missing}")
    if extra:
        errors.append(f"Unexpected leaked exports: {extra}")

    if errors:
        print(f"[FAIL] {args.so_path} ({args.abi}):", file=sys.stderr)
        for err in errors:
            print(f"  - {err}", file=sys.stderr)
        return 1

    print(
        f"[PASS] {args.so_path} ({args.abi}): "
        f"{load_count} PT_LOAD >= 16 KB, DT_NEEDED={sorted(needed)}, exports={sorted(exported)}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
