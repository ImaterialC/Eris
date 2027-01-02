from __future__ import annotations

import re
from collections import Counter, defaultdict
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Optional

from eris_compiler.guards import (
    contains_japanese,
    has_unexpanded_backreferences,
    normalize_newlines,
    normalize_playername,
    strip_ruby_and_tags,
    validate_placeholder_parity,
)


ENTITY_DIRS = {"Character", "Item", "Ex Equip", "Enemy", "PrincessKnight", "Adventure", "Album"}
HOME_GUILD_CATEGORIES = frozenset({"Home Screen", "GuildHouse"})

CREDIT_FILENAMES = frozenset({"caution splash screen.txt"})
VERSION_FILENAMES = frozenset({"version.txt"})

_RE_FONT_SUFFIX = re.compile(r"\(\s*font\s*=[^)]*\)", re.IGNORECASE)
_RE_PCT3D = re.compile(r"%3[Dd]")
_RE_BACKREF = re.compile(r"\$(?:\{(\d+)\}|(\d+)|(\$)|(&))")
_RE_CHANGE_FONT_SIZE = re.compile(r"ChangeFontSize\(\s*(\d+)\s*\)", re.IGNORECASE)
_RE_CHANGE_FONT_SCALE = re.compile(r"ChangeFontSizeByPercentage\(\s*([0-9]*\.?[0-9]+)\s*\)", re.IGNORECASE)


def split_unescaped_equals(line: str) -> Optional[tuple[str, str]]:
    """Split on the first '=' not preceded by an odd number of backslashes."""
    bs = 0
    for idx, ch in enumerate(line):
        if ch == "\\":
            bs += 1
        elif ch == "=":
            if bs % 2 == 0:
                return line[:idx], line[idx + 1 :]
            bs = 0
        else:
            bs = 0
    return None


def unescape_xunity(raw: str) -> str:
    s = raw.replace(r"\=", "=").replace(r'\"', '"')
    s = s.replace(r"\n", "\n").replace(r"\r", "\r").replace(r"\t", "\t")
    s = _RE_PCT3D.sub("=", s)
    return s


def normalize_hierarchy_path(raw_path: str) -> str:
    """Normalize XUnity hierarchy path to Eris format (no leading '/', no (Clone), .* -> **)."""
    p = raw_path.strip().lstrip("/").replace(r"\=", "=")
    segments: list[str] = []
    for raw_seg in p.split("/"):
        seg = raw_seg.replace(" (Clone)", "").replace("(Clone)", "")
        seg = _RE_FONT_SUFFIX.sub("", seg).strip()
        if not seg:
            continue
        if seg == ".*":
            seg = "**"
        elif seg.isdigit():
            seg = "*"
        segments.append(seg)
    return "/".join(segments)


def split_quoted_assignment(rest: str) -> Optional[tuple[str, str]]:
    rest = rest.strip()
    if not rest:
        return None
    if rest[0] == '"':
        i = 1
        while i < len(rest):
            if rest[i] == "\\" and i + 1 < len(rest):
                i += 2
                continue
            if rest[i] == '"':
                eq = rest.find("=", i + 1)
                if eq == -1:
                    return None
                pat = rest[1:i]
                rep = rest[eq + 1 :].strip()
                if len(rep) >= 2 and rep[0] == '"' and rep[-1] == '"':
                    rep = rep[1:-1]
                return pat, rep
            i += 1
        return None
    eq_split = split_unescaped_equals(rest)
    if eq_split is None:
        return None
    pat, rep = eq_split[0].strip(), eq_split[1].strip()
    if len(pat) >= 2 and pat[0] == '"' and pat[-1] == '"':
        pat = pat[1:-1]
    if len(rep) >= 2 and rep[0] == '"' and rep[-1] == '"':
        rep = rep[1:-1]
    return pat, rep


