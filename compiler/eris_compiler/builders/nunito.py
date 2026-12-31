"""Narrow, byte-pinned conversion for the two audited dynamic Nunito bundles."""
from __future__ import annotations

from hashlib import sha256

# Source bundle and embedded TTF, independently verified on both sides of serialization.
NUNITO = {
    "font_base.unity3d": (
        "Nunito-Bold",
        "4c539a3d915879dc18131f08a199005cf3e72e7ca89885ea40b897ff0f6e4d84",
        "956006994b1c6d9e3edee60605d1e64953f8ba4c2265076ebeeaee3190db57ce",
    ),
    "font_nunitoextrabold.unity3d": (
        "Nunito-ExtraBold",
        "1b2f37c36f291eb09fba374b3554a2bde19d7f188f92ecda52484140d068dacd",
        "33db974ad9ea4ba61e74f99a5e909f0cefab2a77d02d368960f88c199e51a08a",
    ),
}
_SCHEMA = {
    "Font": "6a15532222689268bc8a148f4e84e7ab",
    "AssetBundle": "97da5f4688e45a57c8b42d4f42497297",
    "Material": "c60098ac66a28b50aa0580db11bf018c",
    "Texture2D": "4646d2d1d56c2968fe29697e1cbff20c",
}
_BOLD = "font_nunitobold.unity3d"
_CAB = "CAB-77103e42ae2a3c5782b088b13e154dcc"


def _ptr(file_id: int, path_id: int) -> dict[str, int]:
    return {"m_FileID": file_id, "m_PathID": path_id}


def _validate(env, filename: str, target: int):
    face, _, ttf_hash = NUNITO[filename]
    assets, = env.assets
    if (env.file.version != 8 or len(env.file.files) != 1 or assets.header.version != 22
            or assets.unity_version != "6000.0.62f1" or int(assets.target_platform) != target):
        raise ValueError("unexpected Nunito bundle format or platform")
    objects = {o.type.name: o for o in assets.objects.values()}
    if len(assets.objects) != 4 or {k: o.serialized_type.old_type_hash.hex()
                                   for k, o in objects.items()} != _SCHEMA:
        raise ValueError("unexpected Nunito object types or schema")
    trees = {k: o.read_typetree() for k, o in objects.items()}
    font, bundle = trees["Font"], trees["AssetBundle"]
    mat, tex = trees["Material"], trees["Texture2D"]
    if font["m_Name"] != face or sha256(bytes(font["m_FontData"])).hexdigest() != ttf_hash:
        raise ValueError("Nunito name or TTF digest mismatch")

    external = target == 19 and face == "Nunito-ExtraBold"
    resources = ["Library/unity default resources"]
    if external:
        resources.append(f"archive:/{_CAB}/{_CAB}")
    dependency = [_ptr(2, 2018872051021174466)] if external else []
    internal = _BOLD if target == 19 and face == "Nunito-Bold" else filename
    if ([e.path for e in assets.externals] != resources
            or bundle["m_Dependencies"] != ([_BOLD] if external else [])
            or bundle["m_Name"] != internal or bundle["m_AssetBundleName"] != internal
            or font["m_FallbackFonts"] != ([_ptr(0, 0)] * 2 + dependency if target == 19 else [])):
        raise ValueError("unexpected Nunito dependencies")
    material, direct, texture = [_ptr(0, objects[k].path_id) for k in ("Material", "Font", "Texture2D")]
    shader = _ptr(1, 10101)
    if (font["m_DefaultMaterial"] != material or font["m_Texture"] != texture
            or mat["m_Shader"] != shader
            or mat["m_SavedProperties"]["m_TexEnvs"][0][1]["m_Texture"] != texture
            or tex["m_Width"] or tex["m_Height"] or tex["image data"] or tex["m_PlatformBlob"]
            or tex["m_StreamData"] != {"offset": 0, "size": 0, "path": ""}):
        raise ValueError("unexpected Nunito material or atlas")
    preload = [shader, material, direct, texture] + dependency
    if (bundle["m_PreloadTable"] != preload or len(bundle["m_Container"]) != 3
            or bundle["m_MainAsset"]["asset"] != _ptr(0, 0)):
        raise ValueError("invalid Nunito preload table")
    for (key, item), ref in zip(bundle["m_Container"], (direct, material, texture)):
        if (not key.endswith("/" + face.lower() + ".ttf") or item["asset"] != ref
                or item["preloadIndex"] != 0 or item["preloadSize"] != len(preload)):
            raise ValueError("invalid Nunito container")
    return assets, objects, trees


def convert_nunito(filename: str, raw: bytes) -> bytes:
    import UnityPy

    if filename not in NUNITO or sha256(raw).hexdigest() != NUNITO[filename][1]:
        raise ValueError("unrecognized Windows font bundle")
    env = UnityPy.load(raw)
    assets, objects, trees = _validate(env, filename, 19)
    # UnityPy's SerializedFile.save writes this integer, not the target_platform enum.
    assets._m_target_platform = 13
    del assets.externals[1:]
    trees["Font"]["m_FallbackFonts"] = []
    bundle = trees["AssetBundle"]
    bundle["m_Name"] = bundle["m_AssetBundleName"] = filename
    bundle["m_Dependencies"] = []
    del bundle["m_PreloadTable"][4:]
    for _, item in bundle["m_Container"]:
        item["preloadSize"] = len(bundle["m_PreloadTable"])
    for kind in ("Font", "AssetBundle"):
        objects[kind].save_typetree(trees[kind])
    result = env.file.save(packer="lz4")
    reopened, _, actual = _validate(UnityPy.load(result), filename, 13)
    if reopened.name != assets.name or actual != trees:
        raise ValueError("Nunito round trip changed the serialized objects")
    return result
