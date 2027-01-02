from __future__ import annotations

import json
from pathlib import Path

from eris_compiler.builders.assets import FontRegistry
from eris_compiler.builders.stories import build_stories
from eris_compiler.builders.ui_and_const import build_const_text, build_text_settings, build_ui_paths
from eris_compiler.guards import has_unexpanded_backreferences, validate_placeholder_parity
from eris_compiler.xunity_parser import (
    normalize_hierarchy_path,
    parse_translation_corpus,
    split_unescaped_equals,
    unescape_xunity,
)


def test_all_labels_keep_const_and_wildcard_routes(tmp_path: Path) -> None:
    text = tmp_path / "Text"
    (text / "Item").mkdir(parents=True)
    (text / "Item/Growsphere.txt").write_text("閉じる=Close\n装備品=Equipment\n", encoding="utf-8")
    (text / "en_story_titles.txt").write_text("オープニング=Opening\nあ=A\n物語=Story\n", encoding="utf-8")
    (text / "Opening Screen menu.txt").write_text("キャンセル=Cancel\n", encoding="utf-8")
    corpus = parse_translation_corpus(tmp_path)
    matcher = corpus.build_regex_matcher()
    src = {"1755012092": "閉じる", "2005664118": "オープニング", "99999": "物語", "99998": "キャンセル"}
    _, matched, _ = build_const_text(src, None, corpus, matcher, tmp_path)
    build_ui_paths(None, matched, corpus, matcher, tmp_path)
    assert corpus.master_map["閉じる"] == "Close"
    assert matched == set(src.values())
    wildcard = json.loads((tmp_path / "ui_paths.json").read_text(encoding="utf-8"))["*"]
    assert wildcard == {
        "閉じる": "Close", "オープニング": "Opening", "キャンセル": "Cancel", "装備品": "Equipment", "物語": "Story",
    }


def test_global_priority_and_lazy_story_dedup(tmp_path: Path) -> None:
    long_line = "長い物語" * 12
    files = {
        "Event/8/dialogue.txt": f"はい=Yes\n{long_line}=Long story\n",
        "Item/item.txt": "装備品=Gear\n",
        "0_MasterDB/items.txt": "装備品=Equipment\n",
        "Event/menu.txt": '装備品=Equip\n 全段階合計[-]= Total Score: \n引用="Quoted"\n',
    }
    for filename, content in files.items():
        path = tmp_path / "Text" / filename
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(content, encoding="utf-8")
    corpus = parse_translation_corpus(tmp_path)
    assert corpus.master_map["装備品"] == "Equipment"
    assert corpus.ui_map["装備品"] == "Equip" and sum(corpus.conflicts.values()) == 2
    assert corpus.ui_map["引用"] == '"Quoted"'
    assert corpus.ui_map[" 全段階合計[-]"] == " Total Score: "
    assert corpus.lookup("全段階合計[-]") == "Total Score:"
    matcher = corpus.build_regex_matcher()
    assert corpus.lookup("装備\r\n品", corpus.master_map, matcher) == "Equipment"
    assert corpus.lookup("装備\\n品", corpus.ui_map, matcher) == "Equip"
    assert corpus.lookup("装備\n品", {"装備\n品": "Two\nlines"}) == "Two\nlines"
    for gap in ("", " ", "\t", "\u3000", " \t\u3000"):
        assert corpus.lookup(f"一段\n{gap}\n二段", {f"一段{gap}二段": "Joined"}) is None
    assert corpus.lookup("一段\r\n \r\n二段", {"一段\n \n二段": "One\n\nTwo"}) == "One\n\nTwo"
    assert corpus.lookup("物語\n{0}", {"物語{0}": "Story"}) is None
    keys: set[str] = set()
    build_ui_paths(None, set(), corpus, matcher, tmp_path, keys)
    assert "はい" in keys and long_line not in keys
    build_stories(tmp_path, None, corpus, matcher, [], "uncovered", tmp_path, wildcard_keys=keys)
    assert json.loads((tmp_path / "story.json").read_bytes()) == {long_line: "Long story"}
    dump = tmp_path / "dumped_stories/storytimeline_100101001.json"
    dump.parent.mkdir()
    dump.write_text(json.dumps({"text_block_list": [{"text": long_line}]}), encoding="utf-8")
    result = build_stories(tmp_path, tmp_path, corpus, matcher, [], "uncovered", tmp_path, wildcard_keys=keys)
    assert result.covered_jp_lines == 1 and result.story_dict_count == 0


