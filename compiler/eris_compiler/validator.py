from __future__ import annotations

import hashlib
import re
from eris_compiler.builders.composite_font import extract_bmp_cmap_ranges
from eris_compiler.builders.dynamic import MAX_FILE, MAX_RULES, valid_rule
from eris_compiler.builders.stories import (
    MAX_STORIES, MAX_STORY_PACK_BYTES, MAX_TIMELINE_BYTES, STORY_ENTRY, STORY_HEADER,
)
from eris_compiler.builders.textures import raw_prefix
import json
import zipfile
from pathlib import Path
from typing import Any, Optional

from eris_compiler import master_deobfuscator as master
from eris_compiler.builders.master import ACTION_TABLES, protected_action_cell
from eris_compiler.guards import has_unexpanded_backreferences, normalize_newlines, normalize_playername
from eris_compiler.unityfs import is_font_bundle_compatible, parse_unityfs_header_bytes


def _sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def _sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as fp:
        for chunk in iter(lambda: fp.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def _default_schema_path() -> Optional[Path]:
    cand = Path(__file__).resolve().parent.parent.parent / "docs" / "specs" / "eris-pack.schema.json"
    return cand if cand.is_file() else None


def _check_backrefs_in_obj(obj: Any, label: str, errors: list[str], limit: int = 10) -> None:
    if len(errors) >= limit:
        return
    if isinstance(obj, str):
        if has_unexpanded_backreferences(obj):
            errors.append(f"Unexpanded regex backreference in {label}: {obj[:80]!r}")
    elif isinstance(obj, dict):
        for k, v in obj.items():
            if len(errors) >= limit:
                return
            _check_backrefs_in_obj(v, f"{label}.{k}", errors, limit=limit)
    elif isinstance(obj, list):
        for i, item in enumerate(obj):
            if len(errors) >= limit:
                return
            _check_backrefs_in_obj(item, f"{label}[{i}]", errors, limit=limit)


def _validate_zip_paths_and_checksums(
    zf: zipfile.ZipFile,
    tier_name: str,
    checksums_file: str,
    errors: list[str],
) -> None:
    names = zf.namelist()
    name_set = set(names)
    for name in names:
        if name.startswith("/") or ".." in Path(name).parts or name.startswith("translations/"):
            errors.append(f"[{tier_name}] Invalid archive entry path: '{name}'")

    if checksums_file not in name_set:
        errors.append(f"[{tier_name}] Missing checksums file '{checksums_file}'")
        return

    try:
        checksums = json.loads(zf.read(checksums_file).decode("utf-8"))
    except Exception as exc:
        errors.append(f"[{tier_name}] Failed to parse '{checksums_file}': {exc}")
        return

    if not isinstance(checksums, dict):
        errors.append(f"[{tier_name}] '{checksums_file}' must be a JSON object")
        return

    allowed_extra = {checksums_file}
    if tier_name == "core":
        allowed_extra.add("eris-pack.json")

    for rel, expected_sha in checksums.items():
        if rel not in name_set:
            errors.append(f"[{tier_name}] Checksum entry missing from archive: '{rel}'")
            continue
        if rel == "stories/timelines.pack" and zf.getinfo(rel).file_size > MAX_STORY_PACK_BYTES:
            errors.append(f"[{tier_name}] Oversized timelines.pack")
            continue
        actual_sha = _sha256_bytes(zf.read(rel))
        if actual_sha != expected_sha:
            errors.append(f"[{tier_name}] SHA-256 mismatch for '{rel}'")

    for name in names:
        if name.endswith("/"):
            continue
        if name not in checksums and name not in allowed_extra:
            errors.append(f"[{tier_name}] Unlisted payload file in archive: '{name}'")


def _validate_overlay(zf: zipfile.ZipFile, errors: list[str], core: bool) -> None:
    target = "master_tables.json"
    matches = [p for p in zf.namelist()
               if p.replace("\\", "/").rstrip("/").split("/")[-1].casefold() == target]
    if not matches:
        return
    if not core or matches != [target]:
        errors.append(f"{target} must occur once at the core root")
        return
    try:
        content = json.loads(zf.read(target).decode("utf8"), object_pairs_hook=master.unique)
        if not isinstance(content, dict) or not content:
            raise ValueError("Expected nonempty object")
        baseline = master.definitions(master.load(master.BASE))
        flags = {n: flag for n, flag, _ in baseline.values()}
        for t, item in content.items():
            if not master.HASH.fullmatch(t) or t in baseline:
                raise ValueError("Malformed or baseline physical key")
            if not isinstance(item, dict) or set(item) != {"table_name", "is_composite_pk"}:
                raise ValueError(f"Invalid entry for {t}")
            name, flag = item["table_name"], item["is_composite_pk"]
            if not isinstance(name, str) or not master.NAME.fullmatch(name):
                raise ValueError(f"Invalid table_name for {t}")
            if type(flag) is not bool or flags.setdefault(name, flag) != flag:
                raise ValueError(f"Invalid or inconsistent is_composite_pk for {t}")
    except (ValueError, RecursionError, KeyError, zipfile.BadZipFile) as exc:
        errors.append(f"{target}: {exc}")


def _validate_extensions(zf: zipfile.ZipFile, manifest: dict, errors: list[str]) -> None:
    counts, caps = manifest.get("counts", {}), manifest.get("capabilities", {})
    for key in ("ui_regex", "unit_aliases", "textures_index"):
        file = key.replace("_", "-") + ".json" if key == "textures_index" else key + ".json"
        if file not in zf.namelist() and not caps.get(key) and key not in counts:
            continue
        try:
            if key == "ui_regex" and zf.getinfo(file).file_size > MAX_FILE:
                raise ValueError("Oversized UI regex payload")
            payload = json.loads(zf.read(file))
            scoped = key == "textures_index" and caps.get("scoped_textures") is True
            if scoped:
                from eris_compiler.cdn_texture_catalog import digest, validate_projection
                legacy = payload
                data = zf.read("textures-index.scoped.json")
                if len(data) > 32 << 20 or digest(data) != caps["scoped_texture_sha256"]:
                    raise ValueError("Scoped texture index pin mismatch")
                payload = json.loads(data)
                validate_projection(payload, legacy, caps)
                if (counts[key] != len(legacy["atlases"]) + len(legacy["textures"])
                        or counts["duplicate_textures"] != 0 or counts["texture2d"] != len(legacy["textures"])):
                    raise ValueError("Legacy texture count mismatch")
            if key == "ui_regex":
                valid = (isinstance(payload, list) and len(payload) <= MAX_RULES
                         and all(valid_rule(r) for r in payload))
            elif key == "unit_aliases":
                valid = isinstance(payload, dict) and all(
                    jp and isinstance(names, list) and names and all(isinstance(n, str) and n for n in names)
                    for jp, names in payload.items())
            else:
                repo, sha = manifest["upstream_repo"], manifest["upstream_commit"]
                valid = (payload["schema_version"] == 1 and payload["raw_host"] == "raw.githubusercontent.com"
                         and payload["upstream_repo"] == repo and payload["upstream_commit"] == sha
                         and payload["raw_prefix"] == raw_prefix(repo, sha)
                         and (scoped or counts["duplicate_textures"] == len(payload["duplicates"]))
                         and counts["alpha"] == len(payload["alpha"])
                         and counts["atlas_pngs"] == len(payload["atlases"])
                         and isinstance(payload["alpha_prefixes"], list)
                         and all(isinstance(s, str) and s for s in payload["alpha_prefixes"]))
                rows = []
                for group in ("atlases", "textures", "duplicates", "alpha"):
                    for stem, item in payload[group].items():
                        variants = item if group == "duplicates" else [item]
                        if group == "duplicates" and (len(variants) < (1 if scoped else 2) or stem in payload["textures"]):
                            valid = False
                        for row in variants:
                            rows.append(row)
                            path = row["path"]
                            if (not stem or not path.startswith("src/BepInEx/Translation/en/")
                                    or len(path.encode("utf-8")) > 2048 or any(ord(c) < 32 or c == ":" for c in path)
                                    or any(x in ("", ".", "..", "foramd") for x in path.lower().split("/"))
                                    or any(c in path for c in "%?#\\") or not path.lower().endswith((".png", ".jpg", ".jpeg"))
                                    or not re.fullmatch("[a-f0-9]{64}", row["sha256"])
                                    or not 0 < row["size_bytes"] <= 67108864
                                    or not 0 < row["width"] <= 16384 or not 0 < row["height"] <= 16384):
                                valid = False
                            if group == "duplicates" and (
                                not isinstance(row["bundle_scope"], str) or not row["bundle_scope"].strip()
                                or not re.fullmatch("[a-f0-9]{512}", row["sig8"])
                            ):
                                valid = False
                            if group == "atlases" and row["json_file"] is not None:
                                uv = row["json_file"]
                                if uv != f"textures/Atlas/{stem}.json" or not isinstance(json.loads(zf.read(uv))["sprites"], list):
                                    valid = False
                payload = rows
            if not valid or (not scoped and counts[key] != len(payload)):
                errors.append(f"[core] Invalid {file} or count")
        except (ValueError, KeyError, TypeError, AttributeError, re.error) as exc:
            errors.append(f"[core] Invalid {file}: {exc}")


def _validate_timeline(tl: Any, sid: int, label: str, errors: list[str]) -> None:
    if not isinstance(tl, dict) or type(tl.get("story_id")) is not int or tl["story_id"] != sid:
        errors.append(f"[core] Invalid story_id in '{label}'")
        return
    blocks = tl.get("text_block_list")
    if not isinstance(blocks, list):
        errors.append(f"[core] Missing text_block_list in '{label}'")
        return
    _check_backrefs_in_obj(tl.get("title", ""), f"{label}.title", errors)
    for idx, blk in enumerate(blocks):
        loc = f"{label}[{idx}]"
        if not isinstance(blk, dict) or "orig_name" in blk or "orig_text" in blk:
            errors.append(f"[core] Invalid or legacy block in {loc}")
            continue
        if not all(isinstance(blk.get(k), str) for k in ("trans_name", "trans_text")):
            errors.append(f"[core] Missing or invalid trans_name/trans_text in {loc}")
        if any(k in blk and not isinstance(blk[k], str) for k in ("name", "text")):
            errors.append(f"[core] Invalid name/text in {loc}")
        choices = blk.get("choice_data_list", [])
        if not isinstance(choices, list) or not all(isinstance(c, str) for c in choices):
            errors.append(f"[core] Invalid choice_data_list in {loc}")
        for key in ("trans_name", "trans_text", "choice_data_list"):
            _check_backrefs_in_obj(blk.get(key), f"{loc}.{key}", errors)


def _validate_story_pack(raw: bytes, expected_count: int, errors: list[str]) -> None:
    if not STORY_HEADER.size <= len(raw) <= MAX_STORY_PACK_BYTES:
        raise ValueError("invalid file size")
    magic, version, count, flags, reserved = STORY_HEADER.unpack_from(raw)
    if (magic, version, flags, reserved) != (b"ERISST01", 1, 0, 0):
        raise ValueError("invalid header")
    start = STORY_HEADER.size + count * STORY_ENTRY.size
    if type(expected_count) is not int or count != expected_count or count > MAX_STORIES or start > len(raw):
        raise ValueError("invalid count or truncated directory")
    previous = 0
    for i in range(count):
        sid, length, offset = STORY_ENTRY.unpack_from(raw, STORY_HEADER.size + i * STORY_ENTRY.size)
        if sid <= previous or not 0 < length <= MAX_TIMELINE_BYTES or offset != start or offset + length > len(raw):
            raise ValueError(f"invalid directory entry {i}")
        previous, start = sid, offset + length
        tl = json.loads(raw[offset:start].decode("utf-8"))
        _validate_timeline(tl, sid, f"timelines.pack/{sid}", errors)
    if start != len(raw):
        raise ValueError("unexpected trailing payload")


def _validate_core_contents(
    zf: zipfile.ZipFile,
    manifest: dict[str, Any],
    require_credits: bool,
    verify_font_objects: bool,
    errors: list[str],
) -> None:
    names = set(zf.namelist())
    _validate_overlay(zf, errors, core=True)
    _validate_extensions(zf, manifest, errors)
    target_major = int((manifest.get("target_game") or {}).get("unity_major", 6000))

    # 1. Embedded eris-pack.json must parse cleanly.
    if "eris-pack.json" not in names:
        errors.append("[core] Missing embedded eris-pack.json")
    else:
        try:
            emb = json.loads(zf.read("eris-pack.json").decode("utf-8"))
            if not isinstance(emb, dict) or emb.get("schema_version") != 1:
                errors.append("[core] Embedded eris-pack.json invalid or wrong schema_version")
        except Exception as exc:
            errors.append(f"[core] Embedded eris-pack.json parse error: {exc}")

    # 2. Fonts safety audit.
    staged_fonts: set[str] = set()
    composite_bundles: dict[str, bytes] = {}
    android_digests = (
        set(zf.read("android_fonts.sha256").decode("ascii", errors="replace").splitlines())
        if "android_fonts.sha256" in names
        else set()
    )
    for name in sorted(names):
        if not name.startswith("fonts/"):
            continue
        if name == "fonts/composite-v1/coverage.json":
            continue
        fname = Path(name).name
        if not fname:
            continue
        staged_fonts.add(fname.lower())
        staged_fonts.add(Path(fname).stem.lower())
        raw = zf.read(name)
        if name.startswith("fonts/composite-v1/"):
            composite_bundles[fname] = raw
        hdr = parse_unityfs_header_bytes(raw[:256])
        if not is_font_bundle_compatible(hdr, target_major):
            errors.append(
                f"[core] Incompatible font bundle '{name}' "
                f"(valid={hdr.valid}, unity={hdr.unity_version}, expected major={target_major})"
            )
            continue
        if verify_font_objects:
            import UnityPy

            UnityPy.config.FALLBACK_UNITY_VERSION = "6000.0.0f1"
            try:
                env = UnityPy.load(raw)
                if {int(f.target_platform) for f in env.assets} != {13}:
                    errors.append(f"[core] Font bundle '{name}' does not exclusively target Android")
                if _sha256_bytes(raw) not in android_digests:
                    errors.append(f"[core] Missing Android font digest for '{name}'")
                has_font = any(o.type.name == "Font" for o in env.objects)
                if not has_font:
                    errors.append(f"[core] Font bundle '{name}' contains no Unity Font asset")
            except Exception as exc:
                errors.append(f"[core] Font bundle '{name}' failed UnityPy load: {exc}")

    # 2b. Composite font coverage metadata contract.
    caps = manifest.get("capabilities", {})
    cov_entry = "fonts/composite-v1/coverage.json"
    if caps.get("composite_fonts") is True or cov_entry in names or composite_bundles:
        if cov_entry not in names:
            errors.append(f"[core] Missing '{cov_entry}' for composite font pack")
        else:
            try:
                cov = json.loads(zf.read(cov_entry).decode("utf-8"))
                if not isinstance(cov, dict) or cov.get("schema_version") != 1 or not isinstance(cov.get("fonts"), dict):
                    raise ValueError("invalid schema_version or fonts object")
                cov_fonts = cov["fonts"]
                if set(cov_fonts.keys()) != set(composite_bundles.keys()) or not cov_fonts:
                    raise ValueError("coverage.json keys do not match staged fonts/composite-v1 bundles")
                for fname, raw in composite_bundles.items():
                    meta = cov_fonts[fname]
                    bsha = _sha256_bytes(raw)
                    if not isinstance(meta, dict) or meta.get("sha256") != bsha or bsha not in android_digests:
                        raise ValueError(f"bundle sha256 mismatch for '{fname}'")
                    ranges = meta.get("ranges")
                    if not isinstance(ranges, list) or not ranges:
                        raise ValueError(f"empty or invalid ranges for '{fname}'")
                    prev_hi = -1
                    for pair in ranges:
                        if (
                            not isinstance(pair, list)
                            or len(pair) != 2
                            or not all(type(x) is int for x in pair)
                            or not (0x20 <= pair[0] <= pair[1] <= 0xFFFF)
                            or pair[0] <= prev_hi
                        ):
                            raise ValueError(f"malformed range {pair!r} for '{fname}'")
                        prev_hi = pair[1]
                    if verify_font_objects:
                        import UnityPy

                        UnityPy.config.FALLBACK_UNITY_VERSION = "6000.0.0f1"
                        env = UnityPy.load(raw)
                        font_objs = [o for o in env.objects if o.type.name == "Font"]
                        if len(font_objs) != 1:
                            raise ValueError(f"expected 1 Font object in '{fname}'")
                        ttf_bytes = bytes(font_objs[0].read_typetree()["m_FontData"])
                        if _sha256_bytes(ttf_bytes) != meta.get("ttf_sha256"):
                            raise ValueError(f"ttf_sha256 mismatch for '{fname}'")
                        actual_ranges = extract_bmp_cmap_ranges(ttf_bytes)
                        if actual_ranges != ranges:
                            raise ValueError(f"coverage.json ranges do not match embedded TTF cmap for '{fname}'")
            except Exception as exc:
                errors.append(f"[core] Invalid {cov_entry}: {exc}")

    # 3. Stories index & timeline trans_name/trans_text contract.
    packed = "stories/timelines.pack"
    if caps.get("story_timelines_pack") is True:
        try:
            if zf.namelist().count(packed) != 1 or zf.getinfo(packed).file_size > MAX_STORY_PACK_BYTES:
                raise ValueError("missing, duplicated or oversized pack")
            if "stories/index.json" in names and json.loads(zf.read("stories/index.json")) != {}:
                raise ValueError("loose index must be empty in pack mode")
            if any(n.startswith("stories/") and n.endswith(".json") and n != "stories/index.json" for n in names):
                raise ValueError("unexpected loose story in pack mode")
            raw = zf.read(packed)
            if _sha256_bytes(raw) != caps.get("story_timelines_sha256"):
                raise ValueError("story_timelines_sha256 mismatch")
            _validate_story_pack(raw, manifest["counts"]["stories"], errors)
        except (ValueError, KeyError, RecursionError) as exc:
            errors.append(f"[core] Invalid timelines.pack: {exc}")
    elif packed in names or "story_timelines_sha256" in caps:
        errors.append("[core] Missing story_timelines_pack capability")
    elif "stories/index.json" not in names:
        errors.append("[core] Missing stories/index.json")
    else:
        try:
            index_obj = json.loads(zf.read("stories/index.json").decode("utf-8"))
            if index_obj is None:
                raise ValueError("expected an object")
        except Exception as exc:
            errors.append(f"[core] Invalid stories/index.json: {exc}")
            index_obj = None

        if isinstance(index_obj, dict):
            if len(index_obj) != manifest.get("counts", {}).get("stories"):
                errors.append("[core] stories/index.json count mismatch")
            for sid_str, rel in index_obj.items():
                if not re.fullmatch(r"[0-9]{1,10}", sid_str) or not 0 < int(sid_str) <= 2147483647:
                    errors.append(f"[core] Invalid story_id key in stories/index.json: '{sid_str}'")
                    continue
                if not isinstance(rel, str) or rel.startswith("/") or ".." in Path(rel).parts:
                    errors.append(f"[core] Invalid relative path in stories/index.json: '{rel}'")
                    continue
                full_entry = f"stories/{rel}"
                if full_entry not in names:
                    errors.append(f"[core] stories/index.json target missing: '{full_entry}'")
                    continue
                try:
                    tl = json.loads(zf.read(full_entry).decode("utf-8"))
                except Exception as exc:
                    errors.append(f"[core] Invalid story timeline JSON '{full_entry}': {exc}")
                    continue
                _validate_timeline(tl, int(sid_str), full_entry, errors)
        elif index_obj is not None:
            errors.append("[core] Invalid stories/index.json object")

    # 4. text_settings.json zero empty overflow & valid font references.
    if "text_settings.json" in names:
        try:
            ts = json.loads(zf.read("text_settings.json").decode("utf-8"))
        except Exception as exc:
            errors.append(f"[core] Invalid text_settings.json: {exc}")
            ts = None
        if isinstance(ts, dict):
            for path, rule in ts.items():
                if not isinstance(rule, dict):
                    continue
                if rule.get("overflow") == "":
                    errors.append(f"[core] Forbidden empty overflow string in text_settings.json['{path}']")
                font_ref = rule.get("font")
                if isinstance(font_ref, str) and font_ref:
                    if font_ref.lower() not in staged_fonts and Path(font_ref).stem.lower() not in staged_fonts:
                        errors.append(
                            f"[core] text_settings.json['{path}'] references unstaged font '{font_ref}'"
                        )

    # 5. Backreference scan across dictionaries + credit preservation check.
    backref_errors: list[str] = []
    ui_obj: Optional[dict[str, Any]] = None
    shards = sorted(name for name in names if name.startswith("master/") and name.count("/") == 1
                    and name.lower().endswith(".json") and name[7:-5] in ACTION_TABLES)
    for dict_file in ("master.json", "const_text.json", "ui_paths.json", "story.json", *shards):
        if dict_file not in names:
            errors.append(f"[core] Missing required dictionary '{dict_file}'")
            continue
        try:
            is_master = dict_file == "master.json" or dict_file in shards
            parsed = json.loads(zf.read(dict_file).decode("utf-8"),
                                object_pairs_hook=master.unique if is_master else None)
        except Exception as exc:
            errors.append(f"[core] Invalid JSON in '{dict_file}': {exc}")
            continue
        if is_master:
            tables = {dict_file[7:-5]: parsed} if dict_file in shards else parsed
            if isinstance(tables, dict):
                for table in sorted(ACTION_TABLES):
                    rows = tables.get(table)
                    if not isinstance(rows, dict):
                        continue
                    for row, cells in rows.items():
                        if isinstance(cells, dict):
                            for column in cells:
                                if protected_action_cell(table, column):
                                    errors.append(f"[core] Protected or invalid action cell in {dict_file}: "
                                                  f"{table}[{row}][{column}]")
        if dict_file == "ui_paths.json" and isinstance(parsed, dict):
            ui_obj = parsed
        if dict_file == "story.json" and isinstance(parsed, dict) and ui_obj:
            wildcard = ui_obj.get("*", {})
            if isinstance(wildcard, dict):
                eager = {normalize_newlines(normalize_playername(k)) for k in wildcard}
                if any(normalize_newlines(normalize_playername(k)) in eager for k in parsed):
                    errors.append("[core] Duplicate wildcard UI and story fallback keys")
        _check_backrefs_in_obj(parsed, dict_file, backref_errors)
    errors.extend(backref_errors)

    if require_credits:
        upstream_repo = str(manifest.get("upstream_repo", ""))
        if upstream_repo.rstrip("/").endswith("ImaterialC/PriconneRe-TL"):
            wild = ui_obj.get("*") if isinstance(ui_obj, dict) else None
            credit_val = wild.get("■ご注意■") if isinstance(wild, dict) else None
            if not isinstance(credit_val, str) or "Priconne TL Team" not in credit_val:
                errors.append("[core] PriconneRe-TL credit entry '■ご注意■' missing or altered in ui_paths.json['*']")
        elif not manifest.get("credits"):
            errors.append("[core] Manifest 'credits' array must be non-empty when require_credits=True")


def _validate_textures_contents(zf: zipfile.ZipFile, errors: list[str]) -> None:
    _validate_overlay(zf, errors, core=False)
    for name in sorted(zf.namelist()):
        if name.endswith("/"):
            continue
        lower = name.lower()
        if "/foramd/" in lower or lower.startswith("textures/texture2d/foramd/"):
            errors.append(f"[textures] Forbidden ForAMD asset leaked: '{name}'")
        if lower.endswith(".psd") or lower.endswith(".rar"):
            errors.append(f"[textures] Forbidden source file leaked: '{name}'")
        if name.startswith("textures/Atlas/") and lower.endswith(".json"):
            try:
                obj = json.loads(zf.read(name).decode("utf-8"))
            except Exception as exc:
                errors.append(f"[textures] Invalid Atlas JSON '{name}': {exc}")
                continue
            if not isinstance(obj, dict):
                errors.append(f"[textures] Atlas JSON '{name}' must be an object")
                continue
            if "mSprites" in obj:
                errors.append(f"[textures] Unconverted 'mSprites' key found in '{name}'")
            sprites = obj.get("sprites")
            if not isinstance(sprites, list):
                errors.append(f"[textures] Missing 'sprites' array in '{name}'")
                continue
            for idx, sp in enumerate(sprites):
                if isinstance(sp, dict) and "border" in sp:
                    errors.append(f"[textures] Ambiguous 'border' array found in '{name}' sprites[{idx}]")


def validate_pack(
    pack_dir: Path,
    schema_path: Optional[Path] = None,
    *,
    require_credits: bool = True,
    verify_font_objects: bool = False,
) -> list[str]:
    """Validate an Eris pack output directory strictly; return list of error strings (empty == pass)."""
    errors: list[str] = []
    manifest_path = pack_dir / "eris-pack.json"
    if not manifest_path.is_file():
        return [f"Missing outer manifest: '{manifest_path}'"]

    try:
        manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    except Exception as exc:
        return [f"Invalid JSON in outer eris-pack.json: {exc}"]

    if not isinstance(manifest, dict):
        return ["Outer eris-pack.json root must be an object"]

    resolved_schema = schema_path or _default_schema_path()
    if resolved_schema is not None and resolved_schema.is_file():
        try:
            import jsonschema

            schema = json.loads(resolved_schema.read_text(encoding="utf-8"))
            validator = jsonschema.Draft202012Validator(schema)
            for err in sorted(validator.iter_errors(manifest), key=lambda e: list(e.path)):
                loc = ".".join(str(p) for p in err.path) or "<root>"
                errors.append(f"[schema] {loc}: {err.message}")
        except ImportError:
            errors.append("[schema] jsonschema package not installed; cannot validate eris-pack.json schema")
    elif schema_path is not None:
        errors.append(f"[schema] Schema file not found: '{schema_path}'")

    tiers = manifest.get("tiers")
    if not isinstance(tiers, dict) or "core" not in tiers:
        errors.append("Manifest missing required 'tiers.core' descriptor")
        return errors

    for tier_name in ("core", "textures"):
        if tier_name not in tiers:
            continue
        tier = tiers[tier_name]
        if not isinstance(tier, dict):
            errors.append(f"[{tier_name}] Tier descriptor must be an object")
            continue
        archive_name = str(tier.get("archive", ""))
        zip_path = pack_dir / archive_name
        if not zip_path.is_file():
            errors.append(f"[{tier_name}] Missing tier archive: '{zip_path}'")
            continue
        actual_size = zip_path.stat().st_size
        if actual_size != tier.get("size_bytes"):
            errors.append(f"[{tier_name}] Archive size mismatch: actual={actual_size}, manifest={tier.get('size_bytes')}")
        actual_sha = _sha256_file(zip_path)
        if actual_sha != tier.get("sha256"):
            errors.append(f"[{tier_name}] Archive SHA-256 mismatch: actual={actual_sha}, manifest={tier.get('sha256')}")

        try:
            with zipfile.ZipFile(zip_path, "r") as zf:
                checksums_file = str(tier.get("checksums_file", f"pack-checksums.{tier_name}.json"))
                _validate_zip_paths_and_checksums(zf, tier_name, checksums_file, errors)
                if tier_name == "core":
                    _validate_core_contents(
                        zf, manifest, require_credits, verify_font_objects, errors
                    )
                else:
                    _validate_textures_contents(zf, errors)
        except zipfile.BadZipFile as exc:
            errors.append(f"[{tier_name}] Corrupt ZIP archive '{zip_path}': {exc}")

    return errors
