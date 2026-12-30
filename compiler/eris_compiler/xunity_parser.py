from __future__ import annotations

import os
import re
from collections import defaultdict
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Callable, Optional

from eris_compiler.guards import (
    has_unexpanded_backreferences,
    normalize_newlines,
    normalize_playername,
    strip_ruby_and_tags,
    validate_placeholder_parity,
)


# Also rendered as standalone labels without a ConstText ID or hierarchy path.
SHARED_UI_LABELS = frozenset({"閉じる", "オープニング"})

MASTER_CATEGORIES = frozenset({
    "Character",
    "Item",
    "Ex Equip",
    "Enemy",
    "PrincessKnight",
    "Adventure",
    "Album",
})

DUAL_MASTER_UI_CATEGORIES = frozenset({
    "Mission",
    "DawnLabyrinth",
    "Caravan",
    "Dimension",
    "Abyss Battle",
})

DUAL_MASTER_UI_FILES = frozenset({
    "en_story_titles.txt",
    "World names.txt",
    "Title.txt",
    "Quest.txt",
    "QuestSP.txt",
    "Synthesis.txt",
    "Status.txt",
    "ProfileTemplateName.txt",
})

DUAL_STORY_MASTER_UI_FILES = frozenset({
    "TitleCards_MainStories.txt",
    "TitleCards_2.txt",
    "StorySum_Card.txt",
})

HOME_GUILD_CATEGORIES = frozenset({"Home Screen", "GuildHouse"})
STORY_EVENT_CATEGORIES = frozenset({"Story", "Event"})

CREDIT_FILENAMES = frozenset({"caution splash screen.txt"})
VERSION_FILENAMES = frozenset({"version.txt"})

_RE_FONT_SUFFIX = re.compile(r"\(\s*font\s*=[^)]*\)", re.IGNORECASE)
_RE_RICH_TAG_PCT3D = re.compile(r"(<[a-zA-Z][\w-]*)%3[Dd]")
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
    s = raw
    if len(s) >= 2 and s[0] == '"' and s[-1] == '"':
        s = s[1:-1]
    s = s.replace(r"\=", "=").replace(r'\"', '"')
    s = s.replace(r"\n", "\n").replace(r"\r", "\r").replace(r"\t", "\t")
    s = _RE_RICH_TAG_PCT3D.sub(r"\1=", s)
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


class RegexMatcher:
    """Fast offline XUnity r:/sr: matcher using 2-char mandatory-literal prefilter index."""

    def __init__(self, rules: list[CompiledRegexRule]) -> None:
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
            rendered = _render_backrefs(rule.replacement, m)
            if not rendered or not rendered.strip():
                continue
            if has_unexpanded_backreferences(rendered):
                continue
            if rule.is_splitter:
                res = rule.regex.sub(lambda mm, rep=rule.replacement: _render_backrefs(rep, mm), text)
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


def _render_backrefs(template: str, match: re.Match[str]) -> str:
    if "$" not in template:
        return template

    def _sub(bm: re.Match[str]) -> str:
        idx_str = bm.group(1) or bm.group(2)
        if idx_str is not None:
            idx = int(idx_str)
            if idx == 0:
                return match.group(0)
            if 1 <= idx <= (match.lastindex or 0):
                return match.group(idx) or ""
            return bm.group(0)
        if bm.group(3) is not None:
            return "$"
        if bm.group(4) is not None:
            return match.group(0)
        return bm.group(0)

    return _RE_BACKREF.sub(_sub, template)


@dataclass
class ParsedCorpus:
    master_map: dict[str, str] = field(default_factory=dict)
    ui_map: dict[str, str] = field(default_factory=dict)
    credit_keys: set[str] = field(default_factory=set)
    credit_entries: dict[str, str] = field(default_factory=dict)
    home_guild_map: dict[str, str] = field(default_factory=dict)
    story_event_map: dict[str, str] = field(default_factory=dict)
    global_map: dict[str, str] = field(default_factory=dict)
    stripped_map: dict[str, str] = field(default_factory=dict)
    regex_rules: list[CompiledRegexRule] = field(default_factory=list)
    ui_font_rules: dict[str, str] = field(default_factory=dict)
    ui_resizer_rules: dict[str, dict[str, Any]] = field(default_factory=dict)
    text_id_overrides: dict[str, str] = field(default_factory=dict)
    skipped_files: list[str] = field(default_factory=list)
    regex_compile_errors: list[str] = field(default_factory=list)
    # Separate from the shared maps. None marks conflicting literal translations.
    masterdb_literals: dict[str, Optional[str]] = field(default_factory=dict)

    def preferred_master_literal(self, src: str) -> Optional[str]:
        key = normalize_newlines(normalize_playername(src))
        if key in self.masterdb_literals:
            return self.masterdb_literals[key]
        return self.masterdb_literals.get(key.strip())

    def build_regex_matcher(self) -> RegexMatcher:
        return RegexMatcher(self.regex_rules)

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

        stripped = strip_ruby_and_tags(norm)
        if stripped:
            val = self.stripped_map.get(stripped)
            if val and val.strip():
                return val

        if regex_matcher is not None:
            return regex_matcher.match(norm)
        return None


