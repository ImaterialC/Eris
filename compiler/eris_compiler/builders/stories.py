from __future__ import annotations

import json
import os
import shutil
import struct
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Optional

from eris_compiler.guards import (
    has_introduced_placeholders,
    has_unexpanded_backreferences,
    normalize_newlines,
    normalize_playername,
    normalize_story_newlines,
    unescape_story_quotes,
    validate_placeholder_parity,
)
from eris_compiler.story_binary import extract_story_from_unity3d, story_relative_path
from eris_compiler.xunity_parser import ParsedCorpus, RegexMatcher


@dataclass
class StoryBuildResult:
    timeline_count: int
    story_dict_count: int
    covered_jp_lines: int
    no_print: list[str] = field(default_factory=list)
    failed_bundles: list[str] = field(default_factory=list)


def _collect_story_bundles(
    en_root: Path,
    rerouted_font_stories: list[Path],
) -> dict[str, Path]:
    """Collect storydata_<digits>.unity3d preferring non-Legacy_Global over Legacy_Global."""
    candidates: dict[str, tuple[tuple[int, str], Path]] = {}

    red_dir = en_root / "RedirectedResources"
    if red_dir.is_dir():
        for dp, dirnames, filenames in os.walk(red_dir):
            dirnames.sort()
            filenames.sort()
            for fn in filenames:
                if not (fn.startswith("storydata_") and fn.endswith(".unity3d")):
                    continue
                if fn.startswith("storydata_movie_"):
                    continue
                sid = fn[len("storydata_") : -len(".unity3d")]
                if not sid.isdigit():
                    continue
                fpath = Path(dp) / fn
                rel_posix = fpath.relative_to(red_dir).as_posix()
                priority = (1 if "legacy_global" in rel_posix.lower() else 0, rel_posix.lower())
                existing = candidates.get(sid)
                if existing is None or priority < existing[0]:
                    candidates[sid] = (priority, fpath)

    for fpath in sorted(rerouted_font_stories, key=lambda p: p.as_posix().lower()):
        fn = fpath.name
        if not (fn.startswith("storydata_") and fn.endswith(".unity3d")):
            continue
        if fn.startswith("storydata_movie_"):
            continue
        sid = fn[len("storydata_") : -len(".unity3d")]
        if not sid.isdigit():
            continue
        if sid not in candidates:
            candidates[sid] = ((2, fpath.as_posix().lower()), fpath)

    identities: set[int] = set()
    for sid in candidates:
        value = int(sid)
        if not sid.isascii() or not 0 < value <= 2147483647 or value in identities:
            raise ValueError(f"Invalid or ambiguous numeric story filename for ID {sid}")
        identities.add(value)
    return {sid: path for sid, (_, path) in sorted(candidates.items())}


def _align_with_dumped_jp(
    extracted: dict[str, Any],
    dumped_tl: dict[str, Any],
    covered_jp: set[str],
) -> None:
    d_blocks = dumped_tl.get("text_block_list")
    e_blocks = extracted.get("text_block_list")
    if not isinstance(d_blocks, list) or not isinstance(e_blocks, list):
        return
    if len(d_blocks) != len(e_blocks):
        return
    for d_blk, e_blk in zip(d_blocks, e_blocks):
        if not isinstance(d_blk, dict) or not isinstance(e_blk, dict):
            continue
        jp_name = unescape_story_quotes(normalize_playername(str(d_blk.get("name", ""))))
        jp_text = unescape_story_quotes(normalize_story_newlines(normalize_playername(str(d_blk.get("text", "")))))
        if jp_name:
            e_blk["name"] = jp_name
        if jp_text:
            e_blk["text"] = jp_text
            if e_blk.get("trans_text"):
                covered_jp.add(jp_text)


