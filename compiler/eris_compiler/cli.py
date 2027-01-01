from __future__ import annotations

import argparse
import json
import logging
import sys
from pathlib import Path
from typing import Optional

from eris_compiler.config import (
    DEFAULT_MASTER_DB_URL,
    DEFAULT_TRUTH_VERSION_URL,
    BuildOptions,
    PackProfile,
)
from eris_compiler.extractors import (
    extract_const_text_bundle,
    extract_master_details,
    load_master_queries,
)
from eris_compiler.master_deobfuscator import generate_master_anchors
from eris_compiler.packager import build_pack
from eris_compiler.validator import validate_pack


def _build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="eris-compile",
        description="Clean-sheet offline translation pack compiler for Project Eris.",
    )
    sub = parser.add_subparsers(dest="command", required=True)

    p_build = sub.add_parser("build", help="Compile a translation pack and tiered ZIP archives")
    refresh = sub.add_parser("refresh-texture-catalog")
    for parser_ in (refresh, p_build):
        parser_.add_argument("--texture-catalog", type=Path)
        parser_.add_argument("--cdn-dir", type=Path)
        parser_.add_argument("--fetch-cdn-texture-scopes", action="store_true")
    refresh.add_argument("--retl-dir", type=Path, required=True)
    refresh.add_argument("--truth-version", required=True)
    refresh.add_argument("--platform", choices=["Android", "Windows"], default="Android")
    refresh.add_argument("--cache-dir", type=Path, default=Path(".cache"))
    refresh.add_argument("--kyouka-bundles-json", type=Path)
    refresh.add_argument("--out", type=Path, required=True)
    p_build.add_argument("--profile", required=True, type=Path, help="Path to pack profile JSON")
    p_build.add_argument("--retl-dir", required=True, type=Path, help="Path to upstream translation checkout")
    p_build.add_argument("--out", required=True, type=Path, help="Output directory for eris-pack.json & ZIPs")
    p_build.add_argument("--dumps-dir", type=Path, default=None, help="Optional directory containing JP dumps")
    p_build.add_argument("--master-db", type=Path, default=None, help="Optional local master_jp.db path")
    p_build.add_argument("--fetch-master-db", action="store_true", help="Opt-in download of master_jp.db")
    p_build.add_argument("--master-db-url", default=DEFAULT_MASTER_DB_URL, help="Master DB download URL")
    p_build.add_argument("--const-text-bundle", type=Path, default=None, help="Optional local consttext bundle")
    p_build.add_argument("--fetch-const-text", action="store_true", help="Opt-in non-fatal CDN consttext fetch")
    p_build.add_argument("--truth-version", default=None, help="Optional TruthVersion for --fetch-const-text")
    p_build.add_argument(
        "--truth-version-url",
        default=DEFAULT_TRUTH_VERSION_URL,
        help="Optional TruthVersion JSON URL for --fetch-const-text",
    )
    p_build.add_argument("--extra-master-queries", type=Path, default=None, help="Optional extra table queries JSON")
    p_build.add_argument(
        "--story-fallback-mode",
        choices=("uncovered", "compact", "full"),
        default=None,
        help="Override profile story_fallback_mode",
    )
    p_build.add_argument(
        "--texture-collision-policy",
        choices=("skip-ambiguous", "latest"),
        default=None,
        help="Override profile texture_collision_policy",
    )
    p_build.add_argument("--include-alpha-dir", action="store_true", help="Include Other/Alpha/ helper images")
    p_build.add_argument("--story-timelines-format", choices=("loose", "pack"), default="loose")
    p_build.add_argument(
        "--passthrough-story-bundles",
        action="store_true",
        help="Also copy storydata_<id>.unity3d into story_bundles/android/ for target 13, retaining JSON",
    )
    p_build.add_argument("--emit-textures-zip", action="store_true", help="Also package indexed images for offline import")
    p_build.add_argument("--skip-textures", action="store_true", help="Omit the texture index, atlas metadata and optional textures ZIP")
    p_build.add_argument(
        "--full-textures",
        action="store_true",
        help="Include all textures, ignoring profile texture_test_mode (for official release builds)",
    )
    p_build.add_argument("--version", default=None, help="Override pack version string")
    p_build.add_argument("--cache-dir", type=Path, default=None, help="Cache directory for opt-in downloads")
    p_build.add_argument("--emit-unpacked", type=Path, default=None, help="Emit extracted <dir>/translations/ tree")
    p_build.add_argument(
        "--compiler-sha",
        default=None,
        help="Optional compiler/specs tree hash recorded in capabilities.compiler_sha",
    )
    p_build.add_argument(
        "--stamp-archives",
        action="store_true",
        help="Append 8-char SHA-256 suffix to tier ZIP filenames for race-free rolling releases",
    )
    p_build.add_argument(
        "--no-verify-font-objects",
        action="store_true",
        help="Skip UnityPy Font asset check (header-only stubs/tests only)",
    )
    p_build.add_argument(
        "--donor-fonts-dir",
        type=Path,
        default=None,
        help="Directory containing pinned OFL donor TTFs for composite font compilation",
    )
    p_build.add_argument(
        "--fetch-font-donors",
        action="store_true",
        help="Opt-in download of pinned OFL donor TTFs into --cache-dir for composite fonts",
    )
    p_build.add_argument(
        "--jp-donor",
        type=Path,
        default=None,
        help="Local JP donor TTF/OTF override (e.g. FOT-HummingStd-D.otf); blocked with --stamp-archives",
    )

    p_master = sub.add_parser("extract-master", help="Extract JP cells from SQLite master_jp.db")
    refresh = sub.add_parser("refresh-master-anchors", help="Generate hashed MasterDB catalog")
    refresh.add_argument("--db", type=Path, required=True)
    refresh.add_argument("--out", type=Path, required=True)
    refresh.add_argument("--extra-master-queries", type=Path)
    for command_parser in (p_build, p_master):
        command_parser.add_argument("--extra-master-anchors", type=Path, help="Supplemental MasterDB anchor catalog")
    p_master.add_argument("--db", required=True, type=Path, help="Path to master_jp.db")
    p_master.add_argument("--out", required=True, type=Path, help="Output dumped_master.json path")
    p_master.add_argument("--extra-queries", type=Path, default=None, help="Optional extra master queries JSON")

    p_const = sub.add_parser("extract-const-text", help="Extract JP entries from consttext_consttext.unity3d")
    p_const.add_argument("--bundle", required=True, type=Path, help="Path to consttext bundle")
    p_const.add_argument("--out", required=True, type=Path, help="Output dumped_const_text.json path")

    p_val = sub.add_parser("validate-pack", help="Strictly validate an Eris pack output directory")
    p_val.add_argument("pack_dir", type=Path, help="Directory containing eris-pack.json and tier ZIPs")
    p_val.add_argument("--schema", type=Path, default=None, help="Path to eris-pack.schema.json")
    p_val.add_argument("--no-require-credits", action="store_true", help="Skip credit presence check")
    p_val.add_argument(
        "--verify-font-objects",
        action="store_true",
        help="Verify each staged font bundle contains a Unity Font object via UnityPy",
    )

    return parser


