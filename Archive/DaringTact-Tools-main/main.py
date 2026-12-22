import os
import sys
import argparse
import logging
from pathlib import Path

try:
    from tqdm import tqdm
except ImportError:
    class tqdm:  # type: ignore[no-redef]
        def __init__(self, total=0, desc="", unit=""):
            self.total = total
            self.desc = desc
        def __enter__(self):
            return self
        def __exit__(self, *args):
            pass
        def update(self, n=1):
            pass

from core.config import ToolConfig
from extractors.master_extractor import MasterExtractor
from translators.retl_matcher import ReTLMatcher

def dump_stories(index, extractor, limit: int = None) -> None:
    targets = index.stories if limit is None else index.stories[:limit]
    print(f"\n[*] Starting Bulk Dump for {len(targets)} Stories...")
    success = 0
    with tqdm(total=len(targets), desc="Stories", unit="story") as pbar:
        for int_name, s_id, path in targets:
            if extractor.extract_bundle(path, s_id):
                success += 1
            pbar.update(1)
    print(f"[+] Successfully extracted {success} / {len(targets)} story timelines to:")
    print(f"    {extractor.output_dir}\n")

def dump_atlases(index, extractor, limit: int = None) -> None:
    targets = index.atlases if limit is None else index.atlases[:limit]
    print(f"\n[*] Starting Bulk Dump for {len(targets)} UIAtlases...")
    success = 0
    with tqdm(total=len(targets), desc="Atlases", unit="atlas") as pbar:
        for int_name, atlas_name, path in targets:
            if extractor.extract_atlas(path, atlas_name):
                success += 1
            pbar.update(1)
    print(f"[+] Successfully extracted {success} / {len(targets)} atlases (PNG & JSON) to:")
    print(f"    {extractor.atlas_dir}\n")

def dump_textures(index, extractor, limit: int = None) -> None:
    targets = index.textures if limit is None else index.textures[:limit]
    print(f"\n[*] Starting Bulk Dump for {len(targets)} Standalone Textures...")
    success = 0
    with tqdm(total=len(targets), desc="Textures", unit="bundle") as pbar:
        for int_name, category, path in targets:
            if extractor.extract_texture2d(path, category):
                success += 1
            pbar.update(1)
    print(f"[+] Successfully extracted {success} / {len(targets)} texture bundles to:")
    print(f"    {extractor.texture2d_dir}\n")

def dump_const_text(cfg: ToolConfig, extractor) -> None:
    print("\n[*] Starting Bulk Dump for ConstText database...")
    ok, count = extractor.extract(cache_dir=cfg.cache_dir)
    if ok:
        print(f"[+] Successfully dumped {count} ConstText entries to:")
        print(f"    {extractor.output_dir / 'dumped_const_text.json'}\n")
    else:
        print("[-] Failed to extract ConstText database.\n")

def dump_master(extractor: MasterExtractor) -> None:
    print("\n[*] Starting Bulk Dump for Master Database...")
    ok, tables, cells = extractor.extract()
    if ok:
        print(f"[+] Successfully dumped {tables} tables ({cells} text cells) to:")
        print(f"    {extractor.output_dir / 'dumped_master.json'}\n")
    else:
        print("[-] Failed to extract Master Database.\n")

def build_native_translations(
    dumps_dir: Path,
    translations_out: Path = None,
    reports_out: Path = None,
    retl_dir: Path = None,
    sync_dest: Path = None,
    push_tl_repo: bool = False,
) -> dict:
    if translations_out is None:
        translations_out = dumps_dir.parent / "translations"
    if reports_out is None:
        reports_out = dumps_dir.parent / "reports"
    print("\n[*] Building Native DaringTact Translations (Matching Dumps with PriconneRe-TL)...")
    print(f"    Dumps Dir:        {dumps_dir}")
    print(f"    Translations Out: {translations_out}")
    print(f"    Reports Out:      {reports_out}")
    matcher = ReTLMatcher(
        dumps_dir=dumps_dir,
        translations_out=translations_out,
        reports_out=reports_out,
        retl_dir=retl_dir,
    )
    counts = matcher.build_all()
    if sync_dest is not None:
        matcher.sync_translations(Path(sync_dest))
    if push_tl_repo:
        matcher.push_to_distribution_repo()

    print("\n[+] Native Translation Build Summary:")
    print(f"    - Master DB:       {counts['master_entries']:,} entries across {counts['master_tables']:,} tables (master.json)")
    print(f"    - ConstText DB:    {counts['const_text_entries']:,} entries (const_text.json)")
    print(f"    - Story Timelines: {counts['story_timelines']:,} timelines (stories/<Group>/<Chapter>/storytimeline_<id>.json)")
    print(f"    - Story Dict:      {counts.get('story_entries', 0):,} dialogue lines (story.json)")
    print(f"    - Movies/Cutscene: {counts.get('movie_subtitles', 0):,} cutscenes (movies/movie_<id>.json)")
    print(f"    - UI Paths:        {counts['ui_path_entries']:,} entries across {counts['ui_paths']:,} paths (ui_paths.json)")
    print(f"    - Text Settings:   {counts['text_settings']:,} layout rules (text_settings.json)")
    print(f"    - UI Atlases:      {counts.get('ui_atlases', 0):,} files (textures/Atlas/)")
    print(f"    - Textures 2D:     {counts.get('textures_2d', 0):,} files (textures/Texture2D/)")
    print(f"    - Missing Report:  {reports_out / 'missing_translations.json'}")
    print(f"    - Category Report: {reports_out / 'missing_translations_by_category.txt'}")
    print(f"    - Version Info:    {translations_out / 'version.json'}\n")
    return counts

