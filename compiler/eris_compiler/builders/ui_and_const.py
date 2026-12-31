from __future__ import annotations

import json
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Optional

from eris_compiler.builders.assets import FontRegistry
from eris_compiler.guards import (
    COLLATION_TEXT_IDS,
    KANA_ROW_TEXT_IDS,
    has_unexpanded_backreferences,
    is_dynamic_ui_entry,
    is_short_or_kana_row,
    normalize_newlines,
    normalize_playername,
    validate_placeholder_parity,
)
from eris_compiler.xunity_parser import ParsedCorpus, RegexMatcher


@dataclass
class UiAndConstResult:
    const_text_count: int
    ui_path_count: int
    ui_path_entry_count: int
    text_settings_count: int
    text_id_overrides_applied: int
    wildcard_keys: set[str] = field(default_factory=set)
    preserved_credit_keys: list[str] = field(default_factory=list)
    font_warnings: list[str] = field(default_factory=list)


def build_const_text(
    dumped_const_text: dict[str, str],
    etext_id_names: Optional[dict[str, int]],
    corpus: ParsedCorpus,
    regex_matcher: RegexMatcher,
    out_dir: Path,
) -> tuple[int, set[str], int]:
    """Emit compact const_text.json and return (count, matched_jp_keys, text_id_overrides_applied)."""
    const_out: dict[str, str] = {}
    matched_jp: set[str] = set()
    overrides_applied = 0

    for tid_str, jp_val in dumped_const_text.items():
        try:
            tid = int(tid_str)
        except ValueError:
            continue
        if tid in COLLATION_TEXT_IDS or tid in KANA_ROW_TEXT_IDS:
            continue
        if not isinstance(jp_val, str) or not jp_val or is_short_or_kana_row(jp_val):
            continue
        tr = corpus.lookup(jp_val, primary_map=corpus.ui_map, regex_matcher=regex_matcher)
        if not tr or tr == jp_val or not tr.strip():
            continue
        if has_unexpanded_backreferences(tr) or not validate_placeholder_parity(jp_val, tr):
            continue
        const_out[str(tid)] = tr
        matched_jp.add(jp_val)

    if etext_id_names and corpus.text_id_overrides:
        for enum_name, tr_val in corpus.text_id_overrides.items():
            tid = etext_id_names.get(enum_name)
            if tid is None or tid in COLLATION_TEXT_IDS or tid in KANA_ROW_TEXT_IDS:
                continue
            source = dumped_const_text.get(str(tid))
            if dumped_const_text and not source:
                continue
            if source and (is_short_or_kana_row(source) or not validate_placeholder_parity(source, tr_val)):
                continue
            if tr_val and tr_val.strip() and not has_unexpanded_backreferences(tr_val):
                const_out[str(tid)] = tr_val
                overrides_applied += 1

    ordered = {k: const_out[k] for k in sorted(const_out.keys(), key=lambda x: int(x))}
    out_dir.mkdir(parents=True, exist_ok=True)
    (out_dir / "const_text.json").write_text(
        json.dumps(ordered, ensure_ascii=False, separators=(",", ":")),
        encoding="utf-8",
    )
    return len(ordered), matched_jp, overrides_applied


def build_ui_paths(
    dumped_ui_paths: Optional[dict[str, dict[str, str]]],
    matched_const_jp: set[str],
    corpus: ParsedCorpus,
    regex_matcher: RegexMatcher,
    out_dir: Path,
    wildcard_keys: Optional[set[str]] = None,
) -> tuple[int, int, list[str]]:
    """Emit compact ui_paths.json including global '*' fallback preserving all credit keys."""
    ui_out: dict[str, dict[str, str]] = {}
    total_entries = 0

    if isinstance(dumped_ui_paths, dict):
        for hpath, entries in sorted(dumped_ui_paths.items()):
            if not isinstance(entries, dict):
                continue
            path_dict: dict[str, str] = {}
            for jp_text, existing_en in entries.items():
                if is_dynamic_ui_entry(hpath, jp_text) or is_short_or_kana_row(jp_text):
                    continue
                if isinstance(existing_en, str) and existing_en.strip():
                    if has_unexpanded_backreferences(existing_en):
                        continue
                    if not validate_placeholder_parity(jp_text, existing_en):
                        continue
                    path_dict[jp_text] = existing_en
                    total_entries += 1
                    continue
                tr = corpus.lookup(jp_text, primary_map=corpus.ui_map, regex_matcher=regex_matcher)
                if not tr or tr == jp_text or not tr.strip():
                    continue
                if has_unexpanded_backreferences(tr) or not validate_placeholder_parity(jp_text, tr):
                    continue
                path_dict[jp_text] = tr
                total_entries += 1
            if path_dict:
                ui_out[hpath] = path_dict

    wildcard: dict[str, str] = {}
    preserved_credits: list[str] = []

    # Matching a ConstText ID adds an independent prefab route, even for
    # multiline labels found only in a story file or via a regex.
    candidates = dict(corpus.ui_map)
    for raw in sorted(matched_const_jp):
        jp = normalize_newlines(normalize_playername(raw))
        if jp not in candidates:
            tr = corpus.lookup(jp, regex_matcher=regex_matcher)
            if tr and tr != jp:
                candidates[jp] = tr
    for jp_k, tr_v in sorted(candidates.items()):
        is_credit = jp_k in corpus.credit_keys
        if not is_credit:
            if is_short_or_kana_row(jp_k) or is_dynamic_ui_entry("*", jp_k):
                continue
        if not tr_v or not tr_v.strip() or has_unexpanded_backreferences(tr_v):
            continue
        if not is_credit and not validate_placeholder_parity(jp_k, tr_v):
            continue
        wildcard[jp_k] = tr_v
        if is_credit:
            preserved_credits.append(jp_k)

    if wildcard:
        merged_wild = dict(ui_out.get("*", {}))
        existing_wild_count = len(merged_wild)
        merged_wild.update(wildcard)
        ui_out["*"] = {k: merged_wild[k] for k in sorted(merged_wild.keys())}
        total_entries += len(ui_out["*"]) - existing_wild_count

    out_dir.mkdir(parents=True, exist_ok=True)
    (out_dir / "ui_paths.json").write_text(
        json.dumps(ui_out, ensure_ascii=False, separators=(",", ":")),
        encoding="utf-8",
    )
    if wildcard_keys is not None:
        wildcard_keys.update(ui_out.get("*", {}))
    return len(ui_out), total_entries, preserved_credits