def normalize_dotnet_named_groups(pattern: str, replacement: str) -> tuple[str, str]:
    named_groups: list[tuple[str, int]] = []
    out_pat: list[str] = []
    in_cc = False
    group_idx = 0
    i = 0
    n = len(pattern)

    while i < n:
        c = pattern[i]
        if c == "\\" and i + 1 < n:
            nxt = pattern[i + 1]
            if ord(nxt) >= 0x80:
                out_pat.append(nxt)
            else:
                out_pat.append(c)
                out_pat.append(nxt)
            i += 2
            continue
        if c == "[" and not in_cc:
            in_cc = True
            out_pat.append(c)
            i += 1
            continue
        if c == "]" and in_cc:
            in_cc = False
            out_pat.append(c)
            i += 1
            continue
        if not in_cc and c == "(":
            if i + 1 < n and pattern[i + 1] == "?":
                if i + 3 < n and pattern[i + 2] == "<" and pattern[i + 3] not in ("=", "!"):
                    close_angle = pattern.find(">", i + 3)
                    if close_angle != -1:
                        gname = pattern[i + 3 : close_angle]
                        group_idx += 1
                        named_groups.append((gname, group_idx))
                        out_pat.append("(")
                        i = close_angle + 1
                        continue
            else:
                group_idx += 1
        out_pat.append(c)
        i += 1

    norm_pat = "".join(out_pat)
    norm_rep = replacement
    for gname, idx in named_groups:
        norm_rep = norm_rep.replace(f"${{{gname}}}", f"${{{idx}}}")
    return norm_pat, norm_rep


def extract_mandatory_prefilter(pattern: str) -> str:
    """Return longest mandatory literal substring at top-level (no top-level '|')."""
    in_cc = False
    depth = 0
    i = 0
    n = len(pattern)
    while i < n:
        c = pattern[i]
        if c == "\\" and i + 1 < n:
            i += 2
            continue
        if c == "[" and not in_cc:
            in_cc = True
        elif c == "]" and in_cc:
            in_cc = False
        elif not in_cc:
            if c == "(":
                depth += 1
            elif c == ")" and depth > 0:
                depth -= 1
            elif c == "|" and depth == 0:
                return ""
        i += 1

    runs: list[str] = []
    cur: list[str] = []
    in_cc = False
    depth = 0
    i = 0
    while i < n:
        c = pattern[i]
        if in_cc:
            if c == "\\" and i + 1 < n:
                i += 2
                continue
            if c == "]":
                in_cc = False
            i += 1
            continue
        if depth > 0:
            if c == "\\" and i + 1 < n:
                i += 2
                continue
            if c == "[":
                in_cc = True
            elif c == "(":
                depth += 1
            elif c == ")":
                depth -= 1
            i += 1
            continue

        if c == "\\":
            if i + 1 < n:
                nxt = pattern[i + 1]
                if nxt in "dDwWsSbBAbZzpPux0123456789nrtfv":
                    if cur:
                        runs.append("".join(cur))
                        cur = []
                else:
                    after = pattern[i + 2] if i + 2 < n else ""
                    if after in ("?", "*", "{"):
                        if cur:
                            runs.append("".join(cur))
                            cur = []
                    else:
                        cur.append(nxt)
                i += 2
                continue
        if c in "^$.|+":
            if cur:
                runs.append("".join(cur))
                cur = []
            i += 1
            continue
        if c in ("?", "*", "{"):
            if cur:
                cur.pop()
                runs.append("".join(cur))
                cur = []
            if c == "{":
                close_b = pattern.find("}", i + 1)
                if close_b != -1:
                    i = close_b + 1
                    continue
            i += 1
            continue
        if c == "[":
            if cur:
                runs.append("".join(cur))
                cur = []
            in_cc = True
            i += 1
            continue
        if c == "(":
            if cur:
                runs.append("".join(cur))
                cur = []
            depth = 1
            i += 1
            continue

        after = pattern[i + 1] if i + 1 < n else ""
        if after in ("?", "*", "{"):
            if cur:
                runs.append("".join(cur))
                cur = []
        else:
            cur.append(c)
        i += 1

    if cur:
        runs.append("".join(cur))

    return max(runs, key=len, default="")


@dataclass(slots=True)
class CompiledRegexRule:
    pattern_str: str
    regex: re.Pattern[str]
    replacement: str
    is_splitter: bool
    prefilter: str
    source: str = ""


