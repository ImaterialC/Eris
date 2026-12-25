from __future__ import annotations

import struct
from dataclasses import dataclass
from pathlib import Path


_UNITYFS_MAGIC = b"UnityFS\x00"


@dataclass(frozen=True)
class UnityFsHeader:
    valid: bool = False
    format_version: int = 0
    player_version: str = ""
    unity_version: str = ""
    major_version: int = -1


def parse_unity_major_version(version_str: str) -> int:
    if not version_str:
        return -1
    digits: list[str] = []
    for ch in version_str:
        if ch.isdigit():
            digits.append(ch)
            if len(digits) > 6:
                return -1
        else:
            break
    return int("".join(digits)) if digits else -1


def parse_unityfs_header_bytes(data: bytes) -> UnityFsHeader:
    """Mirror of runtime/src/core/text_utils.cpp::ParseUnityFsHeaderBytes."""
    if not data or len(data) < 16:
        return UnityFsHeader()
    if data[:8] != _UNITYFS_MAGIC:
        return UnityFsHeader()

    format_version = struct.unpack(">I", data[8:12])[0]
    pos = 12

    p_end = data.find(b"\x00", pos)
    if p_end == -1:
        return UnityFsHeader()
    player_version = data[pos:p_end].decode("ascii", errors="replace")
    pos = p_end + 1

    u_end = data.find(b"\x00", pos)
    if u_end == -1:
        return UnityFsHeader()
    unity_version = data[pos:u_end].decode("ascii", errors="replace")
    major_version = parse_unity_major_version(unity_version)

    return UnityFsHeader(
        valid=True,
        format_version=format_version,
        player_version=player_version,
        unity_version=unity_version,
        major_version=major_version,
    )


def inspect_unityfs_file(path: Path) -> UnityFsHeader:
    try:
        with path.open("rb") as fp:
            header = fp.read(256)
    except OSError:
        return UnityFsHeader()
    return parse_unityfs_header_bytes(header)


def is_font_bundle_compatible(hdr: UnityFsHeader, target_major: int = 6000) -> bool:
    """Strictly require a valid UnityFS header matching the target Unity major version."""
    return hdr.valid and hdr.major_version == target_major
