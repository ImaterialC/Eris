from __future__ import annotations

import struct
from pathlib import Path
import hashlib
import json
import os

import pytest

from eris_compiler.builders.assets import build_bundles, build_fonts
from eris_compiler.unityfs import is_font_bundle_compatible, parse_unityfs_header_bytes


def _make_unityfs(unity_ver: str, fmt_ver: int) -> bytes:
    return (
        b"UnityFS\x00"
        + struct.pack(">I", fmt_ver)
        + b"5.x.x\x00"
        + unity_ver.encode("ascii")
        + b"\x00"
        + b"\x00" * 24
    )


def test_unityfs_header_parsing_and_compatibility() -> None:
    hdr_u6 = parse_unityfs_header_bytes(_make_unityfs("2018.4.30f1", 6))
    assert hdr_u6.valid and hdr_u6.format_version == 6 and hdr_u6.major_version == 2018
    assert not is_font_bundle_compatible(hdr_u6, 6000)

    hdr_u6000 = parse_unityfs_header_bytes(_make_unityfs("6000.0.62f1", 8))
    assert hdr_u6000.valid and hdr_u6000.format_version == 8 and hdr_u6000.major_version == 6000
    assert is_font_bundle_compatible(hdr_u6000, 6000)

    assert not parse_unityfs_header_bytes(b"NOT_UNITYFS_DATA").valid
    assert not parse_unityfs_header_bytes(b"UnityFS\x00\x00\x00\x00\x08").valid


def test_build_fonts_skips_legacy_and_reroutes_storydata(tmp_path: Path) -> None:
    en_root = tmp_path / "en"
    font_dir = en_root / "Font"
    manual_dir = font_dir / "Manual" / "KururuX"
    manual_dir.mkdir(parents=True)

    (font_dir / "font_base.unity3d").write_bytes(_make_unityfs("6000.0.62f1", 8))
    (font_dir / "font_nunitobold.unity3d").write_bytes(_make_unityfs("2018.4.30f1", 6))
    (manual_dir / "storydata_1419001.unity3d").write_bytes(_make_unityfs("2018.4.36f1", 6))

    out_dir = tmp_path / "out"
    res = build_fonts(en_root, out_dir, target_unity_major=6000, verify_font_objects=False)

    assert res.included_fonts == ["font_base.unity3d"]
    assert len(res.skipped_fonts) == 1
    assert res.skipped_fonts[0]["file"] == "font_nunitobold.unity3d"
    assert [p.name for p in res.rerouted_story_bundles] == ["storydata_1419001.unity3d"]
    assert (out_dir / "fonts" / "font_base.unity3d").is_file()
    assert not (out_dir / "fonts" / "font_nunitobold.unity3d").exists()
    assert not (out_dir / "fonts" / "storydata_1419001.unity3d").exists()


def test_build_bundles_prefers_full_lipsync_over_partial(tmp_path: Path) -> None:
    en_root = tmp_path / "en"
    full_dir = en_root / "RedirectedResources" / "Legacy_Global" / "lipsync_love"
    part_dir = en_root / "RedirectedResources" / "Legacy_Global" / "lipsync_love_Partial"
    full_dir.mkdir(parents=True)
    part_dir.mkdir(parents=True)

    full_bytes = _make_unityfs("2018.4.36f1", 6) + b"FULL"
    part_bytes = _make_unityfs("2018.4.36f1", 6) + b"PART"
    (full_dir / "lipsyncothers_lipsync_love_1004.unity3d").write_bytes(full_bytes)
    (part_dir / "lipsyncothers_lipsync_love_1004.unity3d").write_bytes(part_bytes)
    (en_root / "RedirectedResources" / "storydata_movie_200000103.unity3d").write_bytes(
        _make_unityfs("2018.4.36f1", 6)
    )

    out_dir = tmp_path / "out"
    res = build_bundles(en_root, out_dir)
    assert sorted(res.staged_bundles) == [
        "lipsyncothers_lipsync_love_1004.unity3d",
        "storydata_movie_200000103.unity3d",
    ]
    assert (out_dir / "bundles" / "lipsyncothers_lipsync_love_1004.unity3d").read_bytes() == full_bytes
    assert len(res.deduplicated_bundles) == 1
    assert "lipsync_love_Partial" in res.deduplicated_bundles[0]["dropped"]