class RegexMatcher:
    """Fast offline XUnity r:/sr: matcher using 2-char mandatory-literal prefilter index."""

    def __init__(self, rules: list[CompiledRegexRule], literals: dict[str, str]) -> None:
        self._literals = literals
        self._rules = rules
        self._gram_index: dict[str, list[CompiledRegexRule]] = defaultdict(list)
        self._unindexed: list[CompiledRegexRule] = []
        for rule in rules:
            if len(rule.prefilter) >= 2:
                self._gram_index[rule.prefilter[:2]].append(rule)
            else:
                self._unindexed.append(rule)

    def __len__(self) -> int:
        return len(self._rules)

    def match(self, text: str) -> Optional[str]:
        if not self._rules or not text:
            return None

        candidates: list[CompiledRegexRule] = []
        seen_ids: set[int] = set()

        for i in range(len(text) - 1):
            gram = text[i : i + 2]
            bucket = self._gram_index.get(gram)
            if not bucket:
                continue
            for rule in bucket:
                rid = id(rule)
                if rid not in seen_ids and rule.prefilter in text:
                    seen_ids.add(rid)
                    candidates.append(rule)

        for rule in self._unindexed:
            if not rule.prefilter or rule.prefilter in text:
                candidates.append(rule)

        for rule in candidates:
            m = rule.regex.search(text)
            if not m:
                continue
            rendered = _render_backrefs(rule.replacement, m, self._literals if rule.is_splitter else None)
            if not rendered or not rendered.strip():
                continue
            if has_unexpanded_backreferences(rendered):
                continue
            if rule.is_splitter:
                res = rule.regex.sub(lambda mm, rep=rule.replacement: _render_backrefs(rep, mm, self._literals), text)
            else:
                res = rendered
            res = normalize_newlines(normalize_playername(res))
            if has_unexpanded_backreferences(res):
                continue
            if not validate_placeholder_parity(text, res):
                continue
            if res != text:
                return res
        return None


def _render_backrefs(template: str, match: re.Match[str], literals: Optional[dict[str, str]]) -> str:
    if "$" not in template:
        return template

    def _sub(bm: re.Match[str]) -> str:
        idx_str = bm.group(1) or bm.group(2)
        if idx_str is not None:
            idx = int(idx_str)
            if idx == 0:
                return match.group(0)
            if 1 <= idx <= match.re.groups:
                value = match.group(idx) or ""
                return literals.get(value, value) if literals else value
            return bm.group(0)
        if bm.group(3) is not None:
            return "$"
        if bm.group(4) is not None:
            return match.group(0)
        return bm.group(0)

    return _RE_BACKREF.sub(_sub, template)


def is_skill_effect_regex(rule: CompiledRegexRule) -> bool:
    """Return True when an r:/sr: rule belongs to unit skill-effect concatenation."""
    src = rule.source.replace("\\", "/")
    if (
        src.startswith("Text/0_MasterDB/Units/")
        or src.startswith("Text/Character/")
        or src == "Text/0_MasterDB/Skills_Shared.txt"
    ):
        return True
    return "Cast time:" in rule.replacement or "►" in rule.replacement


