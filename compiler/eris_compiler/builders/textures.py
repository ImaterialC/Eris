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
                        offline: Optional[Path] = None) -> dict[str, int]:
    from PIL import Image

    index: dict[str, Any] = {
        "schema_version": 1, "upstream_repo": profile.upstream_repo, "upstream_commit": commit,
        "raw_host": "raw.githubusercontent.com", "raw_prefix": raw_prefix(profile.upstream_repo, commit),
        "atlases": {}, "textures": {}, "duplicates": {}, "alpha": {}, "alpha_prefixes": [],
    }
    cfg = en.parents[1] / "config/local.alphaswap.cfg"
    if cfg.is_file():
        for line in cfg.read_text(encoding="utf-8-sig").splitlines():
            key, _, value = line.partition("=")
            if key.strip() == "NamePrefixes":
                index["alpha_prefixes"] = [s.strip() for s in value.split(",") if s.strip()]
    groups: dict[str, list[Path]] = {}
    event_ids: dict[Path, set[str]] = {}
    uv: dict[str, str] = {}
    count = 0

    def image_row(path: Path, duplicate: bool = False) -> dict[str, Any]:
        nonlocal count
        digest = _sha256_file(path)
        rel = path.relative_to(en).as_posix()
        row = dict(path=f"{profile.translation_subpath.strip('/')}/{rel}", sha256=digest,
                   size_bytes=path.stat().st_size)
        with Image.open(path) as im:
            row.update(width=im.width, height=im.height)
            if duplicate:
                # Match a single bilinear GPU blit (pixel centres), top row first.
                thumb = im.convert("RGBA").transform(
                    (8, 8), Image.Transform.EXTENT, (0, 0, im.width, im.height), Image.Resampling.BILINEAR
                )
                hint = path.parent.relative_to(en / "Texture").as_posix().lower()
                event = re.fullmatch(r"event/(\d+)(?: [^/]*)?", hint)
                scope = f"event/{int(event[1])}" if event else hint
                # Sequential folder numbers are not game IDs. Only an unambiguous
                # event banner, teaser or circle button can supply the extra hint.
                ids = event_ids.get(path.parent, set())
                if len(ids) == 1:
                    row["event_scope"] = f"seven_eventdata_{next(iter(ids))}"
                row.update(id=rel, sig8=thumb.tobytes().hex(), scope_hint=hint, bundle_scope=scope,
                           xunity_hash=_strip_hash_suffix(path.stem)[1])
        if offline:
            target = offline / "textures/Cache" / f"{digest}.png"
            target.parent.mkdir(parents=True, exist_ok=True)
            if not target.exists():
                shutil.copyfile(path, target)
        count += 1
        return row

    for folder in ("Other/atlases", "Other/Alpha", "Texture"):
        for path in sorted((en / folder).rglob("*")):
            if not path.is_file() or "foramd" in {p.lower() for p in path.relative_to(en).parts}:
                continue
            name, _ = _strip_hash_suffix(path.stem)
            ext = path.suffix.lower()
            if not name:
                continue
            if folder == "Other/atlases" and ext == ".json":
                normalized = _normalize_atlas_json(json.loads(path.read_text(encoding="utf-8-sig")), name)
                uv[name] = f"textures/Atlas/{name}.json"
                dest = core / uv[name]
                dest.parent.mkdir(parents=True, exist_ok=True)
                dest.write_bytes(json.dumps(normalized, ensure_ascii=False, separators=(",", ":")).encode())
            elif ext in IMAGE_EXTENSIONS:
                if folder == "Other/Alpha":
                    if name in index["alpha"]:
                        raise ValueError(f"Ambiguous AlphaSwap stem {name}")
                    index["alpha"][name] = dict(stem=name, **image_row(path))
                elif folder == "Other/atlases" or path.relative_to(en).parts[1].lower() == "atlas":
                    if name not in index["atlases"]:
                        index["atlases"][name] = image_row(path)
                    else:
                        groups.setdefault(name, []).append(path)
                else:
                    if path.parent.parent == en / "Texture/Event":
                        token = re.fullmatch(
                            r"(?:(?:revival_)?event_(?:banner|teaser)|btn_circle_event)_(1[0-9]{4})", name, re.I
                        )
                        if token:
                            event_ids.setdefault(path.parent, set()).add(token[1])
                    groups.setdefault(name, []).append(path)
    for name, row in index["atlases"].items():
        row["json_file"] = uv.get(name)
    for name, paths in groups.items():
        if len(paths) == 1:
            index["textures"][name] = image_row(paths[0])
        else:
            index["duplicates"][name] = [image_row(p, True) for p in paths]
    (core / "textures-index.json").write_bytes(json.dumps(index, ensure_ascii=False, separators=(",", ":")).encode())
    return dict(atlas_pngs=len(index["atlases"]), atlas_jsons=len(uv), texture2d=sum(map(len, groups.values())),
                duplicate_textures=len(index["duplicates"]), alpha=len(index["alpha"]), textures_index=count)
