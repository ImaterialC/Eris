from __future__ import annotations

import hashlib
import json
import os
import shutil
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Iterable, Optional

from eris_compiler.builders.composite_font import (
    ResolvedDonor,
    build_compact_extrabold_charset,
    build_composite_bundle,
    resolve_ofl_donors,
)
from eris_compiler.builders.nunito import NUNITO, convert_nunito
from eris_compiler.builders.stories import _collect_story_bundles
from eris_compiler.story_binary import _read_text_asset_bytes, parse_story_commands
from eris_compiler.unityfs import inspect_unityfs_file, is_font_bundle_compatible


FONT_EXTENSIONS = frozenset({".unity3d", ".bundle", ".assetbundle"})


class FontRegistry:
    """Case-insensitive lookup mapping font filename / stem / Unity m_Name -> exact staged filename."""

    def __init__(self) -> None:
        self._map: dict[str, str] = {}
        self.files: list[str] = []

    def register(self, filename: str, unity_font_names: Optional[list[str]] = None) -> None:
        self.files.append(filename)
        self._map[filename.lower()] = filename
        self._map[Path(filename).stem.lower()] = filename
        for mname in unity_font_names or []:
            if mname:
                self._map[mname.lower()] = filename

    def resolve(self, raw_name: str) -> Optional[str]:
        key = raw_name.strip().lower()
        if not key:
            return None
        return self._map.get(key) or self._map.get(Path(key).stem)


@dataclass
class FontsBuildResult:
    registry: FontRegistry
    included_fonts: list[str] = field(default_factory=list)
    skipped_fonts: list[dict[str, str]] = field(default_factory=list)
    rerouted_story_bundles: list[Path] = field(default_factory=list)
    composite_fonts: bool = False
    proprietary_local_font: bool = False
    composite_status: str = ""
    composite_details: dict[str, Any] = field(default_factory=dict)


@dataclass
class BundlesBuildResult:
    targets: dict[str, int] = field(default_factory=dict)
    staged_bundles: list[str] = field(default_factory=list)
    skipped_bundles: list[dict[str, str]] = field(default_factory=list)
    deduplicated_bundles: list[dict[str, str]] = field(default_factory=list)


def _targets(env) -> set[int]:
    return {int(f.target_platform) for f in env.assets}


def _inspect_font_objects(bundle_path: Path) -> tuple[bool, list[str], Optional[str]]:
    import UnityPy

    UnityPy.config.FALLBACK_UNITY_VERSION = "6000.0.0f1"
    try:
        # UnityPy can retain file handles past inspection. Windows must be
        # able to unlink an incompatible staged font immediately.
        raw = bundle_path.read_bytes()
        env = UnityPy.load(raw)
        targets = _targets(env)
        if targets != {13}:
            digest = hashlib.sha256(raw).hexdigest()
            return False, [], f"expected Android target 13, found {sorted(targets)}, sha256={digest}"
    except Exception as exc:
        return False, [], f"UnityPy load failed: {exc}"

    names: list[str] = []
    for obj in env.objects:
        if obj.type.name != "Font":
            continue
        try:
            data = obj.read()
            mname = getattr(data, "m_Name", None) or getattr(data, "name", None)
            if isinstance(mname, str) and mname:
                names.append(mname)
            else:
                names.append("")
        except Exception as exc:
            return False, [], f"Unreadable Unity Font asset: {exc}"
    if not names:
        return False, [], "No Unity Font asset found inside bundle"
    return True, [n for n in names if n], None