def _match_dumped_timeline(
    dumped_tl: dict[str, Any],
    story_id: int,
    corpus: ParsedCorpus,
    regex_matcher: RegexMatcher,
    covered_jp: set[str],
) -> Optional[dict[str, Any]]:
    blocks_in = dumped_tl.get("text_block_list")
    if not isinstance(blocks_in, list) or not blocks_in:
        return None

    orig_title = str(dumped_tl.get("title", ""))
    tr_title = (
        corpus.lookup(orig_title, primary_map=corpus.story_event_map, regex_matcher=regex_matcher)
        if orig_title
        else None
    )
    final_title = tr_title if (tr_title and not has_unexpanded_backreferences(tr_title)) else orig_title

    any_translated = False
    blocks_out: list[dict[str, Any]] = []

    for blk in blocks_in:
        if not isinstance(blk, dict):
            return None
        jp_name = unescape_story_quotes(normalize_playername(str(blk.get("name", ""))))
        jp_text = unescape_story_quotes(normalize_story_newlines(normalize_playername(str(blk.get("text", "")))))
        jp_choices = blk.get("choice_data_list") if isinstance(blk.get("choice_data_list"), list) else []

        tr_text = (
            corpus.lookup(jp_text, primary_map=corpus.story_event_map, regex_matcher=regex_matcher)
            if jp_text
            else None
        )
        valid_text = bool(
            tr_text
            and tr_text != jp_text
            and tr_text.strip()
            and not has_unexpanded_backreferences(tr_text)
            and validate_placeholder_parity(jp_text, tr_text)
        )

        tr_name = ""
        if valid_text:
            any_translated = True
            covered_jp.add(jp_text)
            cand_name = corpus.lookup(jp_name, primary_map=corpus.master_map) if jp_name else None
            if cand_name and not has_unexpanded_backreferences(cand_name):
                tr_name = cand_name

        choices_out: list[str] = []
        for ch in jp_choices:
            jp_ch = unescape_story_quotes(normalize_story_newlines(normalize_playername(str(ch))))
            tr_ch = (
                corpus.lookup(jp_ch, primary_map=corpus.story_event_map, regex_matcher=regex_matcher)
                if jp_ch
                else None
            )
            if (
                tr_ch
                and tr_ch != jp_ch
                and not has_unexpanded_backreferences(tr_ch)
                and validate_placeholder_parity(jp_ch, tr_ch)
            ):
                any_translated = True
                choices_out.append(tr_ch)
            else:
                choices_out.append(jp_ch)

        entry: dict[str, Any] = {
            "name": jp_name,
            "text": jp_text,
            "trans_name": tr_name,
            "trans_text": tr_text if valid_text else "",
        }
        if choices_out:
            entry["choice_data_list"] = choices_out
        blocks_out.append(entry)

    if not any_translated:
        return None

    payload: dict[str, Any] = {"story_id": story_id}
    if final_title:
        payload["title"] = final_title
    payload["text_block_list"] = blocks_out
    return payload


STORY_HEADER = struct.Struct("<8sIIII")
STORY_ENTRY = struct.Struct("<iIQ")
MAX_STORIES = 100_000
MAX_TIMELINE_BYTES = 16 << 20
MAX_STORY_PACK_BYTES = 256 << 20


def write_story_pack(path: Path, records: dict[int, bytes]) -> None:
    count = len(records)
    offset = STORY_HEADER.size + count * STORY_ENTRY.size
    if count > MAX_STORIES or offset + sum(map(len, records.values())) > MAX_STORY_PACK_BYTES:
        raise ValueError("Story pack exceeds runtime limits")
    ids = sorted(records)
    with path.open("wb") as out:
        out.write(STORY_HEADER.pack(b"ERISST01", 1, count, 0, 0))
        for sid in ids:
            length = len(records[sid])
            if not 0 < sid <= 2147483647 or not 0 < length <= MAX_TIMELINE_BYTES:
                raise ValueError(f"Invalid timeline ID or length for {sid}")
            out.write(STORY_ENTRY.pack(sid, length, offset))
            offset += length
        for sid in ids:
            out.write(records[sid])


