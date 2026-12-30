from __future__ import annotations

import base64
import json
import struct
from pathlib import Path

from eris_compiler.builders.stories import build_stories
from eris_compiler.builders.textures import build_textures
from eris_compiler.config import BuildOptions, PackProfile
from eris_compiler.story_binary import decode_story_blocks, story_relative_path
from eris_compiler.xunity_parser import parse_translation_corpus


def _encode_arg(text: str) -> bytes:
    b = bytearray(base64.b64encode(text.encode("utf-8")))
    for k in range(0, len(b), 3):
        b[k] = 255 - b[k]
    return struct.pack(">i", len(b)) + bytes(b)


def _encode_cmd(cmd_id: int, args: list[str]) -> bytes:
    out = struct.pack(">h", cmd_id)
    for a in args:
        out += _encode_arg(a)
    out += struct.pack(">i", 0)
    return out


def test_story_binary_decodes_to_trans_schema_and_rel_path() -> None:
    raw = b"".join([
        _encode_cmd(0, ['Episode \\"1\\"']),
        _encode_cmd(6, ["Pecorine", 'Hello {playername}! We fight as \\"characters.\\"']),
        _encode_cmd(6, ["Pecorine", '\\\\ I AM A CYBORG. Ready to give \\"OK\\"?']),
        _encode_cmd(11, ['Say \\"Yes!\\"']),
        _encode_cmd(10, []),
    ])
    tl = decode_story_blocks(raw, 1001001)
    assert tl is not None
    assert tl["story_id"] == 1001001
    assert tl["title"] == 'Episode "1"'
    assert len(tl["text_block_list"]) == 1
    blk = tl["text_block_list"][0]
    assert blk["name"] == "" and blk["text"] == ""
    assert blk["trans_name"] == "Pecorine"
    assert blk["trans_text"] == 'Hello {0}! We fight as "characters."\n\\\\ I AM A CYBORG. Ready to give "OK"?'
    assert blk["choice_data_list"] == ['Say "Yes!"']
    assert story_relative_path("1001001") == "10/1001/storytimeline_1001001.json"


def test_story_dict_rejects_introduced_placeholders_but_allows_dropped_playername(tmp_path: Path) -> None:
    en_root = tmp_path / "en"
    home_dir = en_root / "Text" / "Home Screen"
    story_dir = en_root / "Text" / "Story"
    home_dir.mkdir(parents=True)
    story_dir.mkdir(parents=True)

    (home_dir / "Nephi_HS.txt").write_text(
        "騎士殿が相手であれば懐きましょうぞ=If it's to {playername}, she'll become attached.\n"
        "おはよう、{playername}くん=Good morning, {playername}-kun\n",
        encoding="utf-8",
    )
    (story_dir / "Sample.txt").write_text(
        "{playername}くん、ありがとう=Knight-kun, thank you\n"
        "時は遡る=Rewind time back to {playername}\n",
        encoding="utf-8",
    )

    corpus = parse_translation_corpus(en_root)
    out_dir = tmp_path / "out"
    build_stories(en_root, None, corpus, corpus.build_regex_matcher(), [], "full", out_dir, story_sources={})
    story_dict = json.loads((out_dir / "story.json").read_text(encoding="utf-8"))

    # Introduced `{0}` absent from JP source must be excluded.
    assert "騎士殿が相手であれば懐きましょうぞ" not in story_dict
    assert "時は遡る" not in story_dict
    # Balanced `{0}` -> `{0}` and dropped `{0}` -> "Knight-kun" are preserved.
    assert story_dict["おはよう、{0}くん"] == "Good morning, {0}-kun"
    assert story_dict["{0}くん、ありがとう"] == "Knight-kun, thank you"