def build_fonts(
    en_root: Path,
    out_dir: Path,
    target_unity_major: int = 6000,
    verify_font_objects: bool = True,
    *,
    donor_fonts_dir: Optional[Path] = None,
    cache_dir: Optional[Path] = None,
    fetch_font_donors: bool = False,
    jp_donor: Optional[Path] = None,
    corpus_extra_kanji: Iterable[int] = (),
) -> FontsBuildResult:
    """Audit Font/ bundles for UnityFS compatibility & Font asset type; reroute storydata_* out of fonts/."""
    registry = FontRegistry()
    result = FontsBuildResult(registry=registry)
    font_src = en_root / "Font"
    fonts_out = out_dir / "fonts"
    verified = out_dir / "android_fonts.sha256"
    verified.unlink(missing_ok=True)
    digests: set[str] = set()
    if fonts_out.is_dir():
        shutil.rmtree(fonts_out)

    if not font_src.is_dir():
        return result

    pinned_sources: dict[str, bytes] = {}
    for fname, (_, expected_sha, _) in NUNITO.items():
        candidate = font_src / fname
        if candidate.is_file():
            raw = candidate.read_bytes()
            if hashlib.sha256(raw).hexdigest() == expected_sha:
                pinned_sources[fname] = raw

    resolved_donors: Optional[dict[str, ResolvedDonor]] = None
    local_jp_donor: Optional[ResolvedDonor] = None
    if len(pinned_sources) == len(NUNITO):
        if jp_donor is not None:
            if not jp_donor.is_file():
                raise FileNotFoundError(f"--jp-donor font file not found: {jp_donor}")
            local_jp_donor = ResolvedDonor(
                donor_id=f"local:{jp_donor.name}",
                path=jp_donor,
                sha256=hashlib.sha256(jp_donor.read_bytes()).hexdigest(),
                license="PROPRIETARY-LOCAL",
            )
            resolved_donors = resolve_ofl_donors(
                donor_fonts_dir=donor_fonts_dir,
                cache_dir=cache_dir,
                fetch_donors=fetch_font_donors,
                required_ids=("noto_sans_symbols2_regular",),
            )
            if resolved_donors is None:
                raise ValueError(
                    "--jp-donor requires pinned Noto Sans Symbols 2 donor "
                    "(supply --donor-fonts-dir or --fetch-font-donors)"
                )
        else:
            resolved_donors = resolve_ofl_donors(
                donor_fonts_dir=donor_fonts_dir,
                cache_dir=cache_dir,
                fetch_donors=fetch_font_donors,
            )
            if resolved_donors is None:
                result.composite_status = "skipped:no-donors"

    use_composite = len(pinned_sources) == len(NUNITO) and resolved_donors is not None
    composite_coverage: dict[str, Any] = {}
    compact_charset = build_compact_extrabold_charset(corpus_extra_kanji) if use_composite else set()

    for entry in sorted(font_src.iterdir(), key=lambda p: p.name.lower()):
        if entry.is_dir():
            # Scan subdirectories strictly to rescue misplaced storydata_*.unity3d bundles.
            for dp, dirnames, filenames in os.walk(entry):
                dirnames.sort()
                filenames.sort()
                for fn in filenames:
                    if fn.lower().startswith("storydata_") and fn.lower().endswith(".unity3d"):
                        result.rerouted_story_bundles.append(Path(dp) / fn)
            continue

        if not entry.is_file() or entry.suffix.lower() not in FONT_EXTENSIONS:
            continue

        hdr = inspect_unityfs_file(entry)
        if not hdr.valid:
            result.skipped_fonts.append({"file": entry.name, "reason": "invalid UnityFS header"})
            continue
        if not is_font_bundle_compatible(hdr, target_unity_major):
            result.skipped_fonts.append({
                "file": entry.name,
                "reason": (
                    f"incompatible UnityFS version (unity={hdr.unity_version}, "
                    f"format={hdr.format_version}, expected major={target_unity_major})"
                ),
            })
            continue

        raw = entry.read_bytes()
        pin = NUNITO.get(entry.name)
        is_pinned_nunito = bool(pin and hashlib.sha256(raw).hexdigest() == pin[1])

        if use_composite and is_pinned_nunito and resolved_donors is not None:
            is_extrabold = entry.name == "font_nunitoextrabold.unity3d"
            jp = local_jp_donor if local_jp_donor is not None else resolved_donors[
                "mplus_rounded_1c_extrabold" if is_extrabold else "mplus_rounded_1c_bold"
            ]
            sym = resolved_donors["noto_sans_symbols2_regular"]
            artifact = build_composite_bundle(
                entry.name,
                raw,
                jp,
                sym,
                jp_allowed_codepoints=compact_charset if is_extrabold else None,
            )
            staged = fonts_out / "composite-v1" / entry.name
            staged.parent.mkdir(parents=True, exist_ok=True)
            staged.write_bytes(artifact.bundle_bytes)
            has_font, font_names, err = _inspect_font_objects(staged)
            if not has_font:
                staged.unlink(missing_ok=True)
                raise ValueError(f"Composite font '{entry.name}' failed inspection: {err}")
            digests.add(artifact.bundle_sha256)
            composite_coverage[entry.name] = {
                "sha256": artifact.bundle_sha256,
                "ttf_sha256": artifact.ttf_sha256,
                "glyph_count": artifact.glyph_count,
                "donors": list(artifact.donors),
                "license": artifact.license,
                "ranges": artifact.ranges,
            }
            registry.register(entry.name, font_names)
            result.included_fonts.append(entry.name)
            continue

        # Older loaders enumerate only direct children of fonts/. Keep converted
        # faces invisible to clients without whole-label coverage checks.
        converted = is_pinned_nunito
        if converted:
            try:
                raw = convert_nunito(entry.name, raw)
            except Exception as exc:
                result.skipped_fonts.append({"file": entry.name, "reason": f"Nunito conversion failed: {exc}"})
                continue
        staged = (fonts_out / "glyph-v1" if converted else fonts_out) / entry.name
        staged.parent.mkdir(parents=True, exist_ok=True)
        staged.write_bytes(raw)
        font_names: list[str] = []
        if verify_font_objects or converted:
            has_font, font_names, err = _inspect_font_objects(staged)
            if not has_font:
                result.skipped_fonts.append({"file": entry.name, "reason": err or "not a font bundle"})
                staged.unlink()
                continue
            digests.add(hashlib.sha256(staged.read_bytes()).hexdigest())

        registry.register(entry.name, font_names)
        result.included_fonts.append(entry.name)

    if composite_coverage:
        cov_payload = {"schema_version": 1, "fonts": composite_coverage}
        cov_path = fonts_out / "composite-v1" / "coverage.json"
        cov_path.parent.mkdir(parents=True, exist_ok=True)
        cov_path.write_text(
            json.dumps(cov_payload, ensure_ascii=False, separators=(",", ":")),
            encoding="utf-8",
        )
        result.composite_fonts = True
        result.proprietary_local_font = local_jp_donor is not None
        result.composite_status = "built:local-jp-donor" if local_jp_donor is not None else "built:ofl"
        result.composite_details = {
            name: {k: v for k, v in meta.items() if k != "ranges"}
            for name, meta in composite_coverage.items()
        }

    if digests:
        verified.write_bytes("".join(f"{digest}\n" for digest in sorted(digests)).encode("ascii"))

    return result