@dataclass
class ParsedCorpus:
    master_map: dict[str, str] = field(default_factory=dict)
    ui_map: dict[str, str] = field(default_factory=dict)
    joined_ui_aliases: dict[str, str] = field(default_factory=dict)
    credit_keys: set[str] = field(default_factory=set)
    credit_entries: dict[str, str] = field(default_factory=dict)
    home_guild_map: dict[str, str] = field(default_factory=dict)
    story_event_map: dict[str, str] = field(default_factory=dict)
    global_map: dict[str, str] = field(default_factory=dict)
    padded_map: dict[str, str] = field(default_factory=dict)
    stripped_map: dict[str, str] = field(default_factory=dict)
    regex_rules: list[CompiledRegexRule] = field(default_factory=list)
    ui_font_rules: dict[str, str] = field(default_factory=dict)
    ui_resizer_rules: dict[str, dict[str, Any]] = field(default_factory=dict)
    dropped_resizer_rules: list[str] = field(default_factory=list)
    text_id_overrides: dict[str, str] = field(default_factory=dict)
    skipped_files: list[str] = field(default_factory=list)
    regex_compile_errors: list[str] = field(default_factory=list)
    conflicts: Counter[tuple[str, str, str]] = field(default_factory=Counter)
    regex_files: Counter[str] = field(default_factory=Counter)
    unit_regex_drops: Counter[str] = field(default_factory=Counter)
    regex_drops: Counter[str] = field(default_factory=Counter)
    regex_examples: dict[str, list[str]] = field(default_factory=dict)

    def drop_regex(self, reason: str, source: str) -> None:
        self.regex_drops[reason] += 1
        if "0_MasterDB/Units/" in source:
            self.unit_regex_drops[reason] += 1
        examples = self.regex_examples.setdefault(reason, [])
        if len(examples) < 3:
            examples.append(source)

    def build_regex_matcher(self) -> RegexMatcher:
        return RegexMatcher(self.regex_rules, self.global_map)

    def build_const_regex_matcher(self) -> RegexMatcher:
        """RegexMatcher for ConstText/UI path builds excluding unit skill-effect regexes."""
        non_skill = [r for r in self.regex_rules if not is_skill_effect_regex(r)]
        return RegexMatcher(non_skill, self.global_map)

    def lookup(
        self,
        src: str,
        primary_map: Optional[dict[str, str]] = None,
        regex_matcher: Optional[RegexMatcher] = None,
    ) -> Optional[str]:
        norm = normalize_newlines(normalize_playername(src))
        candidates = (norm, norm.strip()) if norm.strip() != norm else (norm,)

        maps = (primary_map, self.global_map) if primary_map is not None else (self.global_map,)
        for mp in maps:
            if not mp:
                continue
            for key in candidates:
                val = mp.get(key)
                if val and val.strip():
                    return val

        padded = self.padded_map.get(norm.strip())
        if padded:
            return padded
        stripped = strip_ruby_and_tags(norm)
        if stripped:
            val = self.stripped_map.get(stripped) or self.stripped_map.get(stripped.strip())
            if val and val.strip():
                return val

        if regex_matcher is not None:
            matched = regex_matcher.match(norm)
            if matched is not None:
                return matched

        # Some JP paragraphs are hard-wrapped only in the game. Keep authored
        # multiline matches above, and never flatten the translation itself.
        core = norm.strip()
        if "\n" in core and contains_japanese(core) and not re.search(r"\n\s*\n", core):
            joined = core.replace("\n", "")
            if not validate_placeholder_parity(norm, joined):
                return None
            for mp in maps:
                val = mp.get(joined)
                if val and val.strip() and validate_placeholder_parity(norm, val):
                    return val
        return None


def _tier(path: Path) -> int:
    top = path.parts[0]
    if path.name.lower() in CREDIT_FILENAMES:
        return 1
    if top == "0_MasterDB":
        return 3
    if top in ENTITY_DIRS:
        return 4
    if top in HOME_GUILD_CATEGORIES or top == "Story" or (top == "Event" and len(path.parts) > 2):
        return 5
    return 2


def _register_pair(
    corpus: ParsedCorpus, owners: dict[str, str], tier: int, path: str, top: str,
    raw_key: str, raw_val: str,
) -> None:
    key = normalize_newlines(normalize_playername(raw_key))
    val = normalize_newlines(normalize_playername(raw_val))
    if not key.strip() or not val.strip() or has_unexpanded_backreferences(val):
        return

    # Files arrive in (tier, POSIX path, line) order. A bad placeholder must
    # not shadow a later safe literal. Story fallback permits dropped tokens.
    if tier == 5:
        story = corpus.home_guild_map if top in HOME_GUILD_CATEGORIES else corpus.story_event_map
        story.setdefault(key, val)
    if tier != 1 and not validate_placeholder_parity(key, val):
        return
    if tier == 3 and key != val:
        corpus.master_map.setdefault(key, val)
    if key in owners:
        if corpus.global_map[key] != val:
            corpus.conflicts[key, owners[key], path] += 1
        return
    owners[key] = path
    corpus.global_map[key] = val
    if tier < 5 or ("\n" not in key and len(key) <= 40):
        corpus.ui_map[key] = val
    # Synthesize low-priority single-line aliases for short 2-line UI button labels
    # (e.g. "データ\n連携=Data\nLink" -> "データ連携=Data Link"). Explicit keys always win.
    if tier < 5 and "\n" in key and not re.search(r"\n\s*\n", key):
        joined_key = key.replace("\n", "")
        if (
            1 <= len(joined_key) <= 16
            and not any(ch in joined_key for ch in "。！？\t")
        ):
            joined_val = re.sub(r"\s+", " ", val.replace("\n", " ")).strip()
            if (
                joined_val
                and joined_val != joined_key
                and validate_placeholder_parity(joined_key, joined_val)
            ):
                corpus.joined_ui_aliases.setdefault(joined_key, joined_val)
    if tier == 1:
        corpus.credit_keys.add(key)
        corpus.credit_entries[key] = val
    # Some upstream assignments include padding before the delimiter.
    # Keep authored whitespace verbatim and resolve bare sources only on miss.
    if key != key.strip():
        corpus.padded_map.setdefault(key.strip(), val.strip())
    stripped_key = strip_ruby_and_tags(key)
    if stripped_key and stripped_key != key:
        corpus.stripped_map.setdefault(stripped_key, strip_ruby_and_tags(val) or val)


