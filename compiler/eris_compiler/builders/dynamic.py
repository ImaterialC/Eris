"""Compile the portable, bounded subset of XUnity regex rules used by the UI."""
from __future__ import annotations

import json
import re
from collections import Counter
from pathlib import Path

from eris_compiler.xunity_parser import ParsedCorpus

MAX_TEXT = 4096
MAX_CAPTURES = 32
MAX_RULES = 16384
MAX_FILE = 16 << 20

# Flat captures only. Expansion preserves capture numbers with empty () slots.
_ATOM = r"\\[dws]|\.|\[(?:\\.|[^\\\]])+\]"
_CAPTURE = re.compile(
    r"\((（|\\\[)?(" + _ATOM + r")([+*]|\{[0-9]{1,2}(?:,[0-9]{1,2})?\})?(\??)(）|\\\]|月|日|位|％)?\)"
)
_OPTIONAL = re.compile(r"\(([A-Za-z])\)\?")
_LITERAL = re.compile(r"\((\\\[-\\\]|、|×|\\n・?)?\)")
_CHOICE = re.compile(r"\(\?:([\w ～~]{1,32}(?:\|[\w ～~]{1,32}){1,7})\)")
_REF = re.compile(r"\$(?:\{([0-9]+)\}|([0-9]+)|(&))")


def _class_kind(body: str) -> str:
    if body in (r"\S\s", r"\s\S"):
        return "any"
    if body.startswith("^"):
        raise ValueError("negated_class")
    if re.fullmatch(r"(?:\\d|0-9|[.,% +/:\-])+", body) and "-" not in body.replace("0-9", "").strip("-"):
        return ":" + body.replace("0-9", "0123456789").replace(r"\d", "0123456789")
    ranges = []
    tokens = re.findall(r"\\.|[^\\]", body)

    def code(token: str) -> int:
        if len(token) == 2 and token[1].isalnum():
            raise ValueError("class_escape")
        point = ord(token[-1])
        if point > 0xffff or 0xd800 <= point <= 0xdfff:
            raise ValueError("non_bmp_class")
        return point

    i = 0
    while i < len(tokens):
        if tokens[i] == r"\d":
            lo, hi = 48, 57
        else:
            lo = hi = code(tokens[i])
            if i + 2 < len(tokens) and tokens[i + 1] == "-":
                i += 2
                hi = code(tokens[i])
                if hi < lo:
                    raise ValueError("reversed_range")
        if lo <= 0xdfff and hi >= 0xd800:
            raise ValueError("non_bmp_class")
        ranges.append(f"{lo:04x}{hi:04x}")
        i += 1
    if not 1 <= len(ranges) <= 32:
        raise ValueError("class_limit")
    return "u:" + "".join(ranges)


def _compile(pattern: str, replacement: str, splitter: bool) -> dict:
    if len(pattern.encode()) > MAX_TEXT or not replacement.strip() or len(replacement.encode()) > MAX_TEXT:
        raise ValueError("size_or_empty")
    if re.search(r"\\(?:[1-9]|g<)", replacement):
        raise ValueError("backreference")
    pattern = pattern.replace(r"\\n", r"\n")
    try:
        compiled = re.compile(pattern)
    except (re.error, OverflowError, RecursionError) as exc:
        raise ValueError("invalid_pattern") from exc
    if compiled.groups > MAX_CAPTURES:
        raise ValueError("capture_limit")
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
        fixed = _LITERAL.match(body, i)
        if match or fixed:
            if match:
                left, kind, repeat, lazy, right = match.groups("")
                if lazy and not repeat:
                    raise ValueError("quantifier")
                if kind.startswith("["):
                    kind = _class_kind(kind[1:-1])
                if kind in (".", "any") and not (start and end):
                    raise ValueError("unanchored_wildcard")
                if repeat.startswith("{"):
                    bounds = list(map(int, repeat[1:-1].split(",")))
                    if not bounds[0] <= bounds[-1] <= 64:
                        raise ValueError("repeat_limit")
                i = match.end()
            else:
                left, right = fixed[1] or "", ""
                kind, repeat, lazy = ".", "{0}", False
                i = fixed.end()
            cap = [kind, repeat, bool(lazy)]
            if left or right or kind.startswith("u:") or kind == "any":
                # A legacy reader rejects this repeat before attempting a byte match.
                cap[1] = {"": "{1}", "+": "{1,}", "*": "{0,}"}.get(repeat, repeat)
            if left or right:
                cap.extend(re.sub(r"\\(.)", lambda m: "\n" if m[1] == "n" else m[1], t)
                           for t in (left, right))
            captures.append(cap)
            literals.append("")
            continue
        c = body[i]
        if c == "\\" and i + 1 < len(body):
            i += 1
            c = body[i]
            if c.isalnum() and c not in "nrt":
                raise ValueError("escape")
            c = {"n": "\n", "r": "\r", "t": "\t"}.get(c, c)
        elif c in "^$.*+?{[()|":
            raise ValueError("unsupported_structure")
        literals[-1] += c
        i += 1
    gram = max(literals, key=len)[:2]
    if len(captures) != compiled.groups:
        raise ValueError("capture_mismatch")
    if len(gram) != 2 and not (
        start and end and len(gram) == 1 and literals[0] == gram and "\u4e00" <= gram <= "\u9fff"
        and captures and captures[0][0] in (r"\d", ":0123456789", ":0123456789,.")
        and captures[0][1] == "+"
    ):
        raise ValueError("prefilter")
    if "$" in _REF.sub("", replacement) or any(
        int(m[1] or m[2] or 0) > len(captures) for m in _REF.finditer(replacement)
    ):
        raise ValueError("backreference")
    return dict(pattern=pattern, replacement=replacement, is_splitter=splitter, prefilter=gram,
                start=start, end=end, literals=literals, captures=captures)


