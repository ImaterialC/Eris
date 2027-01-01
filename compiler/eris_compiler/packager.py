from __future__ import annotations

import datetime
import hashlib
import json
import logging
import shutil
import zipfile
from http.client import HTTPException
from pathlib import Path
from typing import Any, Optional

from eris_compiler import __version__
from eris_compiler import master_deobfuscator as master
from eris_compiler.builders.assets import build_bundles, build_fonts
from eris_compiler.builders.master import build_master
from eris_compiler.builders.stories import _collect_story_bundles, build_stories
from eris_compiler.builders.textures import build_textures, build_texture_index
from eris_compiler.builders.dynamic import build_dynamic
from eris_compiler.builders.ui_and_const import build_ui_and_const
from eris_compiler.config import BuildOptions, detect_git_commit, resolve_translation_root
from eris_compiler.extractors import (
    extract_const_text_bundle,
    extract_master_details,
    fetch_const_text_cdn,
    fetch_master_db,
    is_sqlite_file,
    load_master_queries,
)
from eris_compiler.xunity_parser import parse_translation_corpus


_FIXED_ZIP_DATE = (2026, 1, 1, 0, 0, 0)


def _sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def _sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as fp:
        for chunk in iter(lambda: fp.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def _collect_checksums(root_dir: Path, exclude_names: set[str]) -> dict[str, str]:
    checksums: dict[str, str] = {}
    if not root_dir.is_dir():
        return checksums
    for path in sorted(root_dir.rglob("*"), key=lambda p: p.relative_to(root_dir).as_posix()):
        if not path.is_file():
            continue
        rel = path.relative_to(root_dir).as_posix()
        if rel in exclude_names:
            continue
        checksums[rel] = _sha256_file(path)
    return checksums


def _write_deterministic_zip(source_dir: Path, zip_path: Path) -> tuple[int, str, int]:
    """Create deterministic ZIP extracting directly into <ErisDir>/translations/ (no wrapper dir)."""
    files = sorted(
        (p for p in source_dir.rglob("*") if p.is_file()),
        key=lambda p: p.relative_to(source_dir).as_posix(),
    )
    zip_path.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(zip_path, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
        for fpath in files:
            arcname = fpath.relative_to(source_dir).as_posix()
            info = zipfile.ZipInfo(arcname, date_time=_FIXED_ZIP_DATE)
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = 0o100644 << 16
            zf.writestr(info, fpath.read_bytes())

    size_bytes = zip_path.stat().st_size
    return size_bytes, _sha256_file(zip_path), len(files)


def _load_dumped_master(opts: BuildOptions, queries: dict[str, Any], baseline: set[str]):
    cache_root = opts.cache_dir or (opts.out_dir / ".cache")
    if opts.extra_master_anchors:
        master.read_catalog(opts.extra_master_anchors)
    if opts.master_db_path:
        path = opts.master_db_path
        source = f"local_db:{path.name}"
    elif opts.dumps_dir and (opts.dumps_dir / "dumped_master.json").is_file():
        loaded = master.load(opts.dumps_dir / "dumped_master.json")
        if not isinstance(loaded, dict):
            raise ValueError("Invalid MasterDB dump")
        logging.warning("Legacy dump has no physical provenance. Rotation discovery requires a DB.")
        aliases = {t: master.entry(n, flag) for t, (n, flag, _) in master.definitions(queries).items()
                   if t not in baseline}
        return master.MasterExtractionResult(loaded, aliases, {"legacy_dump": True}), "dumps_dir:dumped_master.json"
    elif opts.fetch_master_db:
        path = cache_root / "master_jp.db"
        source = f"fetched_db:{opts.master_db_url}"
        try:
            fetch_master_db(opts.master_db_url, path)
        except (OSError, HTTPException, ValueError):
            if not is_sqlite_file(path):
                raise
            source = "cached_db:master_jp.db"
    else:
        return master.MasterExtractionResult({}, {}, {}), "none"

    result = extract_master_details(path, queries, opts.extra_master_anchors)
    if not result.dumped_master:
        raise RuntimeError(f"Master DB from '{source}' yielded 0 translatable tables. "
                           f"Check schema and catalog. {json.dumps(result.diagnostics)}")
    return result, source


def _ensure_const_text_dump(opts: BuildOptions, evidence: dict[str, Any]) -> tuple[Optional[Path], str]:
    """Ensure dumped_const_text.json is available when explicitly supplied/fetched, otherwise use no dump."""
    cache_root = opts.cache_dir or (opts.out_dir / ".cache")
    if opts.const_text_bundle and opts.const_text_bundle.is_file():
        out_json = cache_root / "dumped_const_text.json"
        extract_const_text_bundle(opts.const_text_bundle, out_json)
        return out_json, f"local_bundle:{opts.const_text_bundle.name}"

    if opts.dumps_dir and (opts.dumps_dir / "dumped_const_text.json").is_file():
        return opts.dumps_dir / "dumped_const_text.json", "dumps_dir:dumped_const_text.json"

    if opts.fetch_const_text:
        dumps = {}
        version = opts.truth_version
        if version and not (version.isascii() and version.isdigit()):
            raise ValueError("Invalid ConstText TruthVersion")
        for platform in ("Windows", "Android"):
            source: dict[str, str] = {}
            dest = cache_root / "const_text" / (version or "latest") / platform / "consttext_consttext.unity3d"
            fetched = fetch_const_text_cdn(
                dest, truth_version=version, truth_version_url=opts.truth_version_url,
                platform=platform, provenance=source,
            )
            if not fetched:
                raise ValueError(f"Fresh {platform} ConstText bundle required for --fetch-const-text")
            version = source["truth_version"]
            evidence[platform] = source
            dumps[platform] = extract_const_text_bundle(fetched)
        if not dumps["Windows"] or dumps["Windows"] != dumps["Android"]:
            raise ValueError("ConstText localizable IDs or source strings differ across platforms")
        cached_json = cache_root / "const_text" / version / evidence["Windows"]["bundle_sha256"] / "dumped_const_text.json"
        cached_json.parent.mkdir(parents=True, exist_ok=True)
        cached_json.write_text(json.dumps(dumps["Windows"], ensure_ascii=False), encoding="utf-8")
        return cached_json, "fetched_cdn"

    return None, "none"


def _copy_effective_dumps_dir(
    orig_dumps_dir: Optional[Path],
    const_text_json: Optional[Path],
    staging_dumps: Path,
) -> Optional[Path]:
    if orig_dumps_dir is None and const_text_json is None:
        return None
    if const_text_json is None:
        return orig_dumps_dir
    if orig_dumps_dir and (orig_dumps_dir / "dumped_const_text.json") == const_text_json:
        return orig_dumps_dir

    staging_dumps.mkdir(parents=True, exist_ok=True)
    if orig_dumps_dir and orig_dumps_dir.is_dir():
        for name in ("dumped_ui_paths.json", "etext_id_names.json"):
            src = orig_dumps_dir / name
            if src.is_file():
                shutil.copy2(src, staging_dumps / name)
        src_stories = orig_dumps_dir / "dumped_stories"
        if src_stories.is_dir():
            shutil.copytree(src_stories, staging_dumps / "dumped_stories", dirs_exist_ok=True)
    shutil.copy2(const_text_json, staging_dumps / "dumped_const_text.json")
    return staging_dumps


def build_pack(
    opts: BuildOptions,
    *,
    verify_font_objects: bool = True,
) -> dict[str, Any]:
    """Compile an Eris translation pack into opts.out_dir (outer eris-pack.json + tier ZIPs + build-report.json)."""
    if opts.jp_donor is not None and opts.stamp_archives:
        raise ValueError(
            "--jp-donor cannot be combined with --stamp-archives "
            "(local proprietary JP donor builds are not releasable)"
        )
    en_root = resolve_translation_root(opts.retl_dir, opts.profile.translation_subpath)
    upstream_commit = detect_git_commit(opts.retl_dir)
    now_utc = datetime.datetime.now(datetime.timezone.utc)
    generated_at = now_utc.strftime("%Y-%m-%dT%H:%M:%SZ")
    short_commit = upstream_commit[:7] if upstream_commit != "unknown" else "local"
    pack_version = opts.version_override or f"{now_utc.strftime('%Y.%m.%d')}+{short_commit}"

    out_dir = opts.out_dir.resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    staging = out_dir / ".staging"
    if staging.is_dir():
        shutil.rmtree(staging)
    core_dir = staging / "core"
    tex_stage_dir = staging / "textures_tier"
    core_dir.mkdir(parents=True, exist_ok=True)

    try:
        # 1. Parse XUnity corpus (zero credit-stripping).
        corpus = parse_translation_corpus(en_root, exclude_text_dirs=opts.profile.exclude_text_dirs)
        regex_matcher = corpus.build_regex_matcher()
        const_regex_matcher = corpus.build_const_regex_matcher()

        # Collect BMP kanji observed in EN translations for ExtraBold's compact subset.
        corpus_extra_kanji: set[int] = set()
        for val in corpus.global_map.values():
            for ch in val:
                cp = ord(ch)
                if 0x4E00 <= cp <= 0x9FFF:
                    corpus_extra_kanji.add(cp)
        for rule in corpus.regex_rules:
            for ch in rule.replacement:
                cp = ord(ch)
                if 0x4E00 <= cp <= 0x9FFF:
                    corpus_extra_kanji.add(cp)

        # 2. Load Master queries and optional dumps.
        queries, baseline_hashes = load_master_queries(opts.extra_master_queries)
        extraction, master_source = _load_dumped_master(opts, queries, baseline_hashes)
        evidence: dict[str, Any] = {}
        const_json_path, const_source = _ensure_const_text_dump(opts, evidence)
        effective_dumps = _copy_effective_dumps_dir(
            opts.dumps_dir, const_json_path, staging / "dumps"
        )

        # 3. Audit fonts & stage data bundles.
        cache_root = opts.cache_dir or (out_dir / ".cache")
        fonts_res = build_fonts(
            en_root,
            core_dir,
            target_unity_major=opts.profile.target_unity_major,
            verify_font_objects=verify_font_objects,
            donor_fonts_dir=opts.donor_fonts_dir,
            cache_dir=cache_root,
            fetch_font_donors=opts.fetch_font_donors,
            jp_donor=opts.jp_donor,
            corpus_extra_kanji=corpus_extra_kanji,
        )
        story_sources = _collect_story_bundles(en_root, fonts_res.rerouted_story_bundles)
        bundles_res = build_bundles(
            en_root,
            core_dir,
            passthrough_story_bundles=opts.passthrough_story_bundles,
            story_sources=story_sources,
        )

        # 4. Build MasterDB, Stories, UI/ConstText/TextSettings.
        master_res = build_master(
            extraction.dumped_master, extraction.resolved_hashes, baseline_hashes, corpus, regex_matcher, core_dir
        )
        ui_res = build_ui_and_const(
            effective_dumps,
            corpus,
            regex_matcher,
            fonts_res.registry,
            opts.profile.default_font,
            core_dir,
            const_regex_matcher=const_regex_matcher,
        )

        story_res = build_stories(
            en_root,
            effective_dumps,
            corpus,
            regex_matcher,
            fonts_res.rerouted_story_bundles,
            opts.effective_story_fallback_mode,
            core_dir,
            story_sources=story_sources,
            wildcard_keys=ui_res.wildcard_keys,
            format=opts.story_timelines_format,
        )

        # 5. Optional Textures tier.
        tex_counts = {"atlas_pngs": 0, "atlas_jsons": 0, "texture2d": 0}
        tex_dedup: list[dict[str, Any]] = []
        tex_quarantined: list[dict[str, Any]] = []
        tex_skipped: list[str] = []
        has_textures_tier = False
        regex_audit: dict[str, Any] = {}
        dynamic = build_dynamic(en_root, core_dir, corpus, regex_audit)
        scope_report = {}
        indexed = not opts.skip_textures and upstream_commit != "unknown" and not opts.effective_texture_test_mode
        if indexed:
            tex_counts = build_texture_index(en_root, core_dir, opts.profile, upstream_commit,
                                             tex_stage_dir if opts.emit_textures_zip else None,
                                             options=opts, report=scope_report)
            has_textures_tier = opts.emit_textures_zip and bool(scope_report["full_count"])
        elif not opts.skip_textures:  # Legacy local fixtures and explicit test profiles.
            tex_stage_dir.mkdir(parents=True, exist_ok=True)
            tex_res = build_textures(
                en_root,
                tex_stage_dir,
                opts.profile,
                collision_policy=opts.effective_texture_collision_policy,
                include_alpha_dir=opts.include_alpha_dir,
                include_atlas_stems=opts.effective_include_atlas_stems,
                include_texture_dirs=opts.effective_include_texture_dirs,
            )
            tex_counts = {
                "atlas_pngs": tex_res.atlas_png_count,
                "atlas_jsons": tex_res.atlas_json_count,
                "texture2d": tex_res.texture2d_count,
            }
            tex_dedup = tex_res.deduplicated_textures
            tex_quarantined = tex_res.quarantined_ambiguous_textures
            tex_skipped = tex_res.skipped_files
            has_textures_tier = (tex_stage_dir / "textures").is_dir() and any(
                p.is_file() for p in (tex_stage_dir / "textures").rglob("*")
            )

        # 6. Build shared manifest metadata.
        counts = {
            "master_tables": master_res.table_count,
            "master_entries": master_res.entry_count,
            "const_text": ui_res.const_text_count,
            "ui_paths": ui_res.ui_path_count,
            "ui_path_entries": ui_res.ui_path_entry_count,
            "story_dict": story_res.story_dict_count,
            "stories": story_res.timeline_count,
            "text_settings": ui_res.text_settings_count,
            "fonts": len(fonts_res.included_fonts),
            "bundles": len(bundles_res.staged_bundles),
            **tex_counts,
            **dynamic,
        }

        android_story_bundles = sum(
            1 for b in bundles_res.staged_bundles if b.startswith("story_bundles/android/")
        )
        resolved_truth_version = opts.truth_version
        if not resolved_truth_version:
            for plat in ("Android", "Windows"):
                meta = evidence.get(plat)
                if isinstance(meta, dict) and meta.get("truth_version"):
                    resolved_truth_version = str(meta["truth_version"])
                    break

        capabilities: dict[str, Any] = {
            "textures_index": indexed,
            "ui_regex": bool(dynamic["ui_regex"]),
            "unit_aliases": bool(dynamic["unit_aliases"]),
            "android_story_bundles": android_story_bundles,
            "full_stories": bool(opts.passthrough_story_bundles and android_story_bundles > 0),
            "composite_fonts": fonts_res.composite_fonts,
        }
        if fonts_res.proprietary_local_font:
            capabilities["proprietary_local_font"] = True
        if opts.story_timelines_format == "pack":
            capabilities.update(
                story_timelines_pack=True,
                story_timelines_sha256=_sha256_file(core_dir / "stories" / "timelines.pack"),
            )
        if indexed:
            capabilities.update(texture_discovery_complete=scope_report["discovery"]["complete"],
                                scoped_textures=True, scoped_texture_sha256=scope_report["sha256"],
                                scoped_texture_count=scope_report["full_count"])
        if resolved_truth_version:
            capabilities["truth_version"] = str(resolved_truth_version)
        if opts.compiler_sha:
            capabilities["compiler_sha"] = str(opts.compiler_sha)

        base_manifest: dict[str, Any] = {
            "schema_version": 1,
            "id": opts.profile.id,
            "name": opts.profile.name,
            "language": opts.profile.language,
            "language_name": opts.profile.language_name or opts.profile.language,
            "version": pack_version,
            "author": opts.profile.author,
            "license": opts.profile.license,
            "credits": list(opts.profile.credits),
            "upstream_repo": opts.profile.upstream_repo,
            "upstream_commit": upstream_commit,
            "min_runtime_version": opts.profile.min_runtime_version,
            "target_game": {
                "package": opts.profile.target_game_package,
                "unity_major": opts.profile.target_unity_major,
            },
            "generated_at": generated_at,
            "counts": counts,
            "capabilities": capabilities,
        }

        # 7. Finalize core tier checksums & embedded manifest (anti-cycle: omits tiers).
        core_checksums_name = "pack-checksums.core.json"
        core_checksums = _collect_checksums(core_dir, {"eris-pack.json", core_checksums_name})
        (core_dir / core_checksums_name).write_text(
            json.dumps(core_checksums, ensure_ascii=False, separators=(",", ":")),
            encoding="utf-8",
        )
        embedded_manifest = dict(base_manifest)
        embedded_manifest["embedded"] = True
        embedded_manifest["checksums_file"] = core_checksums_name
        (core_dir / "eris-pack.json").write_text(
            json.dumps(embedded_manifest, ensure_ascii=False, indent=2) + "\n",
            encoding="utf-8",
        )

        lang_slug = opts.profile.language.lower()
        core_zip_name = f"eris-pack-{lang_slug}-core.zip"
        core_zip_path = out_dir / core_zip_name
        core_size, core_sha, core_files = _write_deterministic_zip(core_dir, core_zip_path)
        if opts.stamp_archives:
            core_zip_name = f"eris-pack-{lang_slug}-core-{core_sha[:8]}.zip"
            stamped_core = out_dir / core_zip_name
            if stamped_core.exists():
                stamped_core.unlink()
            core_zip_path.rename(stamped_core)

        tiers: dict[str, Any] = {
            "core": {
                "archive": core_zip_name,
                "size_bytes": core_size,
                "sha256": core_sha,
                "required": True,
                "file_count": core_files,
                "checksums_file": core_checksums_name,
            }
        }

        if has_textures_tier:
            tex_checksums_name = "pack-checksums.textures.json"
            tex_checksums = _collect_checksums(tex_stage_dir, {tex_checksums_name})
            (tex_stage_dir / tex_checksums_name).write_text(
                json.dumps(tex_checksums, ensure_ascii=False, separators=(",", ":")),
                encoding="utf-8",
            )
            tex_zip_name = f"eris-pack-{lang_slug}-textures.zip"
            tex_zip_path = out_dir / tex_zip_name
            tex_size, tex_sha, tex_files = _write_deterministic_zip(
                tex_stage_dir, tex_zip_path
            )
            if opts.stamp_archives:
                tex_zip_name = f"eris-pack-{lang_slug}-textures-{tex_sha[:8]}.zip"
                stamped_tex = out_dir / tex_zip_name
                if stamped_tex.exists():
                    stamped_tex.unlink()
                tex_zip_path.rename(stamped_tex)
            tiers["textures"] = {
                "archive": tex_zip_name,
                "size_bytes": tex_size,
                "sha256": tex_sha,
                "required": False,
                "file_count": tex_files,
                "checksums_file": tex_checksums_name,
            }

        # 8. Write authoritative outer eris-pack.json.
        outer_manifest = dict(base_manifest)
        outer_manifest["tiers"] = tiers
        (out_dir / "eris-pack.json").write_text(
            json.dumps(outer_manifest, ensure_ascii=False, indent=2) + "\n",
            encoding="utf-8",
        )

        # 9. Optional unpacked mirror for local testing & Pack CI C++ contract parity.
        if opts.emit_unpacked is not None:
            unpacked_root = opts.emit_unpacked.resolve()
            unpacked_trans = unpacked_root / "translations"
            if unpacked_trans.is_dir():
                shutil.rmtree(unpacked_trans)
            unpacked_trans.mkdir(parents=True, exist_ok=True)
            shutil.copytree(core_dir, unpacked_trans, dirs_exist_ok=True)
            if has_textures_tier:
                shutil.copytree(tex_stage_dir, unpacked_trans, dirs_exist_ok=True)
            shutil.copy2(out_dir / "eris-pack.json", unpacked_trans / "eris-pack.json")

        # 10. Write deterministic build-report.json.
        report: dict[str, Any] = {
            "compiler_version": __version__,
            "generated_at": generated_at,
            "pack_version": pack_version,
            "upstream_repo": opts.profile.upstream_repo,
            "upstream_commit": upstream_commit,
            "sources": {
                "master_db": master_source,
                "const_text": const_source,
                "const_text_cdn": evidence,
                "story_fallback_mode": opts.effective_story_fallback_mode,
                "texture_collision_policy": opts.effective_texture_collision_policy,
                "texture_test_mode": opts.effective_texture_test_mode,
                "include_atlas_stems": opts.effective_include_atlas_stems,
                "include_texture_dirs": opts.effective_include_texture_dirs,
            },
            "counts": counts,
            "capabilities": capabilities,
            "master_extraction": dict(extraction.diagnostics, source=master_source),
            "delta_master_tables": master_res.delta_table_count,
            "included_fonts": fonts_res.included_fonts,
            "skipped_fonts": fonts_res.skipped_fonts,
            "composite_fonts": fonts_res.composite_status,
            "composite_font_details": fonts_res.composite_details,
            "dropped_resizer_rules": corpus.dropped_resizer_rules,
            "rerouted_font_dir_stories": [p.name for p in fonts_res.rerouted_story_bundles],
            "staged_bundles_count": len(bundles_res.staged_bundles),
            "skipped_bundles": bundles_res.skipped_bundles,
            "deduplicated_bundles": bundles_res.deduplicated_bundles,
            "numeric_story_targets": bundles_res.targets,
            "no_print_stories": story_res.no_print,
            "failed_story_bundles": story_res.failed_bundles,
            "covered_jp_story_lines": story_res.covered_jp_lines,
            "text_id_overrides_applied": ui_res.text_id_overrides_applied,
            "preserved_credit_keys": ui_res.preserved_credit_keys,
            "font_warnings": ui_res.font_warnings,
            "texture_scopes": scope_report,
            "deduplicated_textures": tex_dedup,
            "quarantined_ambiguous_textures": tex_quarantined,
            "skipped_text_files": corpus.skipped_files,
            "skipped_texture_files_count": len(tex_skipped),
            "ui_regex_audit": regex_audit,
            "literal_conflicts": [
                dict(jp_key=key, winner_file=winner, loser_file=loser, count=count)
                for (key, winner, loser), count in sorted(corpus.conflicts.items())
            ],
            "regex_rules_loaded": len(corpus.regex_rules),
            "regex_compile_errors": corpus.regex_compile_errors,
        }
        (out_dir / "build-report.json").write_text(
            json.dumps(report, ensure_ascii=False, indent=2) + "\n",
            encoding="utf-8",
        )
        return report
    finally:
        if staging.is_dir():
            shutil.rmtree(staging, ignore_errors=True)
