import json
import os
from collections import Counter
from pathlib import Path
from types import SimpleNamespace

import pytest
from PIL import Image

from eris_compiler import cdn_texture_catalog as cdn
from eris_compiler.builders.dynamic import (
    build_dynamic, compile_rule, compile_rules, index_rules, valid_rule,
)
from eris_compiler.builders.textures import build_texture_index
from eris_compiler.config import PackProfile
from eris_compiler.xunity_parser import parse_translation_corpus


def test_index_preserves_variants_and_only_packages_uv_by_default(tmp_path):
    en = tmp_path / "Translation/en"
    core = tmp_path / "core"
    core.mkdir()
    profile = PackProfile.from_json_file(Path(__file__).resolve().parents[1] / "profiles/priconne-retl-en.json")
    assert not profile.texture_test_mode
    for folder, name, color in [
        ("Texture/Event/103 Old", "Btn_EvQuest [ABCDEF1234]", "red"),
        ("Texture/Event/103 Old", "event_banner_10221 [1234567890]", "red"),
        ("Texture/Event/104", "Btn_EvQuest [1234567890]", "blue"),
        ("Texture/Event/104", "event_banner_10222", "blue"),
        ("Texture", "AtlasHistorical [AB]", "red"),
        ("Texture", "AtlasHistorical [CD]", "blue"),
        ("Texture", "root (Fixup) [FF]", "red"),
        ("Texture/Sherif", "serif [AB]", "red"),
        ("Other/Alpha/Serif", "serif", "blue"),
        ("Texture/ForAMD", "ignored", "black"),
        ("Texture", "root", "green"),
        ("Other/Alpha", "mask", "white"),
        ("Other/atlases", "menu", "black"),
    ]:
        path = en / folder / f"{name}.png"
        path.parent.mkdir(exist_ok=True, parents=True)
        Image.new("RGBA", (32, 16), color).save(path)
    (en / "Other/atlases/menu.json").write_text('{"mSprites":[]}')
    (tmp_path / "config").mkdir()
    (tmp_path / "config/AutoTranslatorConfig.ini").write_text(
        "[Texture]\nTextureHashDataPattern=^Atlas\nDuplicateTextureNames=Btn_EvQuest;AtlasHistorical;absent")
    seed = tmp_path / "catalog.json"
    bundles = {}
    for scope, name in [("seven_eventdata_10221", "Btn_EvQuest"),
                        ("seven_eventdata_10222", "Btn_EvQuest"), ("unit_chara_serif", "serif")]:
        texture = dict(width=32, height=16, format=1, mips=1, jp_group="b" * 64)
        bundles[f"a/{scope}.unity3d"] = dict(md5="c" * 32, textures={name: texture})
    cdn.save_catalog(seed, dict(version=1, platform="Android", truth_version="1",
                                root_sha256="d" * 64, bundles=bundles))
    counts = build_texture_index(en, core, profile, "a" * 40, options=SimpleNamespace(texture_catalog=seed))
    legacy = json.loads((core / "textures-index.json").read_bytes())
    index = json.loads((core / "textures-index.scoped.json").read_bytes())
    assert legacy == cdn.legacy_projection(index)
    assert legacy["schema_version"] == index["schema_version"] == 1
    assert counts["textures_index"] == 4 and counts["duplicate_textures"] == 0
    assert set(legacy["textures"]) == {"root", "event_banner_10221", "event_banner_10222"}
    assert index["scope_rules"]["defaults"] == ["Btn_EvQuest"]
    assert not index["scope_rules"]["blocked"]
    rows = index["duplicates"]["Btn_EvQuest"]
    assert [r["bundle_scopes"] for r in rows] == [["seven_eventdata_10221"], ["seven_eventdata_10222"]]
    assert [r["sig8"] for r in rows] == ["ff0000ff" * 64, "0000ffff" * 64]
    assert all((r["width"], r["height"]) == (32, 16) for r in rows)
    assert set(index["textures"]) == set(legacy["textures"]) | {"mask", "serif"}
    assert not index["alpha"] and not index["alpha_prefixes"]
    assert index["textures"]["mask"]["slots"] == ["main", "alpha"]
    assert index["textures"]["serif"]["path"].endswith("Other/Alpha/Serif/serif.png")
    assert index["textures"]["serif"]["slots"] == ["main", "alpha"]
    assert json.loads((core / index["atlases"]["menu"]["json_file"]).read_bytes())["sprites"] == []
    assert not list(core.rglob("*.png"))


def test_reviewed_edit_requires_matching_jp_and_en(tmp_path, monkeypatch):
    en, core = tmp_path / "Translation/en", tmp_path / "core"
    core.mkdir()
    profile = PackProfile.from_json_file(cdn.DATA.parent / "profiles/priconne-retl-en.json")
    for folder, color in [("Texture", "red"), ("Other/Alpha", "blue")]:
        image = en / folder / "pass.png"
        image.parent.mkdir(parents=True)
        Image.new("RGBA", (4, 4), color).save(image)
    rules = json.loads((cdn.DATA / "texture_scope_rules.json").read_bytes())
    rules["source_edits"] = {"pass": {"a" * 64: cdn.digest(image.read_bytes())}}
    texture = dict(width=4, height=4, format=1, mips=1, jp_group="a" * 64)
    catalog = {"bundles": {"a/battlepass_season1.unity3d": dict(md5="c" * 32, textures={"pass": texture})}}
    monkeypatch.setattr(cdn, "build_catalog_from_cdn", lambda *args: (rules, catalog, {"catalog_sha256": "b" * 64}))

    def build():
        build_texture_index(en, core, profile, "d" * 40)
        return json.loads((core / "textures-index.scoped.json").read_bytes())

    assert build()["textures"]["pass"]["slots"] == ["main", "alpha"]
    texture["jp_group"] = "f" * 64
    assert build()["scope_rules"]["blocked"] == ["pass"]
    texture["jp_group"] = "a" * 64
    Image.new("RGBA", (4, 4), "green").save(image)
    assert build()["scope_rules"]["blocked"] == ["pass"]
    Image.new("RGBA", (4, 4), "red").save(image, compress_level=0)
    assert build()["textures"]["pass"]["slots"] == ["main", "alpha"]


