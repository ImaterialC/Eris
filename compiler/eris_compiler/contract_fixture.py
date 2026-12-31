from __future__ import annotations

import argparse
import json
import shutil
import sqlite3
import struct
import sys
from contextlib import closing
from pathlib import Path
from typing import Optional

from eris_compiler.config import BuildOptions, PackProfile
from eris_compiler.extractors import load_master_queries
from eris_compiler.master_deobfuscator import generate_master_anchors
from eris_compiler.packager import build_pack
from eris_compiler.validator import validate_pack


def make_unityfs_header(unity_version: str = "6000.0.62f1", format_version: int = 8) -> bytes:
    return (
        b"UnityFS\x00"
        + struct.pack(">I", format_version)
        + b"5.x.x\x00"
        + unity_version.encode("ascii")
        + b"\x00"
        + b"\x00" * 32
    )


def _write_mini_master_db(db_path: Path) -> None:
    queries, _ = load_master_queries()
    unit_info = queries["unit_data"]
    tbl_hash = unit_info["hash"]
    raw_sql = unit_info["query"]
    col_part = raw_sql.split("FROM")[0].replace("SELECT", "").strip()
    cols = [c.strip().strip("`") for c in col_part.split(",")]

    db_path.parent.mkdir(parents=True, exist_ok=True)
    conn = sqlite3.connect(str(db_path))
    try:
        col_defs = ", ".join(f"`{c}` TEXT" for c in cols)
        col_defs = col_defs.replace(" TEXT", " INTEGER PRIMARY KEY", 1)
        conn.execute(f"CREATE TABLE `{tbl_hash}` ({col_defs})")
        row = ["0"] * len(cols)
        row[0] = "100101"
        row[1] = "ヒヨリ"
        if len(row) > 2:
            row[2] = "ひより"  # Kana sort key (col 2) must be excluded!
        placeholders = ", ".join("?" for _ in cols)
        conn.execute(f"INSERT INTO `{tbl_hash}` VALUES ({placeholders})", row)
        conn.commit()
    finally:
        conn.close()


# Each pair needs two other equal pairs to establish generation overlap.
_PAIRS = (
    ("fixture_pair", "a", "b"),
    ("fixture_control_a", "c", "d"),
    ("fixture_control_b", "e", "f"),
)


def _rotated_anchors(db_path: Path) -> Path:
    seed = db_path.with_name("seed.db")
    queries = db_path.with_name("fixture_queries.json")
    anchors = db_path.with_name("fixture_anchors.json")
    definitions = {}
    with closing(sqlite3.connect(seed)) as original, closing(sqlite3.connect(db_path)) as target:
        for i, (name, first, second) in enumerate(_PAIRS):
            old = "t_" + str(i) * 64
            definitions[name] = dict(hash=old, is_composite=True,
                                     query=f"SELECT a,b,label FROM {old}")
            rows = [(7 + i * 100 + j, 9, "ペコリーヌ") for j in range(8)]
            for db, t, rotated in ((original, old, False),
                                   (target, "v1_" + first * 64, False),
                                   (target, "v2_" + second * 64, True)):
                columns = "label TEXT,b INTEGER,a INTEGER" if rotated else "a INTEGER,b INTEGER,label TEXT"
                if db is target and i == 0:
                    columns += ",unused INTEGER"
                db.execute(f"CREATE TABLE {t} ({columns}, PRIMARY KEY(a,b))")
                db.executemany(f"INSERT INTO {t}(a,b,label) VALUES (?,?,?)", rows)
        original.commit()
        target.commit()
    queries.write_text(json.dumps(definitions), encoding="utf8")
    generate_master_anchors(seed, anchors, queries)
    return anchors