def run_interactive(cfg: ToolConfig, db_path: str = None, retl_dir: str = None, translations_out: str = None, reports_out: str = None, sync_dest: str = None) -> None:
    while True:
        trans_dir = Path(translations_out) if translations_out else (cfg.output_dir.parent / "translations")
        rep_dir = Path(reports_out) if reports_out else (cfg.output_dir.parent / "reports")
        print("=" * 72)
        print("       DaringTact-Tools: Priconne Asset Dumper & Translation Engine     ")
        print("=" * 72)
        print(f" Cache Directory:        {cfg.cache_dir}")
        print(f" Dumps Directory:        {cfg.output_dir}")
        print(f" Translations Directory: {trans_dir}")
        print(f" Reports Directory:      {rep_dir}")
        print("-" * 72)
        print(" [1] Bulk Dump All Stories            (dumped_stories/<Group>/<Chapter>/)")
        print(" [2] Bulk Dump All UIAtlases          (dumped_textures/Atlas/)")
        print(" [3] Bulk Dump Standalone Textures    (dumped_textures/Texture2D/)")
        print(" [4] Bulk Dump Master Database        (dumped_master.json)")
        print(" [5] Bulk Dump ConstText Database     (dumped_const_text.json)")
        print(" [6] Bulk Dump EVERYTHING             (Stories, Atlases, Textures, Master, ConstText)")
        print(" [7] Build Native Translations        (Match Dumps with PriconneRe-TL -> translations/)")
        print(" [8] Full Pipeline: Dump + Build      (Extract JP Dumps + Build Native Translations)")
        print(" [P] Push to DaringTact-tl Repo       (Push Translations & Textures to GitHub)")
        print(" [9] Change Output Directory")
        print(" [0] Exit")
        print("=" * 72)

        choice = input("Enter choice (0-9): ").strip()
        if choice in ('0', '') or choice.lower() in ('q', 'exit'):
            print("Exiting.")
            break
        elif choice == '9':
            new_path = input("Enter new dumps output directory: ").strip()
            if new_path:
                cfg.output_dir = Path(new_path)
                print(f"[+] Output directory updated to: {cfg.output_dir}\n")
            continue

        master_ext = MasterExtractor(cfg.output_dir, db_path=Path(db_path) if db_path else None)

        if choice == '4':
            dump_master(master_ext)
            input("Press Enter to return to main menu...")
            continue
        elif choice == '7':
            build_native_translations(
                dumps_dir=cfg.output_dir,
                translations_out=trans_dir,
                reports_out=rep_dir,
                retl_dir=Path(retl_dir) if retl_dir else None,
                sync_dest=Path(sync_dest) if sync_dest else None,
            )
            input("Press Enter to return to main menu...")
            continue
        elif choice.upper() == 'P':
            matcher = ReTLMatcher(
                dumps_dir=cfg.output_dir,
                translations_out=trans_dir,
                reports_out=rep_dir,
                retl_dir=Path(retl_dir) if retl_dir else None,
            )
            matcher.push_to_distribution_repo()
            input("Press Enter to return to main menu...")
            continue

        if choice in ['1', '2', '3', '5', '6', '8']:
            if not cfg.is_cache_valid():
                print(f"\n[!] Notice: Local Priconne cache not found at: {cfg.cache_dir}")
                if choice == '8':
                    print("[*] Proceeding with Master DB download + PriconneRe-TL translation build...")
                    dump_master(master_ext)
                    build_native_translations(
                        dumps_dir=cfg.output_dir,
                        translations_out=trans_dir,
                        reports_out=rep_dir,
                        retl_dir=Path(retl_dir) if retl_dir else None,
                        sync_dest=Path(sync_dest) if sync_dest else None,
                    )
                    input("Press Enter to return to main menu...")
                    continue
                else:
                    print("Please ensure Princess Connect! Re:Dive JP is installed and assets are downloaded.\n")
                    input("Press Enter to return to main menu...")
                    continue

        from core.manifest_parser import ManifestIndex
        from extractors.story_extractor import StoryExtractor
        from extractors.texture_extractor import TextureExtractor
        from extractors.const_text_extractor import ConstTextExtractor

        story_ext = StoryExtractor(cfg.get_stories_output_dir())
        tex_ext = TextureExtractor(cfg.get_textures_output_dir())
        const_ext = ConstTextExtractor(cfg.output_dir)

        if choice in ['1', '2', '3', '6', '8']:
            print("\n[*] Scanning and indexing game cache manifests...")
            index = ManifestIndex(cfg.cache_dir)
            index.build_index()
            print(f"[+] Discovered locally on disk:")
            print(f"    - {len(index.stories)} Story bundles")
            print(f"    - {len(index.atlases)} UIAtlas bundles")
            print(f"    - {len(index.textures)} Standalone Texture bundles\n")

        if choice == '1':
            dump_stories(index, story_ext)
        elif choice == '2':
            dump_atlases(index, tex_ext)
        elif choice == '3':
            dump_textures(index, tex_ext)
        elif choice == '5':
            dump_const_text(cfg, const_ext)
        elif choice == '6':
            dump_master(master_ext)
            dump_const_text(cfg, const_ext)
            dump_stories(index, story_ext)
            dump_atlases(index, tex_ext)
            dump_textures(index, tex_ext)
        elif choice == '8':
            dump_master(master_ext)
            dump_const_text(cfg, const_ext)
            dump_stories(index, story_ext)
            build_native_translations(
                dumps_dir=cfg.output_dir,
                translations_out=trans_dir,
                reports_out=rep_dir,
                retl_dir=Path(retl_dir) if retl_dir else None,
                sync_dest=Path(sync_dest) if sync_dest else None,
            )
        else:
            print("Invalid choice, please select 0-9 or P.")

        input("Press Enter to return to main menu...")