def _register_pair(
    corpus: ParsedCorpus,
    target_map: dict[str, str],
    raw_key: str,
    raw_val: str,
    *,
    is_credit: bool = False,
    prefer_master: bool = False,
) -> None:
    key = normalize_newlines(normalize_playername(raw_key))
    val = normalize_newlines(normalize_playername(raw_val))
    if not key or not val or not val.strip():
        return
    if has_unexpanded_backreferences(val):
        return

    if prefer_master and corpus.masterdb_literals.setdefault(key, val) != val:
        corpus.masterdb_literals[key] = None
    target_map[key] = val
    corpus.global_map.setdefault(key, val)

    stripped_key = strip_ruby_and_tags(key)
    if stripped_key and stripped_key != key:
        stripped_val = strip_ruby_and_tags(val) or val
        corpus.stripped_map.setdefault(stripped_key, stripped_val)

    if is_credit:
        corpus.credit_keys.add(key)
        corpus.credit_entries[key] = val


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


def _route_pair(
    corpus: ParsedCorpus,
    top_cat: str,
    filename: str,
    key: str,
    val: str,
    register: Callable[[dict[str, str], str, str, bool], None],
) -> None:
    is_credit = filename.lower() in CREDIT_FILENAMES
    if top_cat in MASTER_CATEGORIES:
        register(corpus.master_map, key, val, is_credit)
        if filename.lower().startswith("1_names") or key in SHARED_UI_LABELS:
            register(corpus.ui_map, key, val, is_credit)
        return
    if top_cat in DUAL_MASTER_UI_CATEGORIES or filename in DUAL_MASTER_UI_FILES:
        register(corpus.master_map, key, val, is_credit)
        register(corpus.ui_map, key, val, is_credit)
        return
    if filename in DUAL_STORY_MASTER_UI_FILES:
        register(corpus.story_event_map, key, val, is_credit)
        register(corpus.master_map, key, val, is_credit)
        register(corpus.ui_map, key, val, is_credit)
        return
    if top_cat in HOME_GUILD_CATEGORIES:
        register(corpus.home_guild_map, key, val, is_credit)
        return
    if top_cat in STORY_EVENT_CATEGORIES:
        register(corpus.story_event_map, key, val, is_credit)
        return
    register(corpus.ui_map, key, val, is_credit)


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

    if text_dir.is_dir():
        for dirpath, dirnames, filenames in os.walk(text_dir):
            dirnames.sort()
            filenames.sort()

            rel_dir = os.path.relpath(dirpath, text_dir)
            parts = [] if rel_dir == "." else rel_dir.split(os.sep)

            # Prune excluded legacy directories (e.g., OLD_MasterDB).
            kept_dirs: list[str] = []
            for d in dirnames:
                if d.lower() in excluded_lower:
                    corpus.skipped_files.append(f"Text/{'/'.join(parts + [d])}/ (excluded dir)")
                else:
                    kept_dirs.append(d)
            dirnames[:] = kept_dirs

            top_cat = parts[0] if parts else "<root>"

            for fn in filenames:
                fpath = Path(dirpath) / fn
                rel_posix = f"Text/{'/'.join(parts + [fn])}" if parts else f"Text/{fn}"
                fn_lower = fn.lower()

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
                        if is_version_file:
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
                            continue
                        pat, repl = parsed_rx
                        repl = unescape_xunity(repl)
                        norm_pat, norm_repl = normalize_dotnet_named_groups(pat, repl)
                        sig = (norm_pat, is_sr)
                        if sig in seen_regex:
                            continue
                        seen_regex.add(sig)
                        try:
                            compiled = re.compile(norm_pat)
                        except re.error as exc:
                            corpus.regex_compile_errors.append(f"{rel_posix}:{idx}: {exc}")
                            continue
                        corpus.regex_rules.append(
                            CompiledRegexRule(
                                pattern_str=norm_pat,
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
                    raw_k = eq_split[0].strip()
                    raw_v = eq_split[1].strip()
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
                    _route_pair(
                        corpus,
                        top_cat,
                        fn,
                        key,
                        val,
                        lambda tgt, k, v, credit, prefer=top_cat == "0_MasterDB": _register_pair(
                            corpus, tgt, k, v, is_credit=credit, prefer_master=prefer,
                        ),
                    )

    text_id_path = other_dir / "text_id.txt"
    if text_id_path.is_file():
        _parse_text_id_file(text_id_path, corpus)

    return corpus