def build_bundles(
    en_root: Path,
    out_dir: Path,
    passthrough_story_bundles: bool = False,
    story_sources: Optional[dict[str, Path]] = None,
) -> BundlesBuildResult:
    """Stage storydata_movie_* and deterministically deduplicated lipsyncothers_* into bundles/."""
    result = BundlesBuildResult()
    red_dir = en_root / "RedirectedResources"
    bundles_out = out_dir / "bundles"
    if bundles_out.is_dir():
        shutil.rmtree(bundles_out)

    story_root = out_dir / "story_bundles"
    if story_root.is_dir():
        shutil.rmtree(story_root)
    if passthrough_story_bundles:
        import UnityPy

        UnityPy.config.FALLBACK_UNITY_VERSION = "6000.0.0f1"
        sources = story_sources if story_sources is not None else _collect_story_bundles(en_root, [])
        scripts: dict[str, str] = {}
        for sid, path in sources.items():
            try:
                if not inspect_unityfs_file(path).valid:
                    raise ValueError("invalid UnityFS header")
                env = UnityPy.load(str(path))
                targets = _targets(env)
                key = ",".join(map(str, sorted(targets))) or "unknown"
                result.targets[key] = result.targets.get(key, 0) + 1
                if targets != {13}:
                    raise ValueError(f"serialized target {key}, expected Android 13")
                blobs = [_read_text_asset_bytes(obj.read()) for obj in env.objects if obj.type.name == "TextAsset"]
                if len(blobs) != 1 or not parse_story_commands(blobs[0]):
                    raise ValueError("expected one readable story TextAsset")
            except Exception as exc:
                result.skipped_bundles.append({"file": path.name, "reason": str(exc)})
                continue
            dest = story_root / "android" / path.name
            dest.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(path, dest)
            scripts[path.name] = hashlib.sha256(blobs[0]).hexdigest()
            result.staged_bundles.append(dest.relative_to(out_dir).as_posix())
        if scripts:
            (story_root / "android" / "scripts.json").write_text(
                json.dumps(scripts, sort_keys=True, separators=(",", ":")), encoding="utf-8"
            )

    selected: dict[str, tuple[tuple[int, int, str], Path]] = {}

    for dp, dirnames, filenames in os.walk(red_dir):
        dirnames.sort()
        filenames.sort()
        for fn in filenames:
            lower = fn.lower()
            if not lower.endswith(".unity3d"):
                continue

            is_movie = lower.startswith("storydata_movie_")
            is_lipsync = lower.startswith("lipsyncothers_")
            if not (is_movie or is_lipsync):
                continue

            fpath = Path(dp) / fn
            rel_posix = fpath.relative_to(red_dir).as_posix()
            rel_lower = rel_posix.lower()

            # Prefer non-Legacy_Global over Legacy_Global, and full lipsync_love/ over lipsync_love_Partial/.
            priority = (
                1 if "legacy_global" in rel_lower else 0,
                1 if "partial" in rel_lower else 0,
                rel_lower,
            )

            existing = selected.get(lower)
            if existing is None:
                selected[lower] = (priority, fpath)
            elif priority < existing[0]:
                result.deduplicated_bundles.append({
                    "file": fn,
                    "kept": rel_posix,
                    "dropped": existing[1].relative_to(red_dir).as_posix(),
                })
                selected[lower] = (priority, fpath)
            else:
                result.deduplicated_bundles.append({
                    "file": fn,
                    "kept": existing[1].relative_to(red_dir).as_posix(),
                    "dropped": rel_posix,
                })

    for _, (_, fpath) in sorted(selected.items()):
        hdr = inspect_unityfs_file(fpath)
        if not hdr.valid:
            result.skipped_bundles.append({"file": fpath.name, "reason": "invalid UnityFS header"})
            continue
        bundles_out.mkdir(parents=True, exist_ok=True)
        shutil.copy2(fpath, bundles_out / fpath.name)
        result.staged_bundles.append(fpath.name)

    return result
