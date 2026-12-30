"""Compile the portable, bounded subset of XUnity regex rules used by the UI."""
from __future__ import annotations

import json
import re
from pathlib import Path

from eris_compiler.xunity_parser import ParsedCorpus

# Flat captures only. No recursive groups, lookaround, alternation or pattern backrefs.
_CAPTURE = re.compile(r"\((\\d|\\w|\\s|\.|\[(?:\\d|0-9|[.,% +\-])+\])([+*]?)(\??)\)")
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
    if len(gram) != 2 or len(captures) != compiled.groups:
        return None
    if "$" in _REF.sub("", replacement):
        return None
    if any(int(m[1] or m[2] or 0) > len(captures) for m in _REF.finditer(replacement)):
        return None
    return dict(pattern=pattern, replacement=replacement, is_splitter=splitter, prefilter=gram,
                start=start, end=end, literals=literals, captures=captures)


def build_dynamic(en: Path, core: Path, corpus: ParsedCorpus) -> dict[str, int]:
    rules = [row for rule in corpus.regex_rules
             if (row := compile_rule(rule.pattern_str, rule.replacement, rule.is_splitter))]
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