def test_credits_preserved_and_legacy_files_skipped(tmp_path: Path) -> None:
    en_root = tmp_path / "en"
    text_dir = en_root / "Text"
    (text_dir / "OLD_MasterDB").mkdir(parents=True)

    (text_dir / "Caution Splash screen.txt").write_text(
        "■ご注意■= Priconne TL Team\n"
        "■未成年（１８歳未満）の方へ■=Translators\\nCornelia, Shinkirou\n",
        encoding="utf-8",
    )
    (text_dir / "OLD_MasterDB" / "stale.txt").write_text("ヒヨリ=STALE\n", encoding="utf-8")
    (text_dir / "notes.bak2").write_text("foo=bar\n", encoding="utf-8")
    (text_dir / "Version.txt").write_text('r:"^Ver([0-9,.]+)$"=Ver$1\\n\\nRe:TL\n', encoding="utf-8")

    corpus = parse_translation_corpus(en_root)
    assert "■ご注意■" in corpus.credit_keys
    assert corpus.ui_map["■ご注意■"] == " Priconne TL Team"
    assert "Cornelia" in corpus.ui_map["■未成年（１８歳未満）の方へ■"]
    assert "ヒヨリ" not in corpus.global_map
    assert any("OLD_MasterDB" in s for s in corpus.skipped_files)
    assert any("notes.bak2" in s for s in corpus.skipped_files)
    assert any("Version.txt" in s for s in corpus.skipped_files)


def test_escaped_equals_font_wildcards_and_overflow_omitted(tmp_path: Path) -> None:
    line = r"/_Game(Clone)/UI Root/ViewClanBattleRanking(Clone)/Label(font\=hummingstd-e)=ChangeFontSize(16)"
    lhs, rhs = split_unescaped_equals(line)  # type: ignore[misc]
    assert rhs == "ChangeFontSize(16)"
    assert normalize_hierarchy_path(lhs) == "_Game/UI Root/ViewClanBattleRanking/Label"
    assert unescape_xunity("<color%3D#FF0000>Hi</color>") == "<color=#FF0000>Hi</color>"

    en_root = tmp_path / "en"
    text_dir = en_root / "Text"
    nested = text_dir / "Event"
    nested.mkdir(parents=True)
    (text_dir / "_01.font.txt").write_text(
        "/_Game(Clone)/UI Root/ViewsArea/PartsFooter(Clone)/SlideBottom/.*/Label=font_nunitoextrabold\n",
        encoding="utf-8",
    )
    (nested / "_01MedalLabel.resizer.txt").write_text(
        "/_Game(Clone)/UI Root/ViewsArea/PartsFooter(Clone)/SlideBottom/ButtonHome/Normal/Label=ChangeFontSize(16)\n",
        encoding="utf-8",
    )

    corpus = parse_translation_corpus(en_root)
    reg = FontRegistry()
    reg.register("font_nunitoextrabold.unity3d", ["Nunito-ExtraBold"])

    out_dir = tmp_path / "out"
    _, warnings = build_text_settings(corpus, reg, "font_nunitoextrabold.unity3d", out_dir)
    assert not warnings

    ts = json.loads((out_dir / "text_settings.json").read_text(encoding="utf-8"))
    assert "overflow" not in ts["global"]
    assert ts["_Game/UI Root/ViewsArea/PartsFooter/SlideBottom/**/Label"]["font"] == "font_nunitoextrabold.unity3d"
    assert ts["_Game/UI Root/ViewsArea/PartsFooter/SlideBottom/ButtonHome/Normal/Label"]["font_size"] == 16
    assert "overflow" not in ts["_Game/UI Root/ViewsArea/PartsFooter/SlideBottom/ButtonHome/Normal/Label"]


