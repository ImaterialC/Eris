from __future__ import annotations

import hashlib
import json
import os
import re
import shutil
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Optional

from eris_compiler.config import PackProfile


IMAGE_EXTENSIONS = frozenset({".png", ".jpg", ".jpeg"})
_RE_HASH_SUFFIX = re.compile(r"\s*\[([0-9A-Fa-f\-]+)\]")
_RE_EVENT_NUM = re.compile(r"^Event/(\d+)", re.IGNORECASE)


@dataclass
class TexturesBuildResult:
    atlas_png_count: int = 0
    atlas_json_count: int = 0
    texture2d_count: int = 0
    deduplicated_textures: list[dict[str, Any]] = field(default_factory=list)
    quarantined_ambiguous_textures: list[dict[str, Any]] = field(default_factory=list)
    skipped_files: list[str] = field(default_factory=list)


def _strip_hash_suffix(stem: str) -> tuple[str, str]:
    """Return (clean_stem, first_source_hash_hex)."""
    m = _RE_HASH_SUFFIX.search(stem)
    source_hash = ""
    if m:
        token = m.group(1).split("-")[0].strip().upper()
        source_hash = token
    clean = _RE_HASH_SUFFIX.sub("", stem).strip()
    return clean, source_hash


def _sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as fp:
        for chunk in iter(lambda: fp.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def _pixel_key(path: Path) -> tuple:
    from PIL import Image

    with Image.open(path) as image:
        return image.size, hashlib.sha256(image.convert("RGBA").tobytes()).digest()


def _normalize_atlas_json(raw: dict[str, Any], atlas_name: str) -> dict[str, Any]:
    """Convert Unity/XUnity mSprites schema to Eris TextureManager 'sprites' schema with explicit borders."""
    src_sprites = raw.get("sprites")
    if not isinstance(src_sprites, list):
        src_sprites = raw.get("mSprites")
    if not isinstance(src_sprites, list):
        src_sprites = []

    sprites_out: list[dict[str, Any]] = []
    for sp in src_sprites:
        if not isinstance(sp, dict):
            continue
        name = sp.get("name")
        if not isinstance(name, str) or not name:
            continue

        # Support explicit border* keys cleanly; never emit ambiguous border array.
        bl = int(sp.get("borderLeft", 0))
        br = int(sp.get("borderRight", 0))
        bt = int(sp.get("borderTop", 0))
        bb = int(sp.get("borderBottom", 0))

        sprites_out.append({
            "name": name,
            "x": int(sp.get("x", 0)),
            "y": int(sp.get("y", 0)),
            "width": int(sp.get("width", 0)),
            "height": int(sp.get("height", 0)),
            "borderLeft": bl,
            "borderRight": br,
            "borderTop": bt,
            "borderBottom": bb,
        })

    return {
        "atlas_name": atlas_name,
        "sprites": sprites_out,
    }


def _tex2d_priority(rel_posix: str) -> tuple[int, int, str]:
    lower = rel_posix.lower()
    m_ev = _RE_EVENT_NUM.match(rel_posix)
    if lower.startswith("banner/"):
        return (0, 0, lower)
    if m_ev:
        return (1, -int(m_ev.group(1)), lower)
    if lower.startswith("event/"):
        return (2, 0, lower)
    if lower.startswith("battle/"):
        return (3, 0, lower)
    if lower.startswith("clan/"):
        return (4, 0, lower)
    if lower.startswith("other/"):
        return (5, 0, lower)
    if lower.startswith("text pop/"):
        return (6, 0, lower)
    return (7, 0, lower)


def build_textures(
    en_root: Path,
    out_dir: Path,
    profile: PackProfile,
    collision_policy: str = "skip-ambiguous",
    include_alpha_dir: bool = False,
    include_atlas_stems: Optional[list[str]] = None,
    include_texture_dirs: Optional[list[str]] = None,
) -> TexturesBuildResult:
    """Build normalized textures/Atlas/ and ambiguity-safe textures/Texture2D/."""
    res = TexturesBuildResult()
    tex_root = out_dir / "textures"
    atlas_out = tex_root / "Atlas"
    tex2d_out = tex_root / "Texture2D"
    if tex_root.is_dir():
        shutil.rmtree(tex_root)

    excluded_dirs = {d.lower() for d in profile.exclude_texture_dirs}
    excluded_subs = [s.lower() for s in profile.exclude_texture_substrings]
    allowed_atlases = {s.strip().lower() for s in (include_atlas_stems or []) if s.strip()}
    allowed_tex_dirs = {d.strip().lower() for d in (include_texture_dirs or []) if d.strip()}
    emitted_atlas_pngs: set[str] = set()

    # 1. Other/atlases/ -> textures/Atlas/ (highest precedence for atlases)
    src_atlases = en_root / "Other" / "atlases"
    if src_atlases.is_dir():
        for entry in sorted(src_atlases.iterdir(), key=lambda p: p.name.lower()):
            if not entry.is_file():
                continue
            if any(sub in entry.name.lower() for sub in excluded_subs):
                res.skipped_files.append(f"Other/atlases/{entry.name}")
                continue
            ext = entry.suffix.lower()
            clean_stem, _ = _strip_hash_suffix(entry.stem)
            if not clean_stem:
                continue
            if allowed_atlases and clean_stem.lower() not in allowed_atlases:
                continue

            if ext in IMAGE_EXTENSIONS:
                atlas_out.mkdir(parents=True, exist_ok=True)
                shutil.copy2(entry, atlas_out / f"{clean_stem}{ext}")
                emitted_atlas_pngs.add(clean_stem.lower())
                res.atlas_png_count += 1
            elif ext == ".json":
                try:
                    raw = json.loads(entry.read_text(encoding="utf-8-sig"))
                except Exception:
                    res.skipped_files.append(f"Other/atlases/{entry.name} (invalid JSON)")
                    continue
                if not isinstance(raw, dict):
                    continue
                normalized = _normalize_atlas_json(raw, clean_stem)
                atlas_out.mkdir(parents=True, exist_ok=True)
                (atlas_out / f"{clean_stem}.json").write_text(
                    json.dumps(normalized, ensure_ascii=False, separators=(",", ":")),
                    encoding="utf-8",
                )
                res.atlas_json_count += 1
            else:
                res.skipped_files.append(f"Other/atlases/{entry.name}")

    # 2. Texture/ -> textures/Texture2D/ (and Texture/Atlas/*.png -> textures/Atlas/ if missing)
    candidates: dict[str, list[tuple[Path, str, str, str]]] = {}

    def _collect_from_tree(base_dir: Path, label_prefix: str) -> None:
        if not base_dir.is_dir():
            return
        for dp, dirnames, filenames in os.walk(base_dir):
            dirnames.sort()
            filenames.sort()
            rel_dir_parts = Path(dp).relative_to(base_dir).parts
            dirnames[:] = [d for d in dirnames if d.lower() not in excluded_dirs]
            if label_prefix == "Texture" and not rel_dir_parts and allowed_tex_dirs:
                dirnames[:] = [
                    d
                    for d in dirnames
                    if d.lower() in allowed_tex_dirs or (d.lower() == "atlas" and not allowed_atlases)
                ]

            if label_prefix == "Texture" and not rel_dir_parts and allowed_tex_dirs:
                continue

            for fn in filenames:
                fpath = Path(dp) / fn
                rel_posix = "/".join((*rel_dir_parts, fn)) if rel_dir_parts else fn
                display_rel = f"{label_prefix}/{rel_posix}"
                ext = fpath.suffix.lower()

                if ext not in IMAGE_EXTENSIONS:
                    res.skipped_files.append(display_rel)
                    continue
                if any(sub in fn.lower() for sub in excluded_subs):
                    res.skipped_files.append(display_rel)
                    continue

                clean_stem, src_hash = _strip_hash_suffix(fpath.stem)
                if not clean_stem:
                    continue

                # Route Texture/Atlas/*.png strictly to Atlas/ without duplicating Other/atlases/.
                if label_prefix == "Texture" and rel_dir_parts and rel_dir_parts[0].lower() == "atlas":
                    if allowed_atlases and clean_stem.lower() not in allowed_atlases:
                        continue
                    if clean_stem.lower() in emitted_atlas_pngs:
                        res.deduplicated_textures.append({
                            "stem": clean_stem,
                            "kept": f"Other/atlases/{clean_stem}.png",
                            "dropped": [display_rel],
                        })
                    else:
                        atlas_out.mkdir(parents=True, exist_ok=True)
                        shutil.copy2(fpath, atlas_out / f"{clean_stem}{ext}")
                        emitted_atlas_pngs.add(clean_stem.lower())
                        res.atlas_png_count += 1
                    continue

                # Avoid colliding with atlases already emitted from Other/atlases/.
                if clean_stem.lower() in emitted_atlas_pngs:
                    res.deduplicated_textures.append({
                        "stem": clean_stem,
                        "kept": f"Other/atlases/{clean_stem}.png",
                        "dropped": [display_rel],
                    })
                    continue

                candidates.setdefault(clean_stem, []).append((fpath, rel_posix, display_rel, src_hash))

    _collect_from_tree(en_root / "Texture", "Texture")
    if include_alpha_dir and not allowed_tex_dirs:
        _collect_from_tree(en_root / "Other" / "Alpha", "Other/Alpha")

    for clean_stem, items in sorted(candidates.items()):
        if len(items) == 1:
            fpath, rel_posix, _, _ = items[0]
            rel_parent = Path(rel_posix).parent
            target_dir = tex2d_out / rel_parent if str(rel_parent) != "." else tex2d_out
            target_dir.mkdir(parents=True, exist_ok=True)
            shutil.copy2(fpath, target_dir / f"{clean_stem}{fpath.suffix.lower()}")
            res.texture2d_count += 1
            continue

        file_hashes = [_sha256_file(it[0]) for it in items]
        unique_file_hashes = set(file_hashes)
        src_hashes = {it[3] for it in items}
        same_source = len(src_hashes) == 1 and "" not in src_hashes

        if len(unique_file_hashes) == 1 or same_source:
            ranked = sorted(items, key=lambda it: _tex2d_priority(it[1]))
            winner = ranked[0]
            rel_parent = Path(winner[1]).parent
            target_dir = tex2d_out / rel_parent if str(rel_parent) != "." else tex2d_out
            target_dir.mkdir(parents=True, exist_ok=True)
            shutil.copy2(winner[0], target_dir / f"{clean_stem}{winner[0].suffix.lower()}")
            res.texture2d_count += 1
            res.deduplicated_textures.append({
                "stem": clean_stem,
                "reason": "identical-bytes" if len(unique_file_hashes) == 1 else "same-xunity-source-hash",
                "kept": winner[2],
                "dropped": [it[2] for it in ranked[1:]],
            })
            continue

        if collision_policy == "latest":
            ranked = sorted(items, key=lambda it: _tex2d_priority(it[1]))
            winner = ranked[0]
            rel_parent = Path(winner[1]).parent
            target_dir = tex2d_out / rel_parent if str(rel_parent) != "." else tex2d_out
            target_dir.mkdir(parents=True, exist_ok=True)
            shutil.copy2(winner[0], target_dir / f"{clean_stem}{winner[0].suffix.lower()}")
            res.texture2d_count += 1
            res.deduplicated_textures.append({
                "stem": clean_stem,
                "reason": "policy-latest",
                "kept": winner[2],
                "dropped": [it[2] for it in ranked[1:]],
            })
        else:
            res.quarantined_ambiguous_textures.append({
                "stem": clean_stem,
                "candidates": [it[2] for it in sorted(items, key=lambda x: x[2])],
            })

    return res


def raw_prefix(repo: str, commit: str) -> str:
    slug = repo.removeprefix("https://github.com/").removesuffix(".git")
    if not re.fullmatch(r"[A-Za-z0-9_-]+/[A-Za-z0-9_-][A-Za-z0-9._-]*", slug) or not re.fullmatch(
        r"[0-9a-f]{40}", commit
    ):
        raise ValueError("Remote textures require a GitHub repository and pinned commit")
    return f"{slug}/{commit}/"


def build_texture_index(en: Path, core: Path, profile: PackProfile, commit: str,
                        offline: Optional[Path] = None, *, options=None, report=None) -> dict[str, int]:
    from PIL import Image
    from eris_compiler import cdn_texture_catalog as cdn

    if report is None:
        report = {}
    rules, catalog, provenance = cdn.build_catalog_from_cdn(
        en, getattr(options, "texture_catalog", None), getattr(options, "cdn_dir", None),
        getattr(options, "truth_version", None), getattr(options, "cache_dir", None),
        getattr(options, "fetch_cdn_texture_scopes", False))
    diagnostics = []
    report.update(discovery=provenance, decisions=diagnostics)
    inventory = cdn.inventory(catalog)
    ids = cdn.folder_ids(en, catalog, rules, inventory)
    cfg = en.parents[1] / "config/AutoTranslatorConfig.ini"
    settings = {}
    section = ""
    if cfg.is_file():
        for line in cfg.read_text(encoding="utf-8-sig").splitlines():
            line = line.strip()
            if line.startswith("["):
                section = line
            elif section == "[Texture]" and "=" in line:
                key, value = line.split("=", 1)
                settings[key.strip()] = value.strip()
    defaults = {s.strip() for s in settings.get("DuplicateTextureNames", "").split(";") if s.strip()}
    defaults.update(rules["add"])
    defaults.difference_update(rules["remove"])
    omit = settings.get("LoadUnmodifiedTextures", "true").lower() == "false"
    pattern = settings.get("TextureHashDataPattern")
    hash_data = re.compile(pattern) if pattern else None
    report["texture_settings"] = settings
    index: dict[str, Any] = {
        "schema_version": 1, "upstream_repo": profile.upstream_repo, "upstream_commit": commit,
        "raw_host": "raw.githubusercontent.com", "raw_prefix": raw_prefix(profile.upstream_repo, commit),
        "atlases": {}, "textures": {}, "duplicates": {}, "alpha": {}, "alpha_prefixes": [],
    }
    groups: dict[str, list[Path]] = {}
    uv = {}
    sources = {}

    def relative(path):
        return path.relative_to(en).as_posix()

    def image_row(path, variant=False):
        digest = _sha256_file(path)
        rel = relative(path)
        sources[digest] = path
        row = dict(path=f"{profile.translation_subpath.strip('/')}/{rel}", sha256=digest,
                   size_bytes=path.stat().st_size)
        with Image.open(path) as im:
            row.update(width=im.width, height=im.height)
            if variant:
                slots = ["main", "alpha"] if cdn.matches(rel, rules["secondary"]) else ["main"]
                row.update(id=rel, sig8=cdn.sig8(im), slots=slots, xunity_hash=_strip_hash_suffix(path.stem)[1])
        return row

    for folder in ("Other/atlases", "Other/Alpha", "Texture"):
        for path in sorted((en / folder).rglob("*")):
            if not path.is_file() or "foramd" in {p.lower() for p in path.relative_to(en).parts}:
                continue
            name, _ = _strip_hash_suffix(path.stem)
            ext = path.suffix.lower()
            if not name:
                continue
            atlas = folder == "Other/atlases" or relative(path).lower().startswith("texture/atlas/")
            if atlas and ext == ".json" and name not in uv:
                normalized = _normalize_atlas_json(json.loads(path.read_text(encoding="utf-8-sig")), name)
                uv[name] = f"textures/Atlas/{name}.json"
                dest = core / uv[name]
                dest.parent.mkdir(parents=True, exist_ok=True)
                dest.write_bytes(cdn.encode(normalized))
            elif ext in IMAGE_EXTENSIONS:
                if atlas:
                    if name not in index["atlases"]:
                        index["atlases"][name] = image_row(path)
                    else:
                        diagnostics.append([relative(path), "canonical_atlas"])
                else:
                    groups.setdefault(name, []).append(path)
    for name, row in index["atlases"].items():
        row["json_file"] = uv.get(name)
    blocked = set()
    for name, paths in sorted(groups.items()):
        hashes = {_strip_hash_suffix(p.stem)[1] for p in paths if re.match(r"Texture/Event/\d+[^/]*/", relative(p))}
        kept = []
        for p in paths:
            reasons = []
            if p.parent == en / "Texture":
                token = _strip_hash_suffix(p.stem)[1]
                if token and token in hashes:
                    reasons.append("event_preferred")
                if re.search(r"\(Fixup\)$", name, re.IGNORECASE):
                    reasons.append("fixup_copy")
                if hash_data and hash_data.search(name):
                    reasons.append("hash_data_dump")
                if name in index["atlases"]:
                    reasons.append("canonical_atlas")
                proof = catalog.get("roots", {}).get(relative(p))
                if (omit and proof and proof.get("comparison") == 1 and proof["platform"] in ("Android", "Windows")
                        and re.fullmatch("[0-9a-f]{32}", proof["md5"]) and proof.get("bundle")
                        and 0 <= proof["rms"] < 1.5 and proof["sha256"] == _sha256_file(p)):
                    reasons.append("verified_jp")
            if reasons:
                diagnostics.append([relative(p), reasons])
            else:
                kept.append(p)
        if not kept:
            continue
        kept.sort(key=lambda p: (_tex2d_priority(relative(p).removeprefix("Texture/")), relative(p)))
        candidates = inventory[name]
        # A reviewed pair of JP/EN digests can settle two edits of a single
        # stable texture. It must never displace explicit or multi-bundle claims.
        if len(kept) == 2 and len(candidates) == 1 and not any(relative(p) in rules["bindings"] for p in kept):
            scope, jp = next(iter(candidates.items()))
            preferred = []
            reason = "source_precedence"
            edit = rules.get("source_edits", {}).get(name, {}).get(jp["jp_group"])
            if edit:
                preferred = [p for p in kept if _sha256_file(p) == edit]
                reason = "source_edit"
            else:
                for high, low in rules["source_precedence"]:
                    preferred = [p for p in kept if cdn.matches(relative(p), [high])]
                    if len(preferred) == 1 and any(cdn.matches(relative(p), [low]) for p in kept if p not in preferred):
                        break
                else:
                    preferred = []
            if len(preferred) == 1 and cdn.lifecycle(scope, rules) == "stable":
                with Image.open(preferred[0]) as im:
                    if im.size == (jp["width"], jp["height"]):
                        diagnostics.append([list(map(relative, kept)), reason, relative(preferred[0])])
                        kept = preferred
        scoped = (name in defaults or any(relative(p) in rules["bindings"] for p in kept)
                  or any(cdn.lifecycle(scope, rules) == "mutable" for scope in candidates))
        if not scoped and len(kept) > 1:
            if len({_sha256_file(p) for p in kept}) > 1:
                scoped = len({_pixel_key(p) for p in kept}) > 1
                if not scoped:
                    diagnostics.append([list(map(relative, kept)), "identical_pixels", relative(kept[0])])
        if scoped:
            variants = cdn.resolve_retl_variants(name, [image_row(p, True) for p in kept],
                                                 candidates, ids, rules, diagnostics)
            if variants:
                index["duplicates"][name] = variants
            else:
                blocked.add(name)
        else:
            row = image_row(kept[0])
            row["slots"] = (["main", "alpha"] if any(cdn.matches(relative(p), rules["secondary"])
                                                     for p in kept) else ["main"])
            if len(candidates) == 1:
                scope, jp = next(iter(candidates.items()))
                if (cdn.lifecycle(scope, rules) == "stable" and
                        (row["width"], row["height"]) == (jp["width"], jp["height"])):
                    row.update(bundle_scopes=[scope], bundle_scope=scope, scope_source="unique", scope_mutable=False)
            index["textures"][name] = row

    # An INI hint alone is not an asset. Keep only actual protected lookups.
    defaults = blocked | index["duplicates"].keys()
    index["scope_rules"] = dict(defaults=sorted(defaults), blocked=sorted(blocked),
                                revision=cdn.digest(cdn.encode([rules, settings, provenance["catalog_sha256"]])))
    legacy = cdn.legacy_projection(index)
    rows = [*index["atlases"].values(), *index["textures"].values(),
            *(row for variants in index["duplicates"].values() for row in variants)]
    report.update(full_count=len(rows), scoped_names=len(index["duplicates"]), blocked=sorted(blocked),
                  distinct_images=len({row["sha256"] for row in rows}))
    for filename, data in (("textures-index.json", legacy), ("textures-index.scoped.json", index)):
        payload = cdn.encode(data)
        if len(payload) > 32 << 20:
            raise ValueError(f"{filename} exceeds reader limit")
        (core / filename).write_bytes(payload)
        if data is index:
            report["sha256"] = cdn.digest(payload)
    if offline:
        cache = offline / "textures/Cache"
        cache.mkdir(parents=True, exist_ok=True)
        for sha in sorted({row["sha256"] for row in rows}):
            shutil.copyfile(sources[sha], cache / f"{sha}.png")
    return dict(atlas_pngs=len(index["atlases"]), atlas_jsons=len(uv), texture2d=len(legacy["textures"]),
                duplicate_textures=0, alpha=0, textures_index=len(index["atlases"]) + len(legacy["textures"]))