def test_only_verified_android_fonts_get_runtime_digest(tmp_path: Path, monkeypatch) -> None:
    from types import SimpleNamespace

    import UnityPy

    src = tmp_path / "en" / "Font"
    src.mkdir(parents=True)
    out = tmp_path / "out"
    out.mkdir()
    bundle = _make_unityfs("6000.0.62f1", 8)
    (src / "font_base.unity3d").write_bytes(bundle)
    asset = SimpleNamespace(target_platform=13)
    font = SimpleNamespace(type=SimpleNamespace(name="Font"), read=lambda: SimpleNamespace(m_Name="Nunito"))
    monkeypatch.setattr(UnityPy, "load", lambda _: SimpleNamespace(assets=[asset], objects=[font]))
    result = build_fonts(src.parent, out, target_unity_major=6000)
    assert result.included_fonts == ["font_base.unity3d"]
    digest = out / "android_fonts.sha256"
    assert digest.read_text().splitlines() == [hashlib.sha256(bundle).hexdigest()]
    asset.target_platform = 19
    result = build_fonts(src.parent, out, target_unity_major=6000)
    assert not result.included_fonts and "19" in result.skipped_fonts[0]["reason"]
    assert not digest.exists() and not (out / "fonts" / "font_base.unity3d").exists()


def test_unpinned_windows_font_is_never_converted() -> None:
    from eris_compiler.builders.nunito import convert_nunito

    with pytest.raises(ValueError, match="unrecognized"):
        convert_nunito("font_base.unity3d", _make_unityfs("6000.0.62f1", 8))


def test_shop_missing_state_respects_upstream(tmp_path: Path) -> None:
    from eris_compiler.builders.assets import FontRegistry
    from eris_compiler.builders.ui_and_const import build_text_settings
    from eris_compiler.xunity_parser import ParsedCorpus

    corpus = ParsedCorpus()
    root = "_Game/UI Root/ViewsArea/View/ViewShop/Main/"
    tab = "SlideRight/AnchorRight/TabPos/PartsShopTab04/ConnectShopTab/TabButton_8/State_"
    for path in (root + tab + "Normal/Label", root + tab + "Active/Label", root + "WidgetOff/" + tab + "Normal/Label"):
        corpus.ui_resizer_rules[path] = {"font_size": 13}
    missing = root + "WidgetOff/" + tab + "Active/Label"
    for expected in (13, 12):
        if expected == 12:
            corpus.ui_resizer_rules[missing] = {"font_size": 12}
        build_text_settings(corpus, FontRegistry(), "", tmp_path)
        assert json.loads((tmp_path / "text_settings.json").read_text())[missing]["font_size"] == expected


def test_nunito_roundtrip_and_registration(tmp_path: Path, monkeypatch) -> None:
    import UnityPy
    from eris_compiler.builders.nunito import NUNITO, convert_nunito
    from eris_compiler.builders.ui_and_const import build_text_settings
    from eris_compiler.xunity_parser import ParsedCorpus

    root = Path(os.environ.get("PRICONNE_TL_ROOT", "C:/[Gacha]/PriconneRe-TL"))
    src = root / "src/BepInEx/Translation/en/Font"
    if not src.is_dir() and "PRICONNE_TL_ROOT" not in os.environ:
        pytest.skip("set PRICONNE_TL_ROOT to the audited upstream checkout")
    local = tmp_path / "en/Font"
    local.mkdir(parents=True)
    for name in NUNITO:
        (local / name).write_bytes((src / name).read_bytes())
    out = tmp_path / "core"
    result = build_fonts(local.parent, out)
    assert result.included_fonts == list(NUNITO)
    hashes = set()
    for name, (_, _, expected) in NUNITO.items():
        assert not (out / "fonts" / name).exists()
        raw = (out / "fonts/glyph-v1" / name).read_bytes()
        hashes.add(hashlib.sha256(raw).hexdigest())
        env = UnityPy.load(raw)
        asset, = env.assets
        assert int(asset.target_platform) == 13
        assert [e.path for e in asset.externals] == ["Library/unity default resources"]
        trees = {o.type.name: o.read_typetree() for o in env.objects}
        font, bundle = trees["Font"], trees["AssetBundle"]
        assert hashlib.sha256(bytes(font["m_FontData"])).hexdigest() == expected
        assert not font["m_FallbackFonts"] and not bundle["m_Dependencies"]
        assert bundle["m_Name"] == bundle["m_AssetBundleName"] == name
        assert len(bundle["m_PreloadTable"]) == 4
        assert all(item["preloadSize"] == 4 for _, item in bundle["m_Container"])
    assert set((out / "android_fonts.sha256").read_text().splitlines()) == hashes
    corpus = ParsedCorpus()
    corpus.ui_font_rules["Footer/**/Label"] = "font_nunitoextrabold"
    build_text_settings(corpus, result.registry, "font_base", out)
    settings = json.loads((out / "text_settings.json").read_text())
    assert settings["global"]["font"] == "font_base.unity3d"
    assert settings["Footer/**/Label"]["font"] == "font_nunitoextrabold.unity3d"
    face, digest, _ = NUNITO[name]
    monkeypatch.setitem(NUNITO, name, (face, digest, "0" * 64))
    with pytest.raises(ValueError, match="TTF digest"):
        convert_nunito(name, (local / name).read_bytes())