def main(argv: Optional[list[str]] = None) -> int:
    logging.basicConfig(level=logging.INFO, format="%(asctime)s [%(levelname)s] %(message)s")
    parser = _build_parser()
    args = parser.parse_args(argv)

    if args.command == "refresh-texture-catalog":
        from eris_compiler.cdn_texture_catalog import build_catalog_from_cdn, save_catalog
        if not args.cdn_dir and not args.fetch_cdn_texture_scopes:
            parser.error("Supply --cdn-dir or opt into live discovery")
        seeds = json.loads(args.kyouka_bundles_json.read_bytes()) if args.kyouka_bundles_json else []
        if isinstance(seeds, dict):
            seeds = seeds.get("bundles", seeds)
        paths = {entry if isinstance(entry, str) else entry["path"] for entry in seeds}
        _, catalog, stats = build_catalog_from_cdn(
            args.retl_dir / "src/BepInEx/Translation/en", args.texture_catalog, args.cdn_dir,
            args.truth_version, args.cache_dir, args.fetch_cdn_texture_scopes, args.platform, paths)
        print(json.dumps(stats, sort_keys=True))
        if stats["required"]:
            return 1
        save_catalog(args.out, catalog)
        return 0

    if args.command == "build":
        if args.jp_donor is not None and args.stamp_archives:
            parser.error(
                "--jp-donor cannot be combined with --stamp-archives "
                "(local proprietary JP donor builds are not releasable)"
            )
        profile = PackProfile.from_json_file(args.profile)
        opts = BuildOptions(
            retl_dir=args.retl_dir,
            out_dir=args.out,
            profile=profile,
            dumps_dir=args.dumps_dir,
            master_db_path=args.master_db,
            fetch_master_db=args.fetch_master_db,
            master_db_url=args.master_db_url,
            const_text_bundle=args.const_text_bundle,
            fetch_const_text=args.fetch_const_text,
            truth_version=args.truth_version,
            truth_version_url=args.truth_version_url,
            extra_master_anchors=args.extra_master_anchors,
            extra_master_queries=args.extra_master_queries,
            story_fallback_mode=args.story_fallback_mode,
            texture_collision_policy=args.texture_collision_policy,
            include_alpha_dir=args.include_alpha_dir,
            passthrough_story_bundles=args.passthrough_story_bundles,
            story_timelines_format=args.story_timelines_format,
            skip_textures=args.skip_textures,
            texture_catalog=args.texture_catalog, cdn_dir=args.cdn_dir,
            fetch_cdn_texture_scopes=args.fetch_cdn_texture_scopes,
            emit_textures_zip=args.emit_textures_zip,
            full_textures=args.full_textures,
            version_override=args.version,
            cache_dir=args.cache_dir,
            emit_unpacked=args.emit_unpacked,
            compiler_sha=args.compiler_sha,
            stamp_archives=args.stamp_archives,
            donor_fonts_dir=args.donor_fonts_dir,
            fetch_font_donors=args.fetch_font_donors,
            jp_donor=args.jp_donor,
        )
        report = build_pack(opts, verify_font_objects=not args.no_verify_font_objects)
        print(
            f"[OK] Built pack '{profile.id}' v{report['pack_version']} "
            f"(master={report['counts']['master_entries']}, const={report['counts']['const_text']}, "
            f"ui={report['counts']['ui_path_entries']}, stories={report['counts']['stories']}, "
            f"story_dict={report['counts']['story_dict']}, fonts={report['counts']['fonts']}, "
            f"bundles={report['counts']['bundles']}, tex2d={report['counts']['texture2d']})"
        )
        return 0

    if args.command == "refresh-master-anchors":
        print(json.dumps(generate_master_anchors(args.db, args.out, args.extra_master_queries)))
        return 0

    if args.command == "extract-master":
        queries, _ = load_master_queries(args.extra_queries)
        result = extract_master_details(args.db, queries, args.extra_master_anchors, args.out)
        print(json.dumps(result.diagnostics, sort_keys=True))
        data = result.dumped_master
        print(f"[OK] Extracted {len(data)} tables -> {args.out}")
        return 0

    if args.command == "extract-const-text":
        data = extract_const_text_bundle(args.bundle, out_json=args.out)
        print(f"[OK] Extracted {len(data)} const_text entries -> {args.out}")
        return 0

    if args.command == "validate-pack":
        errors = validate_pack(
            args.pack_dir,
            schema_path=args.schema,
            require_credits=not args.no_require_credits,
            verify_font_objects=args.verify_font_objects,
        )
        if errors:
            for err in errors:
                print(f"[FAIL] {err}", file=sys.stderr)
            return 1
        print(f"[PASS] Pack validation succeeded: {args.pack_dir}")
        return 0

    parser.error(f"Unknown command: {args.command}")
    return 2


if __name__ == "__main__":
    raise SystemExit(main())
