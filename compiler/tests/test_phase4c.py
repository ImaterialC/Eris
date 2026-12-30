import json
from pathlib import Path

from PIL import Image

from eris_compiler.builders.dynamic import compile_rule, compile_rules
from eris_compiler.builders.textures import build_texture_index
from eris_compiler.config import PackProfile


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
    (tmp_path / "config/local.alphaswap.cfg").write_text("NamePrefixes = mask, icon")
    counts = build_texture_index(en, core, profile, "a" * 40)
    index = json.loads((core / "textures-index.json").read_bytes())
    assert counts["textures_index"] == 6 and counts["duplicate_textures"] == 1
    rows = index["duplicates"]["Btn_EvQuest"]
    assert [r["bundle_scope"] for r in rows] == ["event/103", "event/104"]
    assert [r.get("event_scope") for r in rows] == ["seven_eventdata_10221", None]
    assert [r["sig8"] for r in rows] == ["ff0000ff" * 64, "0000ffff" * 64]
    assert all((r["width"], r["height"]) == (32, 16) for r in rows)
    assert set(index["textures"]) == {"root", "event_banner_10221"}
    assert index["alpha_prefixes"] == ["mask", "icon"] and "mask" in index["alpha"]
    assert json.loads((core / index["atlases"]["menu"]["json_file"]).read_bytes())["sprites"] == []
    assert not list(core.rglob("*.png"))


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