def compile_rule(pattern: str, replacement: str, splitter: bool) -> dict | None:
    try:
        return _compile(pattern, replacement, splitter)
    except ValueError:
        return None


def _variants(pattern: str, replacement: str, splitter: bool) -> list[dict]:
    if len(pattern.encode()) > MAX_TEXT:
        raise ValueError("size_or_empty")
    variants = [""]
    cursor = 0
    if pattern.startswith("^") and pattern.endswith("$"):
        pattern = pattern.replace("([0-9/: ]+)～([0-9/: ]+)", "([0-9/: ]+)(?:～|~)([0-9/: ]+)")
        i = 1
        while i < len(pattern) - 1:
            if pattern[i] == "\\":
                i += 2
                continue
            choice = _CHOICE.match(pattern, i)
            group = _CAPTURE.match(pattern, i) or _LITERAL.match(pattern, i)
            if choice:
                end = choice.end()
                if pattern[end] in "*+?{":
                    raise ValueError("quantified_choice")
                options = choice[1].split("|")
            elif group and pattern[group.end()] == "?":
                end = group.end() + 1
                options = [group[0], "()"]
            else:
                i = group.end() if group else i + 1
                continue
            if len(variants) * len(options) > 8:
                raise ValueError("variant_limit")
            variants = [v + pattern[cursor:i] + opt for v in variants for opt in options]
            cursor = i = end
    return [_compile(v + pattern[cursor:], replacement, splitter) for v in variants]


def compile_rules(pattern: str, replacement: str, splitter: bool) -> list[dict]:
    try:
        return _variants(pattern, replacement, splitter)
    except ValueError:
        return []


def _grams(rule: dict):
    return dict.fromkeys(part[i:i + 2] for part in rule["literals"] for i in range(len(part) - 1))


def index_rules(rules: list[dict]) -> None:
    frequency = Counter()
    for rule in rules:
        frequency.update(_grams(rule).keys())
    for rule in rules:
        grams = _grams(rule)
        if grams:
            # Insertion order breaks ties in literal order, including repeated grams.
            rule["prefilter"] = min(grams, key=frequency.__getitem__)


def valid_rule(rule: dict) -> bool:
    if (not isinstance(rule, dict) or not isinstance(rule.get("is_splitter"), bool)
            or not all(isinstance(rule.get(k), str) for k in ("pattern", "replacement", "prefilter"))):
        return False
    expected = compile_rule(rule["pattern"], rule["replacement"], rule["is_splitter"])
    if not expected:
        return False
    if rule["prefilter"] in _grams(expected):
        expected["prefilter"] = rule["prefilter"]
    return rule == expected and all(type(rule[k]) is bool for k in ("start", "end")) and all(
        type(c[2]) is bool for c in rule["captures"])


def build_dynamic(en: Path, core: Path, corpus: ParsedCorpus, audit: dict | None = None) -> dict[str, int]:
    rules = []
    compiled = 0
    dropped = Counter(corpus.regex_drops)
    examples = {reason: list(rows) for reason, rows in corpus.regex_examples.items()}
    unit_drops = Counter(corpus.unit_regex_drops)
    units = dict(compiled_count=0, max_pattern_bytes=0, max_replacement_bytes=0, max_captures=0)
    for rule in corpus.regex_rules:
        unit = "0_MasterDB/Units/" in rule.source
        if unit:
            units["max_pattern_bytes"] = max(units["max_pattern_bytes"], len(rule.pattern_str.encode()))
            units["max_replacement_bytes"] = max(units["max_replacement_bytes"], len(rule.replacement.encode()))
            units["max_captures"] = max(units["max_captures"], rule.regex.groups)
        try:
            rules.extend(_variants(rule.pattern_str, rule.replacement, rule.is_splitter))
            compiled += 1
            units["compiled_count"] += int(unit)
        except ValueError as exc:
            reason = str(exc)
            dropped[reason] += 1
            if unit:
                unit_drops[reason] += 1
            if len(examples.setdefault(reason, [])) < 3:
                examples[reason].append(f"{rule.source} {rule.pattern_str[:120]}")
    if len(rules) > MAX_RULES:
        raise ValueError("Expanded UI rules exceed the runtime limit")
    index_rules(rules)
    if audit is not None:
        units.update(drop_reasons=dict(unit_drops), dropped_count=sum(unit_drops.values()))
        audit["units"] = units
        audit.update(total_parsed=compiled + sum(dropped.values()), compiled_count=compiled,
                     emitted_count=len(rules), dropped_count=sum(dropped.values()),
                     drop_reasons=dict(dropped), examples=examples, files=corpus.regex_files)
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
        data = json.dumps(payload, ensure_ascii=False, separators=(",", ":")).encode()
        if key == "ui_regex" and len(data) > MAX_FILE:
            raise ValueError("UI regex payload exceeds the runtime limit")
        (core / f"{key}.json").write_bytes(data)
    return dict(ui_regex=len(rules), unit_aliases=len(aliases))
