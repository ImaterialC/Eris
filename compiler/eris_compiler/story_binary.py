from __future__ import annotations

import base64
import struct
from pathlib import Path
from typing import Any, Optional

from eris_compiler.guards import (
    normalize_playername,
    normalize_story_newlines,
    unescape_story_quotes,
)


def story_relative_path(story_id_str: str) -> str:
    """Return canonical POSIX path relative to translations/stories/."""
    s = str(story_id_str).strip()
    if len(s) >= 5:
        return f"{s[:2]}/{s[:4]}/storytimeline_{s}.json"
    if len(s) >= 3:
        return f"{s[:2]}/storytimeline_{s}.json"
    return f"storytimeline_{s}.json"


def parse_story_commands(raw_bytes: bytes) -> list[tuple[int, list[str]]]:
    """Decode Priconne binary story bytecode (TITLE/PRINT/CHOICE/TOUCH)."""
    commands: list[tuple[int, list[str]]] = []
    pos = 0
    total = len(raw_bytes)
    while pos + 2 <= total:
        cmd_id = struct.unpack(">h", raw_bytes[pos : pos + 2])[0]
        pos += 2
        args: list[str] = []
        while pos + 4 <= total:
            arg_len = struct.unpack(">i", raw_bytes[pos : pos + 4])[0]
            pos += 4
            if arg_len == 0:
                break
            if arg_len < 0 or pos + arg_len > total:
                return commands
            buf = bytearray(raw_bytes[pos : pos + arg_len])
            pos += arg_len
            for k in range(0, len(buf), 3):
                buf[k] = 255 - buf[k]
            try:
                args.append(base64.b64decode(buf).decode("utf-8"))
            except Exception:
                args.append(bytes(buf).decode("utf-8", errors="ignore"))
        commands.append((cmd_id, args))
    return commands


def decode_story_blocks(raw_bytes: bytes, story_id: int) -> Optional[dict[str, Any]]:
    """Decode binary story script directly into Eris trans_name/trans_text schema."""
    commands = parse_story_commands(raw_bytes)
    if not commands:
        return None

    title = ""
    blocks: list[dict[str, Any]] = []
    in_page = False
    cur_speaker = ""
    cur_text = ""
    cur_choices: list[str] = []

    def flush_page() -> None:
        nonlocal in_page, cur_speaker, cur_text, cur_choices
        clean_name = unescape_story_quotes(normalize_playername(cur_speaker.strip()))
        clean_text = unescape_story_quotes(normalize_story_newlines(normalize_playername(cur_text)))
        clean_choices = [
            unescape_story_quotes(normalize_story_newlines(normalize_playername(c))).strip()
            for c in cur_choices
            if c is not None
        ]
        if clean_name or clean_text or clean_choices:
            entry: dict[str, Any] = {
                "name": "",
                "text": "",
                "trans_name": clean_name,
                "trans_text": clean_text,
            }
            if clean_choices:
                entry["choice_data_list"] = clean_choices
            blocks.append(entry)
        cur_speaker = ""
        cur_text = ""
        cur_choices = []
        in_page = False

    for cmd_id, args in commands:
        if cmd_id in (0, 40) and args:  # TITLE / TITLE_TELOP
            if not title and args[0].strip():
                title = unescape_story_quotes(normalize_story_newlines(normalize_playername(args[0].strip())))
        elif cmd_id == 6 and len(args) >= 2:  # PRINT
            speaker = args[0]
            text = args[1]
            if in_page and cur_speaker == speaker:
                if text:
                    if not cur_text:
                        cur_text = text
                    elif text.startswith(cur_text):
                        cur_text = text
                    elif not cur_text.startswith(text):
                        cur_text += "\n" + text
            else:
                if in_page:
                    flush_page()
                cur_speaker = speaker
                cur_text = text
                cur_choices = []
                in_page = True
        elif cmd_id == 11 and args:  # CHOICE
            if in_page:
                cur_choices.append(args[0])
            elif blocks:
                ch = unescape_story_quotes(normalize_story_newlines(normalize_playername(args[0]))).strip()
                blocks[-1].setdefault("choice_data_list", []).append(ch)
        elif cmd_id in (7, 10, 104):  # TAG / TOUCH / TOUCH_TO_START
            if in_page:
                flush_page()

    if in_page:
        flush_page()

    if not blocks:
        return None

    payload: dict[str, Any] = {"story_id": int(story_id)}
    if title:
        payload["title"] = title
    payload["text_block_list"] = blocks
    return payload


def _read_text_asset_bytes(obj_data: Any) -> bytes:
    for attr in ("script", "m_Script"):
        if not hasattr(obj_data, attr):
            continue
        raw = getattr(obj_data, attr)
        if raw is None:
            continue
        if isinstance(raw, (bytes, bytearray, memoryview)):
            return bytes(raw)
        if isinstance(raw, str):
            return raw.encode("utf-8", errors="surrogateescape")
    return b""


def extract_story_from_unity3d(bundle_path: Path, story_id: int) -> Optional[dict[str, Any]]:
    import UnityPy

    UnityPy.config.FALLBACK_UNITY_VERSION = "6000.0.0f1"
    env = UnityPy.load(str(bundle_path))
    has_script = False
    for obj in env.objects:
        if obj.type.name != "TextAsset":
            continue
        data = obj.read()
        raw_bytes = _read_text_asset_bytes(data)
        if not raw_bytes:
            continue
        if not parse_story_commands(raw_bytes):
            continue
        has_script = True
        decoded = decode_story_blocks(raw_bytes, story_id)
        if decoded:
            return decoded
    if not has_script:
        raise ValueError("missing or unreadable story script")
    return None
