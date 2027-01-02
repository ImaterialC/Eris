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


def test_jp_donor_blocked_with_stamp_archives(tmp_path: Path) -> None:
    from eris_compiler.cli import main

    donor = tmp_path / "FOT-HummingStd-D.otf"
    donor.write_bytes(b"OTTO")
    with pytest.raises(SystemExit) as exc:
        main([
            "build",
            "--profile", str(tmp_path / "p.json"),
            "--retl-dir", str(tmp_path),
            "--out", str(tmp_path / "out"),
            "--jp-donor", str(donor),
            "--stamp-archives",
        ])
    assert exc.value.code == 2


def test_composite_font_build_from_pinned_donors(tmp_path: Path) -> None:
    pytest.importorskip("fontTools")
    import io
    import UnityPy
    from fontTools.ttLib import TTFont
    from eris_compiler.builders.composite_font import REQUIRED_CODEPOINTS, extract_bmp_cmap_ranges
    from eris_compiler.builders.nunito import NUNITO

    donor_dir_env = os.environ.get("ERIS_DONOR_FONTS_DIR")
    root = Path(os.environ.get("PRICONNE_TL_ROOT", "C:/[Gacha]/PriconneRe-TL"))
    src = root / "src/BepInEx/Translation/en/Font"
    if not donor_dir_env or not Path(donor_dir_env).is_dir() or not src.is_dir():
        pytest.skip("set ERIS_DONOR_FONTS_DIR and PRICONNE_TL_ROOT to test composite font compilation")
    local = tmp_path / "en/Font"
    local.mkdir(parents=True)
    for name in NUNITO:
        (local / name).write_bytes((src / name).read_bytes())
    out = tmp_path / "core"
    res = build_fonts(local.parent, out, donor_fonts_dir=Path(donor_dir_env), corpus_extra_kanji={ord("漢")})
    assert res.composite_fonts and not res.proprietary_local_font
    cov = json.loads((out / "fonts/composite-v1/coverage.json").read_text(encoding="utf-8"))
    assert cov["schema_version"] == 1 and set(cov["fonts"]) == set(NUNITO)
    assert cov["fonts"]["font_nunitoextrabold.unity3d"]["glyph_count"] < cov["fonts"]["font_base.unity3d"]["glyph_count"]
    for name in NUNITO:
        raw = (out / "fonts/composite-v1" / name).read_bytes()
        assert not (out / "fonts/glyph-v1" / name).exists()
        env = UnityPy.load(raw)
        asset, = env.assets
        assert int(asset.target_platform) == 13
        ttf = next(bytes(o.read_typetree()["m_FontData"]) for o in env.objects if o.type.name == "Font")
        ranges = extract_bmp_cmap_ranges(ttf)
        assert ranges == cov["fonts"][name]["ranges"]
        covered = {cp for lo, hi in ranges for cp in range(lo, hi + 1)}
        assert all(cp in covered for cp in REQUIRED_CODEPOINTS)
        tt = TTFont(io.BytesIO(ttf), recalcTimestamp=False)
        cmap = tt.getBestCmap() or {}
        glyf = tt["glyf"]
        cap_h = float(getattr(tt["OS/2"], "sCapHeight", 0) or 0)
        if cap_h <= 0 and ord("H") in cmap:
            gh = glyf[cmap[ord("H")]]
            gh.recalcBounds(glyf)
            cap_h = float(gh.yMax)
        arrow_g = glyf[cmap[0x25BA]]
        arrow_g.recalcBounds(glyf)
        aw = float(arrow_g.xMax - arrow_g.xMin)
        ah = float(arrow_g.yMax - arrow_g.yMin)
        assert 0.80 <= (aw / ah) <= 1.15, f"{name}: U+25BA aspect w/h={aw/ah:.3f} out of bounds"
        assert 0.60 <= (ah / cap_h) <= 0.78, f"{name}: U+25BA height h/cap={ah/cap_h:.3f} out of bounds"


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