def test_ui_prefilter_and_capture_safety():
    rule = compile_rule(r"^あと(\d+)日有効$", "$1 days left", False)
    assert rule["prefilter"] == "日有" and rule["captures"] == [[r"\d", "+", False]]
    assert compile_rule(r"残り(\d+)", "Left $1", True)["is_splitter"]
    assert compile_rule(r"残り(\d+)", "$2", False) is None
    assert compile_rule(r"残り(.+)+", "$1", False) is None
    assert compile_rule(r"残(\d+)", "$1", False) is None


def test_event_regex_subset() -> None:
    for pattern in (r"^第([0-9,.]+)話$", r"^第(\d+)話(R)?$"):
        assert compile_rule(pattern, "Episode $1", False)["prefilter"] == "第"
    assert compile_rule(r"^あ(\d+)話$", "$1", False) is None
    assert compile_rule(r"^第(.+)話$", "$1", False) is None
    period = r"^(?:期間限定|開催日時)([0-9/: ]+)～([0-9/: ]+)$"
    rows = compile_rules(period, "Period$1 to $2", False)
    assert [r["literals"] for r in rows] == [[p, s, ""] for p in ("期間限定", "開催日時") for s in "～~"]
    assert all(r == compile_rule(r["pattern"], r["replacement"], False) for r in rows)
    assert not compile_rules("^(?:甲乙|丙丁){2}$", "x", False)
    assert not compile_rules("^(?:甲乙|丙丁|戊己)(?:一|二|三)$", "x", False)


def test_splitter_ranges_and_audit(tmp_path):
    rows = compile_rules(r"^名前([べ-ヺー＆＝]{2,11})(（.+）)?$", "$1$2", True)
    assert len(rows) == 2 and rows[0]["captures"][0][0].startswith("u:")
    assert rows[0]["captures"][0][1] == "{2,11}"
    assert rows[0]["captures"][1] == [".", "{1,}", False, "（", "）"]
    assert rows[1]["captures"][1] == [".", "{0}", False]
    assert compile_rule(r"^名前([あ-ん]*)$", "$1", False)["captures"][0][1] == "{0,}"
    assert not compile_rules(r"^名前([あ-ん]{1,65})$", "$1", False)
    assert not compile_rules(r"^名前(（.+）)?(（.+）)?(（.+）)?(（.+）)?$", "$1", False)

    text = tmp_path / "Text"
    text.mkdir()
    rule = 'sr:"^「(.+)」のEX装備$"=Ex Equipment of "$1"\n'
    (text / "UI.txt").write_text(rule * 2 + 'r:"^名前(.*)+$"=$1\n', encoding="utf-8")
    (text / "Version.txt").write_text(rule, encoding="utf-8")
    audit = {}
    build_dynamic(tmp_path, tmp_path, parse_translation_corpus(tmp_path), audit)
    assert audit["total_parsed"] == 4 and audit["compiled_count"] == 1
    assert audit["dropped_count"] == 3
    assert audit["drop_reasons"] == {"duplicate": 1, "version": 1, "unsupported_structure": 1}


def test_skill_rare_grams_preserve_order_and_legacy_validation():
    rules = [compile_rule(r"^敵単体" + end + r"(\d+)$", "$1", False) for end in ("甲甲", "乙")]
    rules.append(compile_rule(r"^第(\d+)話$", "Episode $1", False))
    assert all(map(valid_rule, rules))
    index_rules(rules)
    assert [r["prefilter"] for r in rules] == ["体甲", "体乙", "第"]
    assert all(map(valid_rule, rules))
    assert not valid_rule(dict(rules[0], prefilter="敵甲"))
    assert not valid_rule(dict(rules[0], literals=["敵単体甲", ""]))


def test_skill_capacity_in_utf8_bytes():
    pattern = "^敵単" + "a" * 4088 + "$"
    assert compile_rule(pattern, "x" * 4096, False)
    assert not compile_rule(pattern[:-1] + "a$", "x", False)
    assert not compile_rule(pattern, "x" * 4097, False)
    groups = "^自分" + r"(\d+)回" * 32
    assert valid_rule(compile_rule(groups + "$", "$32", False))
    assert not compile_rule(groups + r"(\d+)$", "$33", False)


def test_units_corpus_f365642(tmp_path):
    root = os.getenv("ERIS_F365642_EN")
    if not root:
        pytest.skip("Set ERIS_F365642_EN to the pinned Translation/en directory")
    en = Path(root)
    assert len(list((en / "Text/0_MasterDB/Units").glob("*.txt"))) == 377
    audit = {}
    build_dynamic(en, tmp_path, parse_translation_corpus(en), audit)
    assert audit["units"] == dict(compiled_count=1315, dropped_count=0, drop_reasons={},
                                  max_pattern_bytes=715, max_replacement_bytes=658, max_captures=8)
    rows = json.loads((tmp_path / "ui_regex.json").read_text(encoding="utf-8"))
    buckets = Counter(r["prefilter"] for r in rows)
    assert max(buckets.values()) <= 22
    assert not any(buckets[g] for g in ("敵単", "自分", "範囲"))
