from __future__ import annotations

import hashlib
import json
import zipfile
from pathlib import Path

import pytest

from eris_compiler.contract_fixture import generate_contract_fixture
from eris_compiler.extractors import load_master_queries
from eris_compiler.validator import validate_pack


REPO_ROOT = Path(__file__).resolve().parent.parent.parent
SCHEMA_PATH = REPO_ROOT / "docs" / "specs" / "eris-pack.schema.json"


def test_end_to_end_fixture_build_and_validator(tmp_path: Path) -> None:
    errors = generate_contract_fixture(tmp_path, schema_path=SCHEMA_PATH)
    assert errors == []

    pack_dir = tmp_path / "pack"
    manifest = json.loads((pack_dir / "eris-pack.json").read_text(encoding="utf-8"))
    assert manifest["schema_version"] == 1
    assert "core" in manifest["tiers"] and "textures" in manifest["tiers"]
    assert manifest["counts"]["fonts"] == 1  # Unity 2018 font skipped

    with zipfile.ZipFile(pack_dir / manifest["tiers"]["core"]["archive"], "r") as zf:
        names = zf.namelist()
        assert "eris-pack.json" in names
        assert "stories/index.json" in names
        assert not any(n.startswith("translations/") for n in names)
        overlay = json.loads(zf.read("master_tables.json"))
        assert "master_tables.json" in json.loads(zf.read("pack-checksums.core.json"))
        for alias in ("v1_" + "a" * 64, "v2_" + "b" * 64):
            assert overlay[alias] == {"table_name": "fixture_pair", "is_composite_pk": True}
        master = json.loads(zf.read("master.json"))
        assert master["fixture_pair"]["7_9"] == {"2": "Pecorine"}
        assert master["unit_data"] == {"100101": {"1": "Hiyori"}}


@pytest.mark.parametrize(("case", "reason"), [
    ("baseline", "baseline physical key"),
    ("duplicate", "Duplicate MasterDB JSON key"),
    ("identifier", "Invalid table_name"),
    ("boolean", "is_composite_pk"),
    ("inconsistent", "is_composite_pk"),
    ("misplaced", "once at the core root"),
])
def test_invalid_overlay_with_valid_checksums(tmp_path: Path, case: str, reason: str) -> None:
    assert generate_contract_fixture(tmp_path) == []
    pack = tmp_path / "pack"
    manifest_path = pack / "eris-pack.json"
    manifest = json.loads(manifest_path.read_bytes())
    tier = manifest["tiers"]["core"]
    archive = pack / tier["archive"]
    with zipfile.ZipFile(archive) as src:
        files = {name: src.read(name) for name in src.namelist()}
    name = "master_tables.json"
    overlay = json.loads(files[name])
    alias = "v1_" + "a" * 64
    if case == "baseline":
        queries, _ = load_master_queries()
        overlay[queries["unit_data"]["hash"]] = {"table_name": "unit_data", "is_composite_pk": False}
    elif case == "identifier":
        overlay[alias]["table_name"] = "bad name"
    elif case == "boolean":
        overlay[alias]["is_composite_pk"] = 1
    elif case == "inconsistent":
        overlay[alias]["is_composite_pk"] = False
    elif case == "misplaced":
        name = "nested/master_tables.json"
    raw = json.dumps(overlay)
    if case == "duplicate":
        raw = raw[:-1] + f', "{alias}": {json.dumps(overlay[alias])}}}'
    files[name] = raw.encode()

    checksums = json.loads(files[tier["checksums_file"]])
    checksums[name] = hashlib.sha256(files[name]).hexdigest()
    files[tier["checksums_file"]] = json.dumps(checksums).encode()
    with zipfile.ZipFile(archive, "w") as dst:
        for path, data in files.items():
            dst.writestr(path, data)
    tier.update(file_count=len(files), size_bytes=archive.stat().st_size,
                sha256=hashlib.sha256(archive.read_bytes()).hexdigest())
    manifest_path.write_text(json.dumps(manifest), encoding="utf8")
    errors = validate_pack(pack, schema_path=SCHEMA_PATH)
    assert len(errors) == 1 and "master_tables.json" in errors[0] and reason in errors[0], errors


def test_validator_rejects_tampered_overflow_and_msprites(tmp_path: Path) -> None:
    assert generate_contract_fixture(tmp_path, schema_path=SCHEMA_PATH) == []
    pack_dir = tmp_path / "pack"
    manifest = json.loads((pack_dir / "eris-pack.json").read_text(encoding="utf-8"))

    # Tamper core.zip text_settings.json to re-introduce forbidden "overflow": "".
    core_zip = pack_dir / manifest["tiers"]["core"]["archive"]
    with zipfile.ZipFile(core_zip, "r") as src:
        entries = {n: src.read(n) for n in src.namelist()}
    ts = json.loads(entries["text_settings.json"].decode("utf-8"))
    ts["global"]["overflow"] = ""
    entries["text_settings.json"] = json.dumps(ts).encode("utf-8")
    with zipfile.ZipFile(core_zip, "w", compression=zipfile.ZIP_DEFLATED) as dst:
        for k, v in entries.items():
            dst.writestr(k, v)

    errors = validate_pack(pack_dir, schema_path=SCHEMA_PATH)
    assert any("SHA-256 mismatch" in e for e in errors)
    assert any("empty overflow string" in e for e in errors)


