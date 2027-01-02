from __future__ import annotations

import json
import re
from dataclasses import dataclass
from pathlib import Path
from typing import Any, Optional

from eris_compiler.guards import has_unexpanded_backreferences, validate_placeholder_parity
from eris_compiler.xunity_parser import ParsedCorpus, RegexMatcher


ACTION_TABLES = frozenset({"skill_action", "labyrinth_skill_action_replace"})
_RE_DISP_ORDER = re.compile(r"^(\{disp_order=\d+\})")
_RE_SKILL_SLOT_HEAD = re.compile(r"^(?:\[Skill\s+[0-9０-９]+\]|【スキル[0-9０-９]+】)")
_BOSS_SKILL_TEMPLATE_PREFIX = "【スキル{0}】"
_BOSS_SKILL_SLOTS = ("１", "２", "３", "４", "５", "1", "2", "3", "4", "5")


def protected_action_cell(table: str, column: str) -> bool:
    if table not in ACTION_TABLES:
        return False
    # Reject ambiguous strtol prefixes and int32 aliases as well as description 19.
    digits = column.lstrip("0") or "0"
    return (not column.isascii() or not column.isdecimal() or len(digits) > 10
            or int(digits) > 2**31 - 1 or digits == "19")


def _valid_translation(source: str, value: str) -> bool:
    return bool(
        value
        and value != source
        and value.strip()
        and not has_unexpanded_backreferences(value)
        and validate_placeholder_parity(source, value)
    )


def _lookup_boss_skill(
    jp_text: str,
    corpus: ParsedCorpus,
    regex_matcher: RegexMatcher,
) -> Optional[str]:
    """Resolve skill_data.46 boss skill descriptions with {disp_order=N} and 【スキル{0}】."""
    m_disp = _RE_DISP_ORDER.match(jp_text)
    disp_prefix = m_disp.group(1) if m_disp else ""
    body = jp_text[len(disp_prefix):]

    def lookup(key: str, *, restore_slot: bool = False) -> Optional[str]:
        tr = corpus.lookup(key, primary_map=corpus.master_map, regex_matcher=regex_matcher)
        if tr is None:
            return None
        # The source owns display order, even on a direct corpus hit.
        if disp_prefix or restore_slot:
            while match := _RE_DISP_ORDER.match(tr):
                tr = tr[match.end():]
            if not tr.strip():
                return None
        if restore_slot:
            tr, count = _RE_SKILL_SLOT_HEAD.subn("[Skill {0}]", tr, count=1)
            if not count:
                return None
        result = disp_prefix + tr
        return result if _valid_translation(jp_text, result) else None

    tr = lookup(jp_text)
    if tr is not None:
        return tr

    if disp_prefix and body:
        tr = lookup(body)
        if tr is not None:
            return tr

    if body.startswith(_BOSS_SKILL_TEMPLATE_PREFIX):
        rest = body[len(_BOSS_SKILL_TEMPLATE_PREFIX):]
        for slot in _BOSS_SKILL_SLOTS:
            tr = lookup(f"【スキル{slot}】{rest}", restore_slot=True)
            if tr is not None:
                return tr

    return None


@dataclass
class MasterBuildResult:
    table_count: int
    entry_count: int
    delta_table_count: int


def build_master(
    dumped_master: dict[str, dict[str, dict[str, str]]],
    resolved_hashes: dict[str, Any],
    baseline_hashes: set[str],
    corpus: ParsedCorpus,
    regex_matcher: RegexMatcher,
    out_dir: Path,
) -> MasterBuildResult:
    """Match dumped MasterDB JP cells against corpus and emit compact master.json (+ delta master_tables.json)."""
    master_out: dict[str, dict[str, dict[str, str]]] = {}
    entry_count = 0

    for tbl_name in sorted(dumped_master.keys()):
        rows = dumped_master[tbl_name]
        if not isinstance(rows, dict):
            continue
        tbl_out: dict[str, dict[str, str]] = {}
        for row_key, cells in sorted(rows.items()):
            if not isinstance(cells, dict):
                continue
            row_out: dict[str, str] = {}
            for col_str, jp_text in sorted(cells.items()):
                if tbl_name == "unit_data" and str(col_str) == "2":
                    continue
                if protected_action_cell(tbl_name, str(col_str)):
                    continue
                if not isinstance(jp_text, str) or not jp_text:
                    continue
                if tbl_name == "skill_data" and str(col_str) == "46":
                    tr = _lookup_boss_skill(jp_text, corpus, regex_matcher)
                else:
                    tr = corpus.lookup(jp_text, primary_map=corpus.master_map, regex_matcher=regex_matcher)
                if tr is None or not _valid_translation(jp_text, tr):
                    continue
                row_out[str(col_str)] = tr
                entry_count += 1
            if row_out:
                tbl_out[str(row_key)] = row_out
        if tbl_out:
            master_out[tbl_name] = tbl_out

    out_dir.mkdir(parents=True, exist_ok=True)
    (out_dir / "master.json").write_text(
        json.dumps(master_out, ensure_ascii=False, separators=(",", ":")),
        encoding="utf-8",
    )

    delta_tables = {t: resolved_hashes[t] for t in sorted(resolved_hashes)
                    if t not in baseline_hashes}

    if delta_tables:
        (out_dir / "master_tables.json").write_text(
            json.dumps(delta_tables, ensure_ascii=False, separators=(",", ":")),
            encoding="utf-8",
        )

    return MasterBuildResult(
        table_count=len(master_out),
        entry_count=entry_count,
        delta_table_count=len(delta_tables),
    )
