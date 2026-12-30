"""Compile the portable, bounded subset of XUnity regex rules used by the UI."""
from __future__ import annotations

import json
import re
from pathlib import Path

from eris_compiler.xunity_parser import ParsedCorpus

# Flat captures only. No recursive groups, lookaround, alternation or pattern backrefs.
_CAPTURE = re.compile(r"\((\\d|\\w|\\s|\.|\[(?:\\d|0-9|[.,% +/:\-])+\])([+*]?)(\??)\)")
_OPTIONAL = re.compile(r"\(([A-Za-z])\)\?")
_CHOICE = re.compile(r"\(\?:([\w ～~]{1,32}(?:\|[\w ～~]{1,32}){1,7})\)")
_REF = re.compile(r"\$(?:\{([0-9]+)\}|([0-9]+)|(&))")


def compile_rule(pattern: str, replacement: str, splitter: bool) -> dict | None:
    if len(pattern.encode()) > 1024 or not replacement.strip() or len(replacement.encode()) > 2048:
        return None
    if re.search(r"\\(?:[1-9]|g<)", replacement):
        return None
    pattern = pattern.replace(r"\\n", r"\n")
    try:
        compiled = re.compile(pattern)
    except re.error:
        return None
    if compiled.groups > 16 or compiled.search(""):
        return None
    start = pattern.startswith("^")
    end = pattern.endswith("$") and not pattern.endswith(r"\$")
    body = pattern[int(start):len(pattern) - int(end)]
    literals = [""]
    captures = []
    i = 0
    while i < len(body):
        optional = _OPTIONAL.match(body, i)
        if optional:
            captures.append([":" + optional[1], "?", False])
            literals.append("")
            i = optional.end()
            continue
        match = _CAPTURE.match(body, i)
        if match:
            kind, repeat, lazy = match.groups()
            if lazy and not repeat:
                return None
            if kind.startswith("["):
                kind = kind[1:-1].replace("0-9", "0123456789").replace(r"\d", "0123456789")
                if kind in (".", ""):
                    return None
                kind = ":" + kind
            captures.append([kind, repeat, bool(lazy)])
            literals.append("")
            i = match.end()
            continue
        c = body[i]
        if c == "\\" and i + 1 < len(body):
            i += 1
            c = body[i]
            if c.isalnum() and c not in "nrt":
                return None
            c = {"n": "\n", "r": "\r", "t": "\t"}.get(c, c)
        elif c in "^$.*+?{[()|":
            return None
        literals[-1] += c
        i += 1
    gram = max(literals, key=len)[:2]
    if len(captures) != compiled.groups:
        return None
    if len(gram) != 2 and not (
        start and end and len(gram) == 1 and literals[0] == gram and "\u4e00" <= gram <= "\u9fff"
        and captures and captures[0][0] in (r"\d", ":0123456789", ":0123456789,.")
        and captures[0][1] == "+"
    ):
        return None
    if "$" in _REF.sub("", replacement):
        return None
    if any(int(m[1] or m[2] or 0) > len(captures) for m in _REF.finditer(replacement)):
        return None
    return dict(pattern=pattern, replacement=replacement, is_splitter=splitter, prefilter=gram,
                start=start, end=end, literals=literals, captures=captures)


def compile_rules(pattern: str, replacement: str, splitter: bool) -> list[dict]:
    """Keep source priority and emit only independently valid flat rules."""
    if len(pattern.encode()) > 1024:
        return []
    variants = [""]
    cursor = 0
    if pattern.startswith("^") and pattern.endswith("$"):
        # Event periods use both separators on device. Limit aliases to date captures.
        pattern = pattern.replace("([0-9/: ]+)～([0-9/: ]+)", "([0-9/: ]+)(?:～|~)([0-9/: ]+)")
        for choice in _CHOICE.finditer(pattern):
            if pattern[choice.start()-1] == "\\" or pattern[choice.end()] in "*+?{":
                return []
            options = choice[1].split("|")
            if len(variants) * len(options) > 8:
                return []
            variants = [v + pattern[cursor:choice.start()] + opt for v in variants for opt in options]
            cursor = choice.end()
    rows = []
    for variant in variants:
        row = compile_rule(variant + pattern[cursor:], replacement, splitter)
        if row is None:
            return []
        rows.append(row)
    return rows


def build_dynamic(en: Path, core: Path, corpus: ParsedCorpus) -> dict[str, int]:
    rules = [row for rule in corpus.regex_rules
             for row in compile_rules(rule.pattern_str, rule.replacement, rule.is_splitter)]
    if len(rules) > 8192:
        raise ValueError("Expanded UI rules exceed the runtime limit")
    aliases: dict[str, list[str]] = {}
    path = en / "Other/unit_names.txt"
    if path.is_file():
        for line in path.read_text(encoding="utf-8-sig").splitlines():
            jp, sep, names = line.partition("=")
            jp = jp.strip()
            if not sep or not jp or jp.startswith(("#", "//", ";")):
                continue
            for name in names.split(";"):
                name = name.strip()
                if name and name not in aliases.setdefault(jp, []):
                    aliases[jp].append(name)
    for key, payload in (("ui_regex", rules), ("unit_aliases", aliases)):
        (core / f"{key}.json").write_bytes(json.dumps(payload, ensure_ascii=False, separators=(",", ":")).encode())
    return dict(ui_regex=len(rules), unit_aliases=len(aliases))