@pytest.mark.parametrize("table,col", [
    ("skill_action", "19"),
    ("labyrinth_skill_action_replace", "019"),
])
def test_validator_rejects_protected_action_column_19(tmp_path: Path, table: str, col: str) -> None:
    assert generate_contract_fixture(tmp_path, schema_path=SCHEMA_PATH) == []
    pack_dir = tmp_path / "pack"
    manifest_path = pack_dir / "eris-pack.json"
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    tier = manifest["tiers"]["core"]
    archive = pack_dir / tier["archive"]
    with zipfile.ZipFile(archive, "r") as src:
        files = {name: src.read(name) for name in src.namelist()}

    master_obj = json.loads(files["master.json"].decode("utf-8"))
    master_obj[table] = {"123300102": {col: "Plain non-bullet text"}}
    master_obj["unit_enemy_data"] = {"1001": {"12": "►Boss comment"}}
    files["master.json"] = json.dumps(master_obj, ensure_ascii=False).encode("utf-8")

    const_obj = json.loads(files["const_text.json"].decode("utf-8"))
    const_obj["999999"] = "►Const bullet"
    files["const_text.json"] = json.dumps(const_obj, ensure_ascii=False).encode("utf-8")

    checksums = json.loads(files[tier["checksums_file"]].decode("utf-8"))
    checksums["master.json"] = hashlib.sha256(files["master.json"]).hexdigest()
    checksums["const_text.json"] = hashlib.sha256(files["const_text.json"]).hexdigest()
    files[tier["checksums_file"]] = json.dumps(checksums).encode("utf-8")

    with zipfile.ZipFile(archive, "w", compression=zipfile.ZIP_DEFLATED) as dst:
        for path, data in files.items():
            dst.writestr(path, data)
    tier.update(file_count=len(files), size_bytes=archive.stat().st_size,
                sha256=hashlib.sha256(archive.read_bytes()).hexdigest())
    manifest_path.write_text(json.dumps(manifest), encoding="utf-8")

    errors = validate_pack(pack_dir, schema_path=SCHEMA_PATH)
    assert any("Protected or invalid action cell" in e and table in e for e in errors), errors
    assert not any("unit_enemy_data" in e or "const_text.json" in e for e in errors), errors


def test_boss_skill_templates_preserve_tokens(tmp_path: Path) -> None:
    from eris_compiler.builders.master import build_master
    from eris_compiler.xunity_parser import parse_translation_corpus

    text = tmp_path / "Text"
    text.mkdir()
    (text / "Enemies.txt").write_text(
        "【スキル１】\\n・前から敵２体に魔法ダメージ\\n・前から敵２体に火傷（必中）="
        "[Skill 1]\\n► Deals magic damage\\n► Burns enemies\n"
        "【スキル４】\\n・前から敵１体に物理／魔法ダメージ="
        "[Skill 4]\\n► Deals physical/magic damage\n",
        encoding="utf-8",
    )
    corpus = parse_translation_corpus(tmp_path)
    source = {"skill_data": {
        "1": {"46": "{disp_order=2}【スキル{0}】\n・前から敵２体に魔法ダメージ\n・前から敵２体に火傷（必中）"},
        "2": {"46": "{disp_order=3}【スキル{0}】\n・前から敵１体に物理／魔法ダメージ"},
    }}
    build_master(source, {}, set(), corpus, corpus.build_regex_matcher(), tmp_path / "out")
    master = json.loads((tmp_path / "out/master.json").read_text(encoding="utf-8"))
    assert master["skill_data"]["1"]["46"] == "{disp_order=2}[Skill {0}]\n► Deals magic damage\n► Burns enemies"
    assert master["skill_data"]["2"]["46"] == "{disp_order=3}[Skill {0}]\n► Deals physical/magic damage"


def test_boss_skill_direct_union_burst_hit_keeps_disp_order(tmp_path: Path) -> None:
    from eris_compiler.builders.master import build_master
    from eris_compiler.xunity_parser import parse_translation_corpus

    corpus = parse_translation_corpus(tmp_path)
    corpus.master_map.update({
        "{disp_order=1}【ユニオンバースト】\n・敵全体に魔法ダメージ": "[Union Burst]\n► Deals magic damage",
        "{disp_order=2}【別の必殺技】": "{disp_order=2}",
    })
    source = {"skill_data": {
        "direct": {"46": "{disp_order=1}【ユニオンバースト】\n・敵全体に魔法ダメージ"},
        "prefix_only": {"46": "{disp_order=2}【別の必殺技】"},
    }}
    build_master(source, {}, set(), corpus, corpus.build_regex_matcher(), tmp_path / "out")
    master = json.loads((tmp_path / "out/master.json").read_text(encoding="utf-8"))
    assert master["skill_data"]["direct"]["46"] == (
        "{disp_order=1}[Union Burst]\n► Deals magic damage"
    )
    assert "prefix_only" not in master["skill_data"]