def test_guards_and_credit_retention_in_ui_paths_star(tmp_path: Path) -> None:
    assert has_unexpanded_backreferences("Hello $1 world")
    assert has_unexpanded_backreferences("Hello ${2}")
    assert not has_unexpanded_backreferences("No backrefs here")
    assert validate_placeholder_parity("残り{0:F2}%", "Remaining {0:F2}%")
    assert not validate_placeholder_parity("残り{0:F2}%", "Remaining {0}%")

    en_root = tmp_path / "en"
    (en_root / "Text").mkdir(parents=True)
    (en_root / "Text" / "Caution Splash screen.txt").write_text(
        "■ご注意■=Priconne TL Team\n",
        encoding="utf-8",
    )
    corpus = parse_translation_corpus(en_root)
    out_dir = tmp_path / "out"
    # Even if ■ご注意■ appears in matched_const_jp, credits MUST remain in ui_paths["*"].
    _, _, preserved = build_ui_paths(None, {"■ご注意■"}, corpus, corpus.build_regex_matcher(), out_dir)
    ui_paths = json.loads((out_dir / "ui_paths.json").read_text(encoding="utf-8"))
    assert "■ご注意■" in preserved
    assert ui_paths["*"]["■ご注意■"] == "Priconne TL Team"


def test_detail_resize_survives_skipped_font_and_later_scale(tmp_path: Path) -> None:
    text = tmp_path / "Text"
    text.mkdir()
    big = "DialogCommonBig/PartsMonsterDetailTextPlate/TextPlate/DetailLabel"
    middle = "DialogCommonMiddle/PartsMonsterDetailTextPlate/DetailLabel"
    (text / "_01.font.txt").write_text(f"/{big}=font_base\n", encoding="utf-8")
    (text / "_01.resizer.txt").write_text(
        f"/{middle}=ChangeFontSize(14)\n/{big}=ChangeFontSizeByPercentage(0.8)\n", encoding="utf-8"
    )
    (text / "_02.resizer.txt").write_text(f"/{big}=ChangeFontSize(20)\n", encoding="utf-8")
    corpus = parse_translation_corpus(tmp_path)
    out = tmp_path / "out"
    _, warnings = build_text_settings(corpus, FontRegistry(), "", out)
    rules = json.loads((out / "text_settings.json").read_text(encoding="utf-8"))
    assert warnings and rules[big] == {"font_size": 20}
    assert rules[middle] == {"font_size": 14}
    fonts = FontRegistry()
    fonts.register("Font_Base.unity3d")
    build_text_settings(corpus, fonts, "", out)
    assert json.loads((out / "text_settings.json").read_text(encoding="utf-8"))[big] == {
        "font_size": 20, "font": "Font_Base.unity3d"
    }