def test_textures_atlas_normalization_foramd_skip_and_collision_policy(tmp_path: Path) -> None:
    en_root = tmp_path / "en"
    atlas_src = en_root / "Other" / "atlases"
    atlas_src.mkdir(parents=True)
    (atlas_src / "AtlasSixStar.json").write_text(
        json.dumps({
            "mSprites": [{
                "name": "star",
                "x": 1, "y": 2, "width": 3, "height": 4,
                "borderLeft": 5, "borderRight": 6, "borderTop": 7, "borderBottom": 8,
            }]
        }),
        encoding="utf-8",
    )
    (atlas_src / "AtlasSixStar [AAA111].png").write_bytes(b"ATLASPNG")

    tex_src = en_root / "Texture"
    (tex_src / "ForAMD").mkdir(parents=True)
    (tex_src / "ForAMD" / "ignored [111].png").write_bytes(b"AMD")
    (tex_src / "Banner").mkdir(parents=True)
    (tex_src / "Banner" / "source [222].psd").write_bytes(b"PSD")

    # Identical-byte duplicate -> deduplicated to 1 file.
    (tex_src / "Battle").mkdir(parents=True)
    (tex_src / "Text Pop").mkdir(parents=True)
    (tex_src / "Battle" / "skip_btn [AAA-BBB].png").write_bytes(b"SAME")
    (tex_src / "Text Pop" / "skip_btn [AAA-BBB].png").write_bytes(b"SAME")

    # Same XUnity source hash re-encode -> deterministic winner (Event/100 > Event/99).
    (tex_src / "Event" / "100").mkdir(parents=True)
    (tex_src / "Event" / "99").mkdir(parents=True)
    (tex_src / "Event" / "100" / "banner_shared [DEAD-111].png").write_bytes(b"REENC_NEW")
    (tex_src / "Event" / "99" / "banner_shared [DEAD-222].png").write_bytes(b"REENC_OLD")

    # Ambiguous cross-event collision (different bytes AND different source hashes) -> quarantined!
    (tex_src / "Event" / "100" / "Btn_EvQuest [111111].png").write_bytes(b"EV100")
    (tex_src / "Event" / "99" / "Btn_EvQuest [222222].png").write_bytes(b"EV99")

    profile = PackProfile(id="test", name="Test", language="en")
    out_dir = tmp_path / "out"
    res = build_textures(en_root, out_dir, profile, collision_policy="skip-ambiguous")

    atlas_obj = json.loads((out_dir / "textures" / "Atlas" / "AtlasSixStar.json").read_text(encoding="utf-8"))
    assert "mSprites" not in atlas_obj
    sp = atlas_obj["sprites"][0]
    assert "border" not in sp
    assert (sp["borderLeft"], sp["borderRight"], sp["borderTop"], sp["borderBottom"]) == (5, 6, 7, 8)
    assert (out_dir / "textures" / "Atlas" / "AtlasSixStar.png").is_file()

    assert not (out_dir / "textures" / "Texture2D" / "ForAMD").exists()
    assert not list((out_dir / "textures").rglob("*.psd"))
    assert res.texture2d_count == 2  # skip_btn + banner_shared only
    assert [q["stem"] for q in res.quarantined_ambiguous_textures] == ["Btn_EvQuest"]
    assert len(res.deduplicated_textures) == 2


def test_textures_test_mode_allowlist_and_full_override(tmp_path: Path) -> None:
    en_root = tmp_path / "en"
    atlas_src = en_root / "Other" / "atlases"
    atlas_src.mkdir(parents=True)
    for name, h in (("AtlasTitle", "E98931A547"), ("AtlasCommon", "2CE29CD1AB")):
        (atlas_src / f"{name}.json").write_text(json.dumps({"mSprites": []}), encoding="utf-8")
        (atlas_src / f"{name} [{h}].png").write_bytes(b"PNG")

    tex_src = en_root / "Texture"
    (tex_src / "Banner" / "Sub").mkdir(parents=True)
    (tex_src / "Battle").mkdir(parents=True)
    (tex_src / "Banner" / "banner_20000 [AE7D8B1397].png").write_bytes(b"B1")
    (tex_src / "Banner" / "Sub" / "banner_extra [112233].png").write_bytes(b"B2")
    (tex_src / "Battle" / "battle_skip [445566].png").write_bytes(b"BAT")

    profile = PackProfile(
        id="test",
        name="Test",
        language="en",
        texture_test_mode=True,
        test_include_atlas_stems=["AtlasTitle"],
        test_include_texture_dirs=["Banner"],
    )

    opts_test = BuildOptions(retl_dir=tmp_path, out_dir=tmp_path / "out_test", profile=profile)
    assert opts_test.effective_texture_test_mode is True
    res_test = build_textures(
        en_root,
        tmp_path / "out_test",
        profile,
        include_atlas_stems=opts_test.effective_include_atlas_stems,
        include_texture_dirs=opts_test.effective_include_texture_dirs,
    )
    assert (res_test.atlas_png_count, res_test.atlas_json_count, res_test.texture2d_count) == (1, 1, 2)
    assert (tmp_path / "out_test" / "textures" / "Atlas" / "AtlasTitle.png").is_file()
    assert (tmp_path / "out_test" / "textures" / "Atlas" / "AtlasTitle.json").is_file()
    assert not (tmp_path / "out_test" / "textures" / "Atlas" / "AtlasCommon.png").exists()
    assert (tmp_path / "out_test" / "textures" / "Texture2D" / "Banner" / "banner_20000.png").is_file()
    assert not (tmp_path / "out_test" / "textures" / "Texture2D" / "Battle").exists()

    opts_full = BuildOptions(retl_dir=tmp_path, out_dir=tmp_path / "out_full", profile=profile, full_textures=True)
    assert opts_full.effective_texture_test_mode is False
    res_full = build_textures(
        en_root,
        tmp_path / "out_full",
        profile,
        include_atlas_stems=opts_full.effective_include_atlas_stems,
        include_texture_dirs=opts_full.effective_include_texture_dirs,
    )
    assert (res_full.atlas_png_count, res_full.atlas_json_count, res_full.texture2d_count) == (2, 2, 3)
