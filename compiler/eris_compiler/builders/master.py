from __future__ import annotations

import json
from dataclasses import dataclass
from pathlib import Path
from typing import Any

from eris_compiler.guards import has_unexpanded_backreferences, validate_placeholder_parity
from eris_compiler.xunity_parser import ParsedCorpus, RegexMatcher


_PREFERRED_COLUMNS = {
    ("skill_data", "46"),
    ("unit_enemy_data", "12"),
    ("enemy_comment_override", "1"),
}


def _valid_translation(source: str, value: str) -> bool:
    return bool(
        value
        and value != source
        and value.strip()
        and not has_unexpanded_backreferences(value)
        and validate_placeholder_parity(source, value)
    )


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
                if not isinstance(jp_text, str) or not jp_text:
                    continue
                tr = None
                if (tbl_name, str(col_str)) in _PREFERRED_COLUMNS:
                    tr = corpus.preferred_master_literal(jp_text)
                    if tr is not None and not _valid_translation(jp_text, tr):
                        tr = None
                if tr is None:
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