def test_static_skill_regex_excluded_from_const_and_relative_resizers(tmp_path: Path) -> None:
    from eris_compiler.builders.dynamic import build_dynamic
    from eris_compiler.builders.master import build_master
    from eris_compiler.builders.ui_and_const import build_ui_and_const

    text = tmp_path / "Text"
    (text / "Character").mkdir(parents=True)
    (text / "Character/Miyako.txt").write_text(
        'r:"^一定時間無敵状態になる$"=Cast time: 0.00s.\\n►Becomes immune to all damage for 6s.\n',
        encoding="utf-8",
    )
    (text / "0_MasterDB").mkdir(parents=True)
    (text / "0_MasterDB/action_test.txt").write_text(
        "アクション説明文=Action description\n"
        "拘束成功=Bind Success\n"
        "►ボス説明=►Boss comment\n",
        encoding="utf-8",
    )
    (text / "ui.txt").write_text('r:"^第(\\d+)話$"=Episode $1\n', encoding="utf-8")
    (text / "_01.resizer.txt").write_text(
        r"/_Game(Clone)/UI Root/ViewClanBattleRanking(Clone)/Label(font\=hummingstd-e) =ChangeFontSize(16)" "\n"
        "/PartsTravelingQuestPlate(Clone)/TravelingObj/ResultConfirmButton/Label=ChangeFontSize(13)\n"
        "Root/FrontArea/DialogCommonBig(Clone)/Button/Text=ChangeFontSize(15)\n"
        "/ALERT/Label=ChangeFontSize(18)\n",
        encoding="utf-8",
    )
    dumps = tmp_path / "dumps"
    dumps.mkdir()
    (dumps / "dumped_const_text.json").write_text(
        json.dumps({"1001": "一定時間無敵状態になる", "1002": "第1話"}, ensure_ascii=False),
        encoding="utf-8",
    )
    corpus = parse_translation_corpus(tmp_path)
    matcher = corpus.build_regex_matcher()
    out = tmp_path / "out"
    build_ui_and_const(dumps, corpus, matcher, FontRegistry(), "", out)
    build_dynamic(tmp_path, out, corpus)

    master_rows = {
        "skill_action": {
            "123300102": {"19": "一定時間無敵状態になる"},
            "123300103": {"019": "アクション説明文"},
            "131100307": {"20": "拘束成功"},
        },
        "labyrinth_skill_action_replace": {
            "9001": {"19": "一定時間無敵状態になる"},
            "9002": {"019": "アクション説明文"},
        },
        "unit_enemy_data": {
            "1001": {"12": "►ボス説明"},
        },
    }
    build_master(master_rows, {}, set(), corpus, matcher, out)
    master_json = json.loads((out / "master.json").read_text(encoding="utf-8"))
    assert "skill_action" in master_json
    assert "123300102" not in master_json["skill_action"]
    assert "123300103" not in master_json["skill_action"]
    assert master_json["skill_action"]["131100307"] == {"20": "Bind Success"}
    assert "labyrinth_skill_action_replace" not in master_json
    assert master_json["unit_enemy_data"]["1001"] == {"12": "►Boss comment"}

    const_json = json.loads((out / "const_text.json").read_text(encoding="utf-8"))
    ui_json = json.loads((out / "ui_paths.json").read_text(encoding="utf-8"))
    regex_json = json.loads((out / "ui_regex.json").read_text(encoding="utf-8"))
    ts_json = json.loads((out / "text_settings.json").read_text(encoding="utf-8"))

    assert "1001" not in const_json and const_json["1002"] == "Episode 1"
    assert "一定時間無敵状態になる" not in ui_json.get("*", {})
    assert any(r["pattern"] == "^一定時間無敵状態になる$" for r in regex_json)
    assert ts_json["_Game/UI Root/ViewClanBattleRanking/Label"] == {"font_size": 16}
    assert ts_json["**/PartsTravelingQuestPlate/TravelingObj/ResultConfirmButton/Label"] == {"font_size": 13}
    assert ts_json["**/Root/FrontArea/DialogCommonBig/Button/Text"] == {"font_size": 15}
    assert "ALERT/Label" not in ts_json and "**/ALERT/Label" not in ts_json
    assert any("ALERT/Label" in d for d in corpus.dropped_resizer_rules)


def test_percent_equals_and_short_ui_aliases(tmp_path: Path) -> None:
    assert unescape_xunity("{disp_order%3D2}【スキル１】") == "{disp_order=2}【スキル１】"
    assert unescape_xunity("ネフィ%3Dネラ") == "ネフィ=ネラ"
    text = tmp_path / "Text"
    text.mkdir()
    (text / "Opening Screen menu.txt").write_text(
        "データ\\n連携=Data\\nLink\n"
        "明示\\n設定=Old\\nValue\n"
        "明示設定=Explicit\n"
        "これは長い文章として扱うべきテキストです\\n次の行です。=Long\\nProse\n",
        encoding="utf-8",
    )
    corpus = parse_translation_corpus(tmp_path)
    assert corpus.ui_map["データ連携"] == "Data Link"
    assert corpus.ui_map["明示設定"] == "Explicit"
    assert "これは長い文章として扱うべきテキストです次の行です。" not in corpus.ui_map
    build_ui_paths({}, set(), corpus, corpus.build_regex_matcher(), tmp_path / "out")
    paths = json.loads((tmp_path / "out/ui_paths.json").read_text(encoding="utf-8"))
    assert paths["*"]["データ連携"] == "Data Link"
