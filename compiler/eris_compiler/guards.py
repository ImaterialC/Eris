from __future__ import annotations

import re
from typing import FrozenSet


# Japanese kana collation keys used by character sort index (never translate).
COLLATION_TEXT_IDS: FrozenSet[int] = frozenset({
    1264528800,  # CHARACTER_KANA_A
    1396196809,  # CHARACTER_KANA_N
    1494424835,  # CHARACTER_KANA_SO
    1422318528,  # CHARACTER_KANA_TA
    1626577707,  # CHARACTER_KANA_HO
    1857597950,  # CHARACTER_KANA_MA
})

KANA_ROW_HEADERS: FrozenSet[str] = frozenset({
    "あ行", "か行", "さ行", "た行", "な行",
    "は行", "ま行", "や行", "ら行", "わ行",
})

KANA_ROW_TEXT_IDS: FrozenSet[int] = frozenset({
    1589732171,  # あ行
    1273188934,  # か行
    1130139678,  # さ行
    1460614543,  # た行
    1476440918,  # な行
    1132106240,  # は行
    1377390082,  # ま行
    1911916170,  # や行
    1822824453,  # ら行
    1387847270,  # わ行
})

DYNAMIC_UI_PATH_SUBSTRINGS: tuple[str, ...] = (
    "ProgressBarTitle",
    "LabelPRogressPercent",
)

RE_UNEXPANDED_BACKREF = re.compile(r"\$[0-9{&+_]")
RE_CSHARP_PLACEHOLDER = re.compile(r"\{([0-9a-zA-Z_]+(?::[^}]*)?)\}")
RE_PRINTF_PLACEHOLDER = re.compile(r"%[-+0-9#.hlL]*[diuoxXfFeEgGcsp]")
RE_RUBY_AND_TAGS = re.compile(
    r"\[rub:[^\]]*\]|\[/rub\]|\[dot\]|\[/dot\]|\[-\]|\[/?[biusc]\]|\[[0-9A-Fa-f]{6}\]"
)


def contains_japanese(text: str) -> bool:
    for ch in text:
        cp = ord(ch)
        if (
            (0x3040 <= cp <= 0x309F)
            or (0x30A0 <= cp <= 0x30FF)
            or (0x4E00 <= cp <= 0x9FFF)
            or (0x3000 <= cp <= 0x303F)
        ):
            return True
    return False


def has_unexpanded_backreferences(text: str) -> bool:
    if "$" not in text:
        return False
    return bool(RE_UNEXPANDED_BACKREF.search(text))


def extract_placeholders(text: str) -> tuple[set[str], list[str]]:
    cs_keys = set(RE_CSHARP_PLACEHOLDER.findall(text))
    printf_specs = sorted(RE_PRINTF_PLACEHOLDER.findall(text))
    return cs_keys, printf_specs


def validate_placeholder_parity(src_text: str, dst_text: str) -> bool:
    src_cs, src_pf = extract_placeholders(src_text)
    dst_cs, dst_pf = extract_placeholders(dst_text)
    return src_cs == dst_cs and src_pf == dst_pf


def has_introduced_placeholders(src_text: str, dst_text: str) -> bool:
    """Return True if dst_text introduces any C# or printf placeholder absent from src_text."""
    src_cs, src_pf = extract_placeholders(src_text)
    dst_cs, dst_pf = extract_placeholders(dst_text)
    if dst_cs - src_cs:
        return True
    if not dst_pf:
        return False
    src_counts: dict[str, int] = {}
    for tok in src_pf:
        src_counts[tok] = src_counts.get(tok, 0) + 1
    dst_counts: dict[str, int] = {}
    for tok in dst_pf:
        dst_counts[tok] = dst_counts.get(tok, 0) + 1
    return any(cnt > src_counts.get(tok, 0) for tok, cnt in dst_counts.items())


def unescape_story_quotes(text: str) -> str:
    """Unescape literal `\"` artifacts in story scripts without collapsing `\\`."""
    if not text or '\\"' not in text:
        return text
    return text.replace('\\"', '"')


def is_short_or_kana_row(src_text: str) -> bool:
    s = src_text.strip()
    return len(s) <= 1 or s in KANA_ROW_HEADERS


def is_dynamic_ui_entry(hierarchy_path: str, src_text: str) -> bool:
    if any(tok in hierarchy_path for tok in DYNAMIC_UI_PATH_SUBSTRINGS):
        return True
    if "{0:F2}%" in src_text or src_text.startswith("Downloading") or src_text.startswith("Starting Game"):
        return True
    return False


def strip_ruby_and_tags(text: str) -> str:
    if "[" not in text:
        return text
    return RE_RUBY_AND_TAGS.sub("", text)


def normalize_newlines(text: str) -> str:
    if not text:
        return ""
    return text.replace("\\n", "\n").replace("\r\n", "\n").replace("\r", "\n")


def normalize_story_newlines(text: str) -> str:
    if not text:
        return ""
    s = normalize_newlines(text)
    s = re.sub(r"\n+", "\n", s)
    return s.strip("\n")


def normalize_playername(text: str) -> str:
    if "{playername}" not in text:
        return text
    return text.replace("{playername}", "{0}")