def _parse_resizer_file(file_path: Path, corpus: ParsedCorpus) -> None:
    for raw_line in file_path.read_text(encoding="utf-8-sig", errors="replace").splitlines():
        line = raw_line.strip()
        if not line or line.startswith("//") or line.startswith("#") or "=" not in line:
            continue
        sp = split_unescaped_equals(line)
        if sp is None:
            continue
        lhs, rhs = sp
        norm_path = normalize_hierarchy_path(lhs)
        if not norm_path:
            continue
        if norm_path == "ALERT/Label":
            corpus.dropped_resizer_rules.append(f"{norm_path} (excluded generic relative path)")
            continue
        if not norm_path.startswith("_Game/") and norm_path != "_Game":
            first_seg = norm_path.split("/", 1)[0]
            if first_seg.startswith("Parts") or first_seg == "Root":
                norm_path = f"**/{norm_path}"

        entry: dict[str, Any] = {}
        matched = False
        m_sz = _RE_CHANGE_FONT_SIZE.search(rhs)
        if m_sz:
            entry["font_size"] = int(m_sz.group(1))
            matched = True
        m_sc = _RE_CHANGE_FONT_SCALE.search(rhs)
        if m_sc and not m_sz:
            entry["font_size_scale"] = float(m_sc.group(1))
            matched = True
        if matched:
            corpus.ui_resizer_rules[norm_path] = entry


def _parse_font_file(file_path: Path, corpus: ParsedCorpus) -> None:
    for raw_line in file_path.read_text(encoding="utf-8-sig", errors="replace").splitlines():
        line = raw_line.strip()
        if not line or line.startswith("//") or line.startswith("#") or "=" not in line:
            continue
        sp = split_unescaped_equals(line)
        if sp is None:
            continue
        lhs, rhs = sp
        norm_path = normalize_hierarchy_path(lhs)
        font_name = rhs.strip()
        if norm_path and font_name:
            corpus.ui_font_rules[norm_path] = font_name


def _parse_text_id_file(file_path: Path, corpus: ParsedCorpus) -> None:
    for raw_line in file_path.read_text(encoding="utf-8-sig", errors="replace").splitlines():
        line = raw_line.strip()
        if not line or line.startswith("//") or line.startswith("#") or "=" not in line:
            continue
        sp = split_unescaped_equals(line)
        if sp is None:
            continue
        k, v = sp[0].strip(), unescape_xunity(sp[1].strip())
        if k and v and v.strip():
            corpus.text_id_overrides[k] = normalize_newlines(v)