def main():
    logging.basicConfig(level=logging.INFO, format="%(asctime)s [%(levelname)s] %(message)s")
    parser = argparse.ArgumentParser(
        description="DaringTact-Tools: Princess Connect Re:Dive JP Bulk Asset Dumper & Offline Translation Engine"
    )
    parser.add_argument('--headless', action='store_true', help='Run non-interactively in headless CLI/CI mode')
    parser.add_argument('--stories', '--extract-stories', dest='stories', action='store_true', help='Bulk dump all downloaded story timelines')
    parser.add_argument('--atlases', action='store_true', help='Bulk dump all UIAtlases (PNG & JSON UV manifests)')
    parser.add_argument('--textures', action='store_true', help='Bulk dump all standalone Texture2D graphics')
    parser.add_argument('--const-text', '--extract-const-text', dest='const_text', action='store_true', help='Bulk dump ConstText database (dumped_const_text.json)')
    parser.add_argument('--master', '--extract-master', dest='master', action='store_true', help='Bulk dump Master database (dumped_master.json)')
    parser.add_argument('--all', action='store_true', help='Bulk dump EVERYTHING (Stories, Atlases, Textures, Master, ConstText)')
    parser.add_argument('--build-translations', action='store_true', help='Match JP dumps against PriconneRe-TL and build native translations/')
    parser.add_argument('--cache-dir', type=str, default=None, help='Path to game cache (contains a/ and manifest/)')
    parser.add_argument('--output-dir', '--dumps-dir', dest='output_dir', type=str, default=None, help='Target directory for JP dumps (Dumps/)')
    parser.add_argument('--translations-out', type=str, default=None, help='Target output directory for native translations (translations/)')
    parser.add_argument('--retl-dir', type=str, default=None, help='Path to local PriconneRe-TL repo (auto-cloned/pulled into .cache/PriconneRe-TL if omitted)')
    parser.add_argument('--db-path', type=str, default=None, help='Path to master_jp.db (auto-downloaded if omitted)')
    default_sync = Path(__file__).resolve().parent.parent / "DaringTact" / "assets" / "translations"
    if not default_sync.is_dir() and Path("/home/kitfox/DaringTact/assets/translations").parent.is_dir():
        default_sync = Path("/home/kitfox/DaringTact/assets/translations")

    parser.add_argument(
        '--sync-dest',
        type=str,
        default=str(default_sync),
        help=f'Target directory to sync native translations into (default: {default_sync})',
    )
    parser.add_argument('--no-sync', action='store_true', help='Skip auto-syncing translations to target directory')
    parser.add_argument('--push-tl-repo', '--push', dest='push_tl_repo', action='store_true', help='Push clean translation assets and textures to DaringTact-tl GitHub repository')
    parser.add_argument('--reports-dir', type=str, default=None, help='Target directory for missing translation reports (default: reports/)')
    parser.add_argument('--import-missing', type=str, default=None, help='Path to translated missing_translations.json file to validate and merge')
    parser.add_argument('--limit', type=int, default=None, help='Limit extraction count for testing')

    args = parser.parse_args()
    cfg = ToolConfig(output_dir=args.output_dir, cache_dir=args.cache_dir)

    has_cli_action = (
        args.headless
        or args.stories
        or args.atlases
        or args.textures
        or args.const_text
        or args.master
        or args.all
        or args.build_translations
        or args.import_missing
        or args.push_tl_repo
    )

    needs_local_cache = args.stories or args.atlases or args.textures or args.const_text or args.all
    if needs_local_cache and not cfg.is_cache_valid():
        print(f"[ERROR] Could not locate valid Priconne cache at: {cfg.cache_dir}")
        print("Please ensure Princess Connect! Re:Dive JP is installed and assets are downloaded.")
        sys.exit(1)

    if has_cli_action:
        master_ext = MasterExtractor(cfg.output_dir, db_path=Path(args.db_path) if args.db_path else None)

        if args.master or args.all:
            dump_master(master_ext)

        if needs_local_cache:
            from core.manifest_parser import ManifestIndex
            from extractors.story_extractor import StoryExtractor
            from extractors.texture_extractor import TextureExtractor
            from extractors.const_text_extractor import ConstTextExtractor

            story_ext = StoryExtractor(cfg.get_stories_output_dir())
            tex_ext = TextureExtractor(cfg.get_textures_output_dir())
            const_ext = ConstTextExtractor(cfg.output_dir)

            if args.const_text or args.all:
                dump_const_text(cfg, const_ext)

            if args.stories or args.atlases or args.textures or args.all:
                print("[*] Indexing game cache manifests...")
                index = ManifestIndex(cfg.cache_dir)
                index.build_index()
                print(f"[+] Found on disk: {len(index.stories)} stories, {len(index.atlases)} atlases, {len(index.textures)} textures.")

                if args.stories or args.all:
                    dump_stories(index, story_ext, args.limit)
                if args.atlases or args.all:
                    dump_atlases(index, tex_ext, args.limit)
                if args.textures or args.all:
                    dump_textures(index, tex_ext, args.limit)

        if args.build_translations or args.import_missing or args.push_tl_repo:
            trans_out = Path(args.translations_out) if args.translations_out else (cfg.output_dir.parent / "translations")
            rep_out = Path(args.reports_dir) if args.reports_dir else (cfg.output_dir.parent / "reports")
            retl_path = Path(args.retl_dir) if args.retl_dir else None
            sync_dest = None if args.no_sync or not args.sync_dest else Path(args.sync_dest)
            matcher = ReTLMatcher(
                dumps_dir=cfg.output_dir,
                translations_out=trans_out,
                reports_out=rep_out,
                retl_dir=retl_path,
            )
            if args.import_missing:
                matcher.import_missing_translations(Path(args.import_missing))
            if args.build_translations or args.import_missing or not (trans_out / "version.json").is_file():
                counts = matcher.build_all()
            if sync_dest is not None:
                matcher.sync_translations(Path(sync_dest))
            if args.push_tl_repo:
                matcher.push_to_distribution_repo()
    else:
        run_interactive(
            cfg,
            db_path=args.db_path,
            retl_dir=args.retl_dir,
            translations_out=args.translations_out,
            reports_out=args.reports_dir,
            sync_dest=args.sync_dest if not args.no_sync else None,
        )

if __name__ == '__main__':
    main()