def build_text_settings(
    corpus: ParsedCorpus,
    font_registry: FontRegistry,
    default_font: str,
    out_dir: Path,
) -> tuple[int, list[str]]:
    """Emit pretty text_settings.json omitting unset 'overflow' and resolving exact font filenames."""
    warnings: list[str] = []

    global_rule: dict[str, Any] = {"font_size_scale": 1.0}
    if default_font:
        resolved_default = font_registry.resolve(default_font)
        if resolved_default:
            global_rule["font"] = resolved_default
        else:
            warnings.append(f"default_font '{default_font}' not found among compatible fonts; omitted from global")

    settings_out: dict[str, dict[str, Any]] = {
        "global": global_rule,
        "story_dialogue": {"font_size": 22, "spacing_y": 6},
        "story_name": {"font_size": 24},
    }

    all_paths = sorted(set(corpus.ui_resizer_rules.keys()) | set(corpus.ui_font_rules.keys()))
    for path in all_paths:
        rule: dict[str, Any] = dict(corpus.ui_resizer_rules.get(path, {}))
        raw_font = corpus.ui_font_rules.get(path)
        if raw_font:
            resolved_font = font_registry.resolve(raw_font)
            if resolved_font:
                rule["font"] = resolved_font
            else:
                warnings.append(
                    f"text_settings rule '{path}' references unavailable/skipped font '{raw_font}'; font field omitted"
                )
        # Never emit empty overflow string (runtime strtol("") -> 0 = ShrinkContent).
        if rule.get("overflow") == "":
            rule.pop("overflow", None)
        if rule:
            settings_out[path] = rule

    # Only complete the two missing WidgetOff states when all three authored
    # siblings agree. Preserve any upstream state-specific override.
    shop = "_Game/UI Root/ViewsArea/View/ViewShop/Main/"
    for tab in ("ExEquipmentShopTab/TabButton_7", "ConnectShopTab/TabButton_8"):
        stem = f"SlideRight/AnchorRight/TabPos/PartsShopTab04/{tab}/State_"
        normal, active = stem + "Normal/Label", stem + "Active/Label"
        rule = settings_out.get(shop + normal)
        if (rule and "font_size" in rule and rule == settings_out.get(shop + active)
                and rule == settings_out.get(shop + "WidgetOff/" + normal)):
            settings_out.setdefault(shop + "WidgetOff/" + active, dict(rule))

    out_dir.mkdir(parents=True, exist_ok=True)
    (out_dir / "text_settings.json").write_text(
        json.dumps(settings_out, ensure_ascii=False, indent=2) + "\n",
        encoding="utf-8",
    )
    return len(settings_out), warnings


def build_ui_and_const(
    dumps_dir: Optional[Path],
    corpus: ParsedCorpus,
    regex_matcher: RegexMatcher,
    font_registry: FontRegistry,
    default_font: str,
    out_dir: Path,
) -> UiAndConstResult:
    dumped_const: dict[str, str] = {}
    dumped_ui: Optional[dict[str, dict[str, str]]] = None
    etext_names: Optional[dict[str, int]] = None

    if dumps_dir and dumps_dir.is_dir():
        ct_path = dumps_dir / "dumped_const_text.json"
        if ct_path.is_file():
            loaded = json.loads(ct_path.read_text(encoding="utf-8"))
            if isinstance(loaded, dict):
                dumped_const = loaded
        ui_path = dumps_dir / "dumped_ui_paths.json"
        if ui_path.is_file():
            loaded_ui = json.loads(ui_path.read_text(encoding="utf-8"))
            if isinstance(loaded_ui, dict):
                dumped_ui = loaded_ui
        et_path = dumps_dir / "etext_id_names.json"
        if et_path.is_file():
            loaded_et = json.loads(et_path.read_text(encoding="utf-8"))
            if isinstance(loaded_et, dict):
                etext_names = {str(k): int(v) for k, v in loaded_et.items()}

    ct_count, matched_jp, overrides = build_const_text(
        dumped_const, etext_names, corpus, regex_matcher, out_dir
    )
    wildcard_keys: set[str] = set()
    ui_paths, ui_entries, credits = build_ui_paths(
        dumped_ui, matched_jp, corpus, regex_matcher, out_dir, wildcard_keys
    )
    ts_count, font_warnings = build_text_settings(corpus, font_registry, default_font, out_dir)

    return UiAndConstResult(
        const_text_count=ct_count,
        ui_path_count=ui_paths,
        ui_path_entry_count=ui_entries,
        text_settings_count=ts_count,
        text_id_overrides_applied=overrides,
        wildcard_keys=wildcard_keys,
        preserved_credit_keys=credits,
        font_warnings=font_warnings,
    )