def parse_translation_corpus(
    en_root: Path,
    exclude_text_dirs: Optional[list[str]] = None,
) -> ParsedCorpus:
    """Parse XUnity Text/, *.resizer.txt, *.font.txt, and Other/text_id.txt with ZERO credit-stripping."""
    corpus = ParsedCorpus()
    text_dir = en_root / "Text"
    other_dir = en_root / "Other"
    excluded_lower = {d.lower() for d in (exclude_text_dirs or ["OLD_MasterDB"])}

    seen_regex: set[tuple[str, bool]] = set()

    owners: dict[str, str] = {}
    paths = []
    for file in text_dir.rglob("*"):
        rel = file.relative_to(text_dir)
        if any(part.lower() in excluded_lower for part in rel.parts[:-1]):
            continue
        if file.is_dir():
            if file.name.lower() in excluded_lower:
                corpus.skipped_files.append(f"Text/{rel.as_posix()}/ (excluded dir)")
            continue
        paths.append((_tier(rel), rel.as_posix()))

    for tier, relative in sorted(paths):
        fpath = text_dir / relative
        rel_posix = f"Text/{relative}"
        fn_lower = fpath.name.lower()
        top_cat = relative.partition("/")[0]
        if fn_lower.endswith(".resizer.txt"):
            _parse_resizer_file(fpath, corpus)
            continue
        if fn_lower.endswith(".font.txt"):
            _parse_font_file(fpath, corpus)
            continue
        if not fn_lower.endswith(".txt"):
            corpus.skipped_files.append(rel_posix)
            continue

        is_version_file = fn_lower in VERSION_FILENAMES
        lines = fpath.read_text(encoding="utf-8-sig", errors="replace").splitlines()
        idx = 0
        while idx < len(lines):
            raw_line = lines[idx].rstrip("\r\n")
            line = raw_line.strip()
            idx += 1
            if not line or line.startswith("//") or line.startswith("#"):
                continue
            if line.startswith("---") and line.endswith("---"):
                continue

            if line.startswith("r:") or line.startswith("sr:"):
                corpus.regex_files[rel_posix] += 1
                source = f"{rel_posix}:{idx}"
                if is_version_file:
                    corpus.drop_regex("version", source)
                    corpus.skipped_files.append(f"{rel_posix}:{idx} (Version.txt regex)")
                    continue
                is_sr = line.startswith("sr:")
                rest = line[3 if is_sr else 2 :].strip()

                if rest.startswith('"') and split_quoted_assignment(rest) is None:
                    combined = rest
                    lookahead = idx
                    while lookahead < len(lines) and lookahead < idx + 8:
                        combined += "\n" + lines[lookahead].strip()
                        lookahead += 1
                        if split_quoted_assignment(combined) is not None:
                            rest = combined
                            idx = lookahead
                            break

                parsed_rx = split_quoted_assignment(rest)
                if parsed_rx is None:
                    corpus.drop_regex("assignment", source)
                    continue
                pat, repl = parsed_rx
                repl = unescape_xunity(repl)
                norm_pat, norm_repl = normalize_dotnet_named_groups(pat, repl)
                sig = (norm_pat, is_sr)
                if sig in seen_regex:
                    corpus.drop_regex("duplicate", source)
                    continue
                seen_regex.add(sig)
                try:
                    compiled = re.compile(norm_pat)
                except (re.error, OverflowError, RecursionError) as exc:
                    corpus.drop_regex("invalid_pattern", source)
                    corpus.regex_compile_errors.append(f"{rel_posix}:{idx}: {exc}")
                    continue
                corpus.regex_rules.append(
                    CompiledRegexRule(
                        pattern_str=norm_pat,
                        source=source,
                        regex=compiled,
                        replacement=norm_repl,
                        is_splitter=is_sr,
                        prefilter=extract_mandatory_prefilter(norm_pat),
                    )
                )
                continue

            eq_split = split_unescaped_equals(raw_line)
            if eq_split is None:
                continue
            raw_k, raw_v = eq_split
            if not raw_k or not raw_v:
                continue
            if raw_k.startswith("/") and "changefontsize" in raw_v.lower():
                norm_p = normalize_hierarchy_path(raw_k)
                m_sz = _RE_CHANGE_FONT_SIZE.search(raw_v)
                if norm_p and m_sz:
                    corpus.ui_resizer_rules.setdefault(norm_p, {})["font_size"] = int(m_sz.group(1))
                continue

            key = unescape_xunity(raw_k)
            val = unescape_xunity(raw_v)
            if not key or not val or not val.strip():
                continue
            _register_pair(corpus, owners, tier, rel_posix, top_cat, key, val)

    for joined_key, joined_val in corpus.joined_ui_aliases.items():
        if joined_key not in corpus.ui_map and joined_key not in corpus.global_map:
            corpus.ui_map[joined_key] = joined_val
            corpus.global_map[joined_key] = joined_val

    for key, value in corpus.global_map.items():
        corpus.master_map.setdefault(key, value)

    text_id_path = other_dir / "text_id.txt"
    if text_id_path.is_file():
        _parse_text_id_file(text_id_path, corpus)

    return corpus