def generate_contract_fixture(
    out_dir: Path, schema_path: Optional[Path] = None, story_timelines_format: str = "loose",
) -> list[str]:
    """Generate a deterministic synthetic pack covering every runtime/compiler contract and validate it."""
    if out_dir.is_dir():
        shutil.rmtree(out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)

    src_repo = out_dir / "_src_retl"
    en_root = src_repo / "src" / "BepInEx" / "Translation" / "en"
    dumps_dir = out_dir / "_src_dumps"
    pack_out = out_dir / "pack"
    unpacked_dir = out_dir / "unpacked"

    # Text corpus (credits, font, resizer with escaped \=, OLD_MasterDB, story, home, UI).
    (en_root / "Text" / "Caution Splash screen.txt").parent.mkdir(parents=True, exist_ok=True)
    (en_root / "Text" / "Caution Splash screen.txt").write_text(
        "■ご注意■=Priconne TL Team\n",
        encoding="utf-8",
    )
    (en_root / "Text" / "_01.font.txt").write_text(
        "/_Game(Clone)/UI Root/ViewsArea/PartsFooter(Clone)/SlideBottom/.*/Label=font_nunitoextrabold\n",
        encoding="utf-8",
    )
    (en_root / "Text" / "_01.resizer.txt").write_text(
        "/_Game(Clone)/UI Root/ViewsArea/PartsFooter(Clone)/SlideBottom/ButtonHome/Normal/Label=ChangeFontSize(16)\n"
        "/_Game(Clone)/UI Root/ViewsArea/View/ViewClanBattleRanking(Clone)/Label(font\\=hummingstd-e)=ChangeFontSize(18)\n",
        encoding="utf-8",
    )
    (en_root / "Text" / "Character").mkdir(parents=True, exist_ok=True)
    (en_root / "Text" / "Character" / "1_Names.txt").write_text(
        "ヒヨリ=Hiyori\nペコリーヌ=Pecorine\n",
        encoding="utf-8",
    )
    (en_root / "Text" / "Menu.txt").write_text("スタート=Start\n", encoding="utf-8")
    (en_root / "Text" / "Home Screen").mkdir(parents=True, exist_ok=True)
    (en_root / "Text" / "Home Screen" / "home.txt").write_text("こんにちは=Hello!\n", encoding="utf-8")
    (en_root / "Text" / "Story").mkdir(parents=True, exist_ok=True)
    (en_root / "Text" / "Story" / "prologue.txt").write_text(
        "やばいですね☆=That's crazy!\n",
        encoding="utf-8",
    )
    (en_root / "Text" / "OLD_MasterDB").mkdir(parents=True, exist_ok=True)
    (en_root / "Text" / "OLD_MasterDB" / "stale.txt").write_text("ヒヨリ=STALE_WRONG\n", encoding="utf-8")

    # Fonts (1 compatible Unity 6000 font + 1 legacy Unity 2018 font that MUST be skipped).
    (en_root / "Font").mkdir(parents=True, exist_ok=True)
    (en_root / "Font" / "font_nunitoextrabold.unity3d").write_bytes(make_unityfs_header("6000.0.62f1", 8))
    (en_root / "Font" / "font_nunitobold.unity3d").write_bytes(make_unityfs_header("2018.4.30f1", 6))

    # Data bundles (movie + lipsync dedup).
    (en_root / "RedirectedResources").mkdir(parents=True, exist_ok=True)
    (en_root / "RedirectedResources" / "storydata_movie_200000103.unity3d").write_bytes(
        make_unityfs_header("2018.4.36f1", 6)
    )
    love_full = en_root / "RedirectedResources" / "Legacy_Global" / "lipsync_love"
    love_part = en_root / "RedirectedResources" / "Legacy_Global" / "lipsync_love_Partial"
    love_full.mkdir(parents=True, exist_ok=True)
    love_part.mkdir(parents=True, exist_ok=True)
    (love_full / "lipsyncothers_lipsync_love_1004.unity3d").write_bytes(make_unityfs_header("2018.4.36f1", 6))
    (love_part / "lipsyncothers_lipsync_love_1004.unity3d").write_bytes(make_unityfs_header("2018.4.36f1", 6))

    # Atlas & Texture2D (mSprites conversion + ForAMD exclusion).
    (en_root / "Other" / "atlases").mkdir(parents=True, exist_ok=True)
    (en_root / "Other" / "atlases" / "AtlasSixStar [ABCDEF].json").write_text(
        json.dumps({
            "mSprites": [{
                "name": "TwinkleSixStar_star",
                "x": 10, "y": 20, "width": 30, "height": 40,
                "borderLeft": 1, "borderRight": 2, "borderTop": 3, "borderBottom": 4,
            }]
        }),
        encoding="utf-8",
    )
    (en_root / "Other" / "atlases" / "AtlasSixStar [ABCDEF].png").write_bytes(b"\x89PNG\r\n\x1a\nstub")
    (en_root / "Texture" / "Banner").mkdir(parents=True, exist_ok=True)
    (en_root / "Texture" / "Banner" / "sample_banner [112233].png").write_bytes(b"\x89PNG\r\n\x1a\nstub")
    (en_root / "Texture" / "ForAMD").mkdir(parents=True, exist_ok=True)
    (en_root / "Texture" / "ForAMD" / "skip_me [445566].png").write_bytes(b"\x89PNG\r\n\x1a\nstub")

    # Dumps (mini master_jp.db, const_text dump, story timeline dump).
    db_path = dumps_dir / "master_jp.db"
    _write_mini_master_db(db_path)
    (dumps_dir / "dumped_const_text.json").write_text(
        json.dumps({"100": "スタート", "1264528800": "あ"}, ensure_ascii=False),
        encoding="utf-8",
    )
    story_dump = dumps_dir / "dumped_stories" / "10" / "1001" / "storytimeline_1001001.json"
    story_dump.parent.mkdir(parents=True, exist_ok=True)
    story_dump.write_text(
        json.dumps({
            "story_id": 1001001,
            "title": "プロローグ",
            "text_block_list": [
                {"name": "ペコリーヌ", "text": "やばいですね☆"},
            ],
        }, ensure_ascii=False),
        encoding="utf-8",
    )

    profile = PackProfile(
        id="imaterialc-priconne-en-fixture",
        name="PriconneRe-TL (Contract Fixture)",
        language="en",
        language_name="English",
        author="ImaterialC / PriconneRe-TL Team",
        credits=["ImaterialC/PriconneRe-TL translators, editors, and contributors"],
        upstream_repo="https://github.com/ImaterialC/PriconneRe-TL",
        default_font="font_nunitoextrabold.unity3d",
    )
    opts = BuildOptions(
        retl_dir=src_repo,
        out_dir=pack_out,
        profile=profile,
        dumps_dir=dumps_dir,
        master_db_path=db_path,
        extra_master_anchors=_rotated_anchors(db_path),
        version_override="0.0.0+fixture",
        emit_unpacked=unpacked_dir,
        story_timelines_format=story_timelines_format,
    )
    report = build_pack(opts, verify_font_objects=False)
    errors = validate_pack(pack_out, schema_path=schema_path, require_credits=True, verify_font_objects=False)
    counts = report["counts"]
    if (report["delta_master_tables"], counts["master_tables"], counts["master_entries"]) != (6, 4, 25):
        errors.append("Expected six physical aliases, four logical tables and 25 translated cells")
    overlay = unpacked_dir / "translations" / "master_tables.json"
    if not overlay.is_file():
        errors.append("Missing MasterDB aliases in contract fixture")
    else:
        actual = json.loads(overlay.read_text(encoding="utf8"))
        required = {
            prefix + digit * 64: {"table_name": name, "is_composite_pk": True}
            for name, first, second in _PAIRS
            for prefix, digit in (("v1_", first), ("v2_", second))
        }
        if actual != required:
            errors.append("Unexpected rotated composite aliases in contract fixture")
    return errors


def main() -> int:
    parser = argparse.ArgumentParser(description="Generate synthetic Eris contract fixture pack")
    parser.add_argument("--out", required=True, type=Path, help="Output directory (creates pack/ and unpacked/)")
    parser.add_argument("--schema", type=Path, default=None, help="Path to eris-pack.schema.json")
    parser.add_argument("--story-timelines-format", choices=("loose", "pack"), default="loose")
    args = parser.parse_args()

    errors = generate_contract_fixture(args.out, args.schema, args.story_timelines_format)
    if errors:
        for err in errors:
            print(f"[FAIL] {err}", file=sys.stderr)
        return 1
    print(f"[PASS] Generated and validated contract fixture at {args.out}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
