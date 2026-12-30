import hashlib
import json

from PIL import Image

from eris_compiler import cdn_texture_catalog as cdn


def test_delta_keeps_samples_local_and_replays_cold_votes(tmp_path, monkeypatch):
    en = tmp_path / "en"
    folder = en / "Texture/Event/104"
    folder.mkdir(parents=True)
    for name in ("button", "title"):
        Image.new("RGBA", (4, 4), "red").save(folder / f"{name}.png")
    rules = json.loads((cdn.DATA / "texture_scope_rules.json").read_bytes())
    root = tmp_path / "manifest/manifest_assetmanifest"
    root.parent.mkdir()
    (tmp_path / "a").mkdir()
    lines = []
    for number, content in [(10221, b"blue"), (10222, b"red")]:
        path = f"a/seven_eventdata_{number}.unity3d"
        (tmp_path / path).write_bytes(content)
        lines.append(f"{path},{hashlib.md5(content).hexdigest()},ab,0,{len(content)}")
    root.write_text("\n".join(lines))

    def inspect(data, guarded, names):
        images = {n: Image.new("RGBA", (4, 4), data.decode()) for n in names}
        textures = {n: dict(width=4, height=4, jp_group=cdn.digest(data)) for n in names}
        return textures, [], images, ["unrelated"]

    monkeypatch.setattr(cdn, "inspect_bundle", inspect)
    base = dict(platform="Android", bundles={})
    catalog, _ = cdn.fetch_cdn_delta_bundles(base, rules, en, "1", tmp_path, tmp_path, live=False)
    state = json.loads((tmp_path / "Android/inventory.json").read_bytes())
    assert len(state["samples"]) == 2
    assert len(catalog["folders"]["Texture/Event/104"]) == 2
    seed = tmp_path / "seed.json"
    cdn.save_catalog(seed, catalog)
    assert not any(token in seed.read_bytes() for token in (b"samples", b"unindexed", b"unrelated"))
    assert cdn.load_catalog(seed) == catalog
    replay, stats = cdn.fetch_cdn_delta_bundles(catalog, rules, en, "1", tmp_path / "cold", tmp_path, live=False)
    assert stats["reused"] == 2 and replay == catalog

    # A changed competitor forces fresh votes even for an unchanged winning bundle.
    content = b"green"
    (tmp_path / "a/seven_eventdata_10222.unity3d").write_bytes(content)
    lines[1] = f"a/seven_eventdata_10222.unity3d,{hashlib.md5(content).hexdigest()},ab,0,{len(content)}"
    root.write_text("\n".join(lines))
    changed, stats = cdn.fetch_cdn_delta_bundles(catalog, rules, en, "2", tmp_path / "cold", tmp_path, live=False)
    assert stats["invalidated"] == 1 and not changed["folders"]
    state = json.loads((tmp_path / "cold/Android/inventory.json").read_bytes())
    assert set(state["samples"]) == {cdn.digest(b"blue"), cdn.digest(b"green")}


def test_committed_unit_overlap_has_one_verified_owner():
    path = cdn.DATA / "texture_bundle_catalog.json"
    assert b'"samples"' not in path.read_bytes() and b'"unindexed"' not in path.read_bytes()
    inventory = cdn.inventory(cdn.load_catalog(path))
    serif = {k: v for k, v in inventory.items() if k.startswith("chara_serif_") and k.endswith("_05")}
    assert len(serif) >= 72
    for name, candidates in serif.items():
        assert set(candidates) == {"unit_" + name}