def build_stories(
    en_root: Path,
    dumps_dir: Optional[Path],
    corpus: ParsedCorpus,
    regex_matcher: RegexMatcher,
    rerouted_font_stories: list[Path],
    story_fallback_mode: str,
    out_dir: Path,
    story_sources: Optional[dict[str, Path]] = None,
    format: str = "loose",
) -> StoryBuildResult:
    """Compile the same timelines into loose files or a single indexed container."""
    if format not in ("loose", "pack"):
        raise ValueError(f"Unknown story timeline format: {format}")
    records: dict[int, bytes] = {}
    stories_out_dir = out_dir / "stories"
    if stories_out_dir.is_dir():
        shutil.rmtree(stories_out_dir)
    stories_out_dir.mkdir(parents=True, exist_ok=True)

    redirected = story_sources if story_sources is not None else _collect_story_bundles(en_root, rerouted_font_stories)
    no_print: list[str] = []
    story_index: dict[str, str] = {}
    written_ids: set[int] = set()
    covered_jp: set[str] = set()
    failed_bundles: list[str] = []

    def _write_timeline(sid_str: str, payload: dict[str, Any]) -> None:
        sid_int = int(sid_str)
        raw = json.dumps(payload, ensure_ascii=False, separators=(",", ":")).encode("utf-8")
        if format == "pack":
            records[sid_int] = raw
        else:
            rel_path = story_relative_path(sid_str)
            dest = stories_out_dir / rel_path
            dest.parent.mkdir(parents=True, exist_ok=True)
            dest.write_bytes(raw)
            story_index[str(sid_int)] = rel_path
        written_ids.add(sid_int)

    # Pass 1: Process dumped_stories/ if present (align redirected bundles or match dicts).
    dumped_stories_dir = (dumps_dir / "dumped_stories") if dumps_dir else None
    if dumped_stories_dir and dumped_stories_dir.is_dir():
        for dp, dirnames, filenames in os.walk(dumped_stories_dir):
            dirnames.sort()
            filenames.sort()
            for fn in filenames:
                if not (fn.startswith("storytimeline_") and fn.endswith(".json")):
                    continue
                sid_str = fn[len("storytimeline_") : -len(".json")]
                if not sid_str.isdigit():
                    continue
                sid_int = int(sid_str)
                if sid_int in written_ids:
                    continue

                try:
                    dumped_tl = json.loads((Path(dp) / fn).read_text(encoding="utf-8"))
                except Exception:
                    continue

                bpath = redirected.get(sid_str) or redirected.get(sid_str.zfill(7))
                if bpath is not None:
                    try:
                        extracted = extract_story_from_unity3d(bpath, sid_int)
                    except Exception as exc:
                        failed_bundles.append(f"{bpath.name}: {exc}")
                        extracted = None
                    if extracted is not None:
                        _align_with_dumped_jp(extracted, dumped_tl, covered_jp)
                        _write_timeline(sid_str, extracted)
                        continue

                matched = _match_dumped_timeline(dumped_tl, sid_int, corpus, regex_matcher, covered_jp)
                if matched is not None:
                    _write_timeline(sid_str, matched)

    # Pass 2: Extract remaining RedirectedResources (+ rerouted Font/Manual) story bundles.
    for sid_str, bpath in sorted(redirected.items()):
        sid_int = int(sid_str)
        if sid_int in written_ids:
            continue
        try:
            extracted = extract_story_from_unity3d(bpath, sid_int)
        except Exception as exc:
            failed_bundles.append(f"{bpath.name}: {exc}")
            continue
        if extracted is not None:
            _write_timeline(sid_str, extracted)
        else:
            no_print.append(bpath.name)

    if format == "pack":
        write_story_pack(stories_out_dir / "timelines.pack", records)
    ordered_index = {k: story_index[k] for k in sorted(story_index.keys(), key=lambda x: int(x))}
    (stories_out_dir / "index.json").write_text(
        json.dumps(ordered_index, ensure_ascii=False, separators=(",", ":")),
        encoding="utf-8",
    )

    # Lean single-key story.json fallback dictionary (zero 4x variant duplication).
    story_dict: dict[str, str] = {}
    for k, v in corpus.home_guild_map.items():
        if (
            k
            and v
            and v.strip()
            and not has_unexpanded_backreferences(v)
            and not has_introduced_placeholders(k, v)
        ):
            story_dict[k] = v

    if story_fallback_mode in ("uncovered", "full"):
        for k, v in corpus.story_event_map.items():
            if (
                not k
                or not v
                or not v.strip()
                or has_unexpanded_backreferences(v)
                or has_introduced_placeholders(k, v)
            ):
                continue
            if story_fallback_mode == "uncovered":
                if normalize_story_newlines(k) in covered_jp or normalize_newlines(k) in covered_jp:
                    continue
            story_dict.setdefault(k, v)

    (out_dir / "story.json").write_text(
        json.dumps(story_dict, ensure_ascii=False, separators=(",", ":")),
        encoding="utf-8",
    )

    return StoryBuildResult(
        timeline_count=len(written_ids),
        story_dict_count=len(story_dict),
        covered_jp_lines=len(covered_jp),
        failed_bundles=failed_bundles,
        no_print=no_print,
    )
