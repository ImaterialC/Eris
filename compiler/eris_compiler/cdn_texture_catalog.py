"""Content-verified JP bundle inventory and deterministic pack-time ownership."""
from __future__ import annotations

import base64
import hashlib
import os
import zlib
import json
import re
import time
import urllib.request
from collections import defaultdict
from fnmatch import fnmatchcase
from pathlib import Path

from PIL import Image, ImageChops, ImageStat

DATA = Path(__file__).resolve().parents[1] / "data"
CDN = "https://prd-priconne-redive.akamaized.net/dl"


def encode(obj):
    return json.dumps(obj, ensure_ascii=False, sort_keys=True, separators=(",", ":")).encode()


def digest(data):
    return hashlib.sha256(data).hexdigest()


def save(path, obj):
    path.parent.mkdir(parents=True, exist_ok=True)
    temp = path.with_suffix(".partial")
    temp.write_bytes(encode(obj))
    temp.replace(path)


def source_names(en):
    return {p.stem.split("[")[0].strip() for folder in ("Texture", "Other/Alpha")
            for p in (en / folder).rglob("*.png")}


def metadata(catalog):
    """Project a refresh or an older seed onto portable evidence only."""
    result = {k: v for k, v in catalog.items() if k != "samples"}
    result["bundles"] = {path: {k: v for k, v in bundle.items() if k != "unindexed"}
                         for path, bundle in catalog["bundles"].items()}
    for bundle in result["bundles"].values():
        bundle["textures"] = {name: {k: v for k, v in row.items() if k != "id"}
                              for name, row in bundle["textures"].items()}
    return result


def save_catalog(path, catalog):
    # Store repeated records as columns. Only fixed-length digests change
    # encoding. The matcher and policy always see the original hex values.
    data = metadata(catalog)
    columns = {
        "bundles": ["manifest", "md5", "size", "textures"],
        "textures": ["width", "height", "format", "mips", "jp_group", "jp_sig8"],
        "roots": ["bundle", "platform", "comparison", "rms", "sha256", "md5", "android_md5", "windows_md5"],
    }
    data["columns"] = columns
    data["base64_digests"] = ["jp_group", "sha256", "md5", "android_md5", "windows_md5"]

    def pack(rows, keys):
        result = {}
        for name, row in rows.items():
            if row.keys() - set(keys):
                raise ValueError(f"Unexpected catalog fields for {name}")
            values = [base64.b64encode(bytes.fromhex(row[k])).decode("ascii")
                      if k in row and k in data["base64_digests"] else row.get(k) for k in keys]
            while values and values[-1] is None:
                values.pop()
            result[name] = values
        return result

    data["roots"] = pack(data.get("roots", {}), columns["roots"])
    for bundle in data["bundles"].values():
        bundle["textures"] = pack(bundle["textures"], columns["textures"])
    data["bundles"] = pack(data["bundles"], columns["bundles"])
    save(path, data)


def load_catalog(path):
    data = json.loads(path.read_bytes())
    columns = data.pop("columns", None)
    if columns:
        digests = data.pop("base64_digests")

        def unpack(rows, keys):
            result = {}
            for name, values in rows.items():
                if not isinstance(values, list) or len(values) > len(keys):
                    raise ValueError(f"Invalid catalog record for {name}")
                result[name] = {k: base64.b64decode(v, validate=True).hex() if k in digests else v
                                for k, v in zip(keys, values) if v is not None}
            return result

        data["roots"] = unpack(data["roots"], columns["roots"])
        data["bundles"] = unpack(data["bundles"], columns["bundles"])
        for bundle in data["bundles"].values():
            bundle["textures"] = unpack(bundle["textures"], columns["textures"])
    return metadata(data)


def bundle_scope(path):
    path = path.replace("\\", "/").translate(str.maketrans("ABCDEFGHIJKLMNOPQRSTUVWXYZ", "abcdefghijklmnopqrstuvwxyz"))
    path = re.sub(r"^[ab]/", "", path).removesuffix(".unity3d")
    if any(x in ("", ".", "..") for x in path.split("/")) or re.search(r"[:?#%\x00-\x1f]", path):
        raise ValueError(f"Invalid bundle path {path!r}")
    return path


def lifecycle(scope, rules):
    matches = [(("*" not in p and "?" not in p, len(p.replace("*", "").replace("?", ""))), kind)
               for p, kind in rules["lifecycle"].items() if fnmatchcase(scope, p)]
    if not matches:
        return "unknown"
    top = max(matches)[0]
    kinds = {kind for score, kind in matches if score == top}
    if len(kinds) != 1 or not kinds <= {"mutable", "stable"}:
        raise ValueError(f"Conflicting lifecycle for {scope}")
    return kinds.pop()


def sig8(image):
    return image.convert("RGBA").transform(
        (8, 8), Image.Transform.EXTENT, (0, 0, *image.size), Image.Resampling.BILINEAR
    ).tobytes().hex()


def read_rows(data):
    for line in data.decode("utf-8-sig").splitlines():
        fields = line.split(",")
        if len(fields) == 6 and not fields[-1]:
            fields.pop()
        path, md5, token, group, size = fields
        if (not re.fullmatch(r"(?:manifest|a|b)/[a-zA-Z0-9_./ -]+", path)
                or any(s in ("", ".", "..") for s in path.split("/"))
                or not re.fullmatch("[0-9a-f]{32}", md5)
                or not re.fullmatch("[0-9a-fA-F]{2,128}", token) or not size.isdecimal()):
            raise ValueError(f"Malformed CDN row {line!r}")
        yield path, (md5, token, int(size))


def inspect_bundle(data, guarded, names):
    import UnityPy
    UnityPy.config.FALLBACK_UNITY_VERSION = "6000.0.58f2"
    textures, ambiguous, images, unindexed = {}, set(), {}, set()
    env = UnityPy.load(data)
    if not env.files:
        raise ValueError("Unreadable bundle")
    for obj in env.objects:
        if obj.type.name != "Texture2D":
            continue
        tex = obj.read()
        name = tex.m_Name
        if not name or name not in names:
            if name:
                unindexed.add(name)
            continue
        if not (0 < tex.m_Width <= 16384 and 0 < tex.m_Height <= 16384 and tex.m_Width * tex.m_Height <= 16777216):
            raise ValueError(f"Unsafe texture dimensions for {name}")
        if name in textures or name in ambiguous:
            textures.pop(name, None)
            images.pop(name, None)
            ambiguous.add(name)
            continue
        raw = tex.get_image_data()
        if not raw:
            raise ValueError(f"Missing image data for {name}")
        row = dict(width=tex.m_Width, height=tex.m_Height,
                   format=int(tex.m_TextureFormat), mips=tex.m_MipCount, jp_group=digest(raw))
        textures[name] = row
        images[name] = tex.image.convert("RGBA")
        if guarded:
            row["jp_sig8"] = sig8(images[name])
    return textures, sorted(ambiguous), images, sorted(unindexed)


def matches(value, patterns):
    return any(fnmatchcase(value, p) for p in patterns)


def fetch_cdn_delta_bundles(base, rules, en, truth_version, cache_dir, cdn_dir=None,
                            platform="Android", live=True, seeds=()):
    if not re.fullmatch("[0-9]+", truth_version or "") or platform not in ("Windows", "Android"):
        raise ValueError("Pin truth version and platform for discovery")
    if base["platform"] != platform:
        raise ValueError("Wrong catalog platform")
    policy = rules["discovery"]
    cache = cache_dir / platform
    state = cache / "inventory.json"
    last = json.loads(state.read_bytes()) if state.exists() else {}
    if last.get("seed") != digest(encode(base)):
        last = {}
    prior = {**base["bundles"], **last.get("bundles", {})}
    url = f"{CDN}/Resources/{truth_version}/Jpn/AssetBundles/{platform}/"
    budget = {k: policy[k] for k in ("manifest_bytes", "bundle_bytes")}
    deadline = time.monotonic() + policy["seconds"]
    stats = dict(manifest_bytes=0, bundle_bytes=0, reused=0, excluded=0, failures={})

    def load(path, row=None):
        manifest = path.startswith("manifest/")
        md5, token, size = row or ("", "", 0)
        cached = cache / "manifests" / md5 if manifest and md5 else None
        candidates = [cached] if cached else []
        if cdn_dir:
            candidates += [cdn_dir / path]
            if manifest:
                candidates.append(cdn_dir / "manifests" / truth_version / Path(path).name)
            else:
                family, _, tail = Path(path).name.partition("_")
                candidates += [cdn_dir / path[0] / family / "assetbundle" / n for n in (Path(path).name, tail) if n]
        for f in candidates:
            if f.is_file() and (not row or f.stat().st_size == size):
                data = f.read_bytes()
                if not row or hashlib.md5(data).hexdigest() == md5:
                    return data
        key = "manifest_bytes" if manifest else "bundle_bytes"
        limit = budget[key] - stats[key]
        if not live or limit <= 0 or size > limit or time.monotonic() >= deadline:
            raise OSError("Deferred by budget or offline")
        target = url + path if manifest else f"{CDN}/pool/AssetBundles/{token[:2]}/{token}"
        with urllib.request.urlopen(target, timeout=min(15, max(1, deadline-time.monotonic()))) as response:
            if response.geturl() != target:
                raise ValueError("Unexpected CDN redirect")
            data = response.read((size if row else limit) + 1)
        stats[key] += len(data)
        if len(data) > limit or row and (len(data) != size or hashlib.md5(data).hexdigest() != md5):
            raise OSError(f"Invalid CDN bytes for {path}")
        if cached:
            cached.parent.mkdir(parents=True, exist_ok=True)
            cached.write_bytes(data)
        return data

    root = load("manifest/manifest_assetmanifest")
    seen, manifests, entries, normalized = {}, {}, {}, {}

    def walk(data, parent, ancestors):
        for path, row in read_rows(data):
            if path in ancestors or seen.setdefault(path, row) != row:
                raise ValueError(f"Cycle or conflicting CDN row {path}")
            if path.startswith("manifest/"):
                if path not in manifests:
                    manifests[path] = row[0]
                    walk(load(path, row), path, ancestors | {path})
            elif path.lower().endswith(".unity3d"):
                scope = bundle_scope(path)
                if normalized.setdefault(scope, path) != path:
                    raise ValueError(f"Ambiguous normalized scope {scope}")
                entries[path] = (row, parent)

    walk(root, "manifest/manifest_assetmanifest", {"manifest/manifest_assetmanifest"})
    if set(seeds) - entries.keys():
        raise ValueError("Kyouka paths absent from pinned manifest")
    names = source_names(en)
    names_sha = digest(encode(sorted(names)))
    samples = last.get("samples", {})
    # New events need a comparison pool even on a cold runner. Rehydrate
    # unchanged event bundles progressively, without dropping their metadata.
    event_changed = (any(event_number(path, rules) and base["bundles"].get(path, {}).get("md5") != row[0]
                         for path, (row, _) in entries.items())
                     or any(event_number(path, rules) for path in base["bundles"].keys() - entries.keys()))
    folded = {name.lower() for name in names}
    revision = digest(encode([rules, sorted(names)]))
    done = last.get("done", {}) if last.get("revision") == revision else {}
    pending = last.get("pending", {})
    epoch = last.get("epoch", 0) + 1
    requested = set(rules["bindings"].values())
    requested.update(proof["bundle"] for proof in rules["season_bindings"].values())
    needed = (set(last.get("required", [])) & entries.keys()) if last.get("revision") == revision else set()
    needed.update("unresolved:" + scope for scope in requested - normalized.keys())
    queue, bundles, complete = [], {}, {}
    stats.update(invalidated=0, unchanged_manifests=sum(
        base.get("manifests", {}).get(path) == md5 for path, md5 in manifests.items()))
    # Cache only evidence for the current source bytes and inventory generation.
    history = last.get("roots", base.get("roots", {}))
    result = dict(schema_version=1, version=1, platform=platform, truth_version=truth_version, root_sha256=digest(root),
                  manifests=manifests, bundles=bundles, roots={}, folders={}, names_sha256=names_sha,
                  extractor=1, policy_sha256=digest(encode(rules)))
    for rel, proof in history.items():
        key = normalized.get(proof["bundle"])
        pinned = proof["md5"] if proof["platform"] == platform else proof.get(platform.lower() + "_md5")
        if (key and entries[key][0][0] == pinned
                and rel.startswith("Texture/") and len(rel.split("/")) == 2 and "\\" not in rel
                and (en / rel).is_file() and digest((en / rel).read_bytes()) == proof["sha256"]):
            result["roots"][rel] = proof
    for path, ((md5, token, size), parent) in entries.items():
        scope = bundle_scope(path)
        known = prior.get(path)
        kind = lifecycle(scope, rules)
        if (known and known["md5"] == md5 and known.get("size", size) == size
                and (kind == "stable" or all(
                "jp_sig8" in t for t in known["textures"].values()))):
            bundles[path] = dict(known, manifest=parent, size=size)
            stats["reused"] += 1
            needed.discard(path)
            missing_samples = event_changed and event_number(path, rules) and any(
                t["jp_group"] not in samples for t in known["textures"].values())
            # Only the local inventory knows negative matches. A new Re-TL
            # name can be present in a bundle whose MD5 has not changed.
            revisit = (bool(names.intersection(known["unindexed"])) if "unindexed" in known
                       else base.get("names_sha256") != names_sha)
            if missing_samples or revisit:
                queue.append((1, pending.get(path, epoch), size, path))
            continue
        if known:
            stats["invalidated"] += 1
        if known or kind == "mutable" or scope in requested or path in seeds or matches(path, policy["include"]):
            needed.add(path)
        elif done.get(path) == md5 and path not in seeds:
            complete[path] = md5
            continue
        related = scope.partition("_")[2] in folded or scope in folded
        if path in needed:
            priority = 0
        elif not related and (matches(parent, policy["exclude_manifest"]) or matches(path, policy["exclude_bundle"])):
            stats["excluded"] += 1
            continue
        else:
            priority = 1 if related or matches(path, policy["likely"]) else 2
        queue.append((priority, pending.get(path, epoch), size, path))
    remaining = {p: age for _, age, _, p in queue}
    # Reserve part of the byte budget for unknown families, then spend any surplus.
    ordered = sorted(queue)
    hot, likely, probes = ([job for job in ordered if job[0] == i] for i in range(3))
    def reserve(jobs, limit):
        first, rest = [], []
        for job in jobs:
            if job[2] <= limit:
                first.append(job)
                limit -= job[2]
            else:
                rest.append(job)
        return first, rest

    initial, overflow = reserve(probes, policy["probe_bytes"])
    # Age the overflow together with likely bundles so that large probes get a turn.
    tail = sorted(likely + overflow, key=lambda j: (j[1], j[0], j[2], j[3]))
    for _, _, _, path in hot + initial + tail:
        if time.monotonic() >= deadline:
            break
        row, parent = entries[path]
        if live and row[2] > budget["bundle_bytes"] - stats["bundle_bytes"] and not cdn_dir:
            continue
        try:
            data = load(path, row)
            textures, ambiguous, images, unindexed = inspect_bundle(data, lifecycle(bundle_scope(path), rules) != "stable", names)
            if ambiguous:
                raise ValueError(f"Ambiguous Texture2D objects {ambiguous}")
            if not textures and (bundle_scope(path) in requested or path in seeds
                                 or lifecycle(bundle_scope(path), rules) == "mutable"):
                raise ValueError("Required bundle lacks matching texture data")
            if textures:
                bundles[path] = dict(manifest=parent, md5=row[0], size=row[2], textures=textures, unindexed=unindexed)
                if event_number(path, rules):
                    for name, image in images.items():
                        samples[textures[name]["jp_group"]] = thumbnail(image)
                record_evidence(en, result, path, images)
            else:
                complete[path] = row[0]
            remaining.pop(path)
            needed.discard(path)
        except Exception as exc:
            if len(stats["failures"]) < 100:
                stats["failures"][path] = str(exc)
            remaining[path] = epoch + 1
    samples = {t["jp_group"]: samples[t["jp_group"]]
               for path, bundle in bundles.items() if event_number(path, rules)
               for t in bundle["textures"].values() if t["jp_group"] in samples}

    def event_pool(cat):
        return {path: (b["md5"], sorted(b["textures"])) for path, b in cat["bundles"].items()
                if event_number(path, rules)}

    if event_pool(base) == event_pool(result):
        result["folders"] = dict(base.get("folders", {}))
    if samples:
        result["folders"].update(event_votes(en, result, rules, samples))
    if any(path in bundles for path in remaining):
        result.pop("names_sha256")
    stats["oversized"] = sum(size > budget["bundle_bytes"] and path in remaining for _, _, size, path in queue)
    stats.update(elapsed_seconds=round(policy["seconds"] + time.monotonic() - deadline, 3),
                 pending=len(remaining), required=sorted(needed), removed=sorted(prior.keys()-entries.keys()),
                 complete=not remaining and not needed)
    save(state, dict(seed=digest(encode(base)), revision=revision, epoch=epoch, bundles=bundles,
                     roots=result["roots"], samples=samples, pending=remaining,
                     done=complete, required=sorted(needed)))
    return metadata(result), stats


def event_number(path, rules):
    match = re.fullmatch(rules["event_identity"], bundle_scope(path))
    return match[1] if match else None


def thumbnail(image):
    pixels = image.convert("RGBA").resize((32, 32), Image.Resampling.BILINEAR).tobytes()
    return base64.b64encode(zlib.compress(pixels, 9)).decode("ascii")


def event_votes(en, catalog, rules, samples):
    candidates = defaultdict(list)
    for path, bundle in sorted(catalog["bundles"].items()):
        event = event_number(path, rules)
        if not event:
            continue
        for name, item in bundle["textures"].items():
            candidates[name, item["width"], item["height"]].append((event, item["jp_group"]))
    images = {}
    votes = defaultdict(dict)
    for file in sorted((en / "Texture/Event").rglob("*.png")):
        rel = file.relative_to(en)
        if len(rel.parts) < 4 or not re.match(r"^\d+", rel.parts[2]):
            continue
        name = file.stem.split("[")[0].strip()
        with Image.open(file) as source:
            pool = candidates.get((name, *source.size), [])
            if len(pool) < 2 or any(group not in samples for _, group in pool):
                continue
            target = source.convert("RGBA").resize((32, 32), Image.Resampling.BILINEAR)
        distances = []
        for event, group in pool:
            if group not in images:
                data = zlib.decompress(base64.b64decode(samples[group], validate=True))
                images[group] = Image.frombytes("RGBA", (32, 32), data)
            diff = ImageChops.difference(target, images[group])
            distances.append((round(sum(ImageStat.Stat(diff).mean) / 4, 3), event))
        (best, event), (runner, _) = sorted(distances)[:2]
        if best < 32 and runner - best >= 4:
            folder = "/".join(rel.parts[:3])
            votes[folder][name] = [event, best, runner, rel.as_posix(), digest(file.read_bytes())]
    return {k: v for k, v in votes.items() if len(v) >= 2 and len({a[0] for a in v.values()}) == 1}


def record_evidence(en, result, path, images):
    row = result["bundles"][path]
    for p in (en / "Texture").glob("*.png"):
        name = p.stem.split("[")[0].strip()
        if name not in images:
            continue
        with Image.open(p) as source:
            if source.size != images[name].size:
                continue
            rms = max(ImageStat.Stat(ImageChops.difference(source.convert("RGBA"), images[name])).rms)
        key = p.relative_to(en).as_posix()
        if rms < result["roots"].get(key, {}).get("rms", 999):
            result["roots"][key] = dict(comparison=1, sha256=digest(p.read_bytes()), rms=round(rms, 6), md5=row["md5"],
                                        bundle=bundle_scope(path), platform=result["platform"])


def build_catalog_from_cdn(en, catalog=None, cdn_dir=None, truth_version=None, cache_dir=None,
                           live=False, platform="Android", seeds=()):
    rules = json.loads((DATA / "texture_scope_rules.json").read_bytes())
    base = load_catalog(catalog or DATA / "texture_bundle_catalog.json")
    if (rules["version"] != 1 or base.get("schema_version", base.get("version")) != 1
            or base.get("extractor", 1) != 1 or set(rules["add"]) & set(rules["remove"])):
        raise ValueError("Invalid texture scope policy/catalog")
    if platform != base["platform"]:
        if catalog or not cdn_dir:
            raise ValueError("Incompatible catalog platform")
        base = dict(version=1, platform=platform, bundles={})
    stats = {"mode": "pinned", "complete": False}
    if live or cdn_dir:
        if live and not cache_dir:
            raise ValueError("Live discovery requires --cache-dir")
        base, stats = fetch_cdn_delta_bundles(base, rules, en, truth_version,
            Path(os.environ.get("ERIS_TEXTURE_CACHE", (cache_dir or Path(".cache")) / "texture-scopes")),
            cdn_dir, platform, live, seeds)
        stats["mode"] = "delta" if live else "local"
    stats.update(catalog_sha256=digest(encode(base)), policy_sha256=digest(encode(rules)),
                 platform=platform, truth_version=base["truth_version"], root_sha256=base["root_sha256"])
    return rules, base, stats


def inventory(cat):
    by_name = defaultdict(dict)
    seen = set()
    for path, bundle in sorted(cat["bundles"].items()):
        scope = bundle_scope(path)
        if scope in seen or not re.fullmatch("[0-9a-f]{32}", bundle["md5"]):
            raise ValueError(f"Ambiguous bundle {path}")
        seen.add(scope)
        for name, row in bundle["textures"].items():
            if not re.fullmatch("[0-9a-f]{64}", row["jp_group"]):
                raise ValueError("Invalid JP digest")
            by_name[name][scope] = dict(row, md5=bundle["md5"])
    return by_name


def folder_ids(en, cat, rules, inventory_by_name):
    ids = defaultdict(set)
    for p in (en / "Texture/Event").rglob("*"):
        rel = p.relative_to(en)
        if len(rel.parts) < 4 or not p.is_file():
            continue
        match = re.fullmatch(rules["event_anchor"], p.stem.split("[")[0].strip())
        if match:
            ids["/".join(rel.parts[:3])].add(match[1])
    for folder, votes in cat.get("folders", {}).items():
        confirmed = set()
        for name, (event, distance, runner, path, sha) in votes.items():
            if (not folder.startswith("Texture/Event/") or not path.startswith(folder + "/")
                    or "\\" in path or ":" in path or ".." in path.split("/")):
                raise ValueError("Invalid vote path")
            f = en / path
            if (distance < 32 and runner - distance >= 4 and f.is_file() and digest(f.read_bytes()) == sha
                    and matches_any_event(inventory_by_name[name], rules, event)):
                confirmed.add((event, name))
        if len(confirmed) >= 2:
            ids[folder].update(e for e, _ in confirmed)
    return ids


def matches_any_event(candidates, rules, event):
    return [s for s in candidates if fnmatchcase(s, rules["event_scope"].format(id=event))]


def resolve_retl_variants(name, rows, candidates, ids, rules, report):
    """Reserve all direct claims before expanding identical stable JP groups."""
    owners, seasons = {}, []
    free = defaultdict(list)
    for scope, texture in candidates.items():
        if lifecycle(scope, rules) == "stable":
            key = tuple(texture[k] for k in ("width", "height", "format", "mips", "jp_group"))
            free[key].append(scope)
    for row in rows:
        path = row["id"]
        compatible = {s: t for s, t in candidates.items()
                      if (t["width"], t["height"]) == (row["width"], row["height"])}
        events = ids.get("/".join(path.split("/")[:3]), set())
        binding = rules["bindings"].get(path)
        proof = rules["season_bindings"].get(row["sha256"], {})
        if not binding and proof:
            binding = proof["bundle"]
        if binding:
            direct = [binding] if binding in compatible else []
            source = "binding"
        elif re.match(r"Texture/Event/\d+", path):
            direct = matches_any_event(compatible, rules, next(iter(events))) if len(events) == 1 else []
            source = "event"
        else:
            direct = list(compatible) if len(rows) == 1 and len(candidates) == 1 else []
            source = "unique"
        if len(direct) != 1:
            report.append([path, "no_direct_claim"])
            continue
        scope = direct[0]
        jp = compatible[scope]
        if lifecycle(scope, rules) != "stable":
            if (proof.get("bundle") != scope or proof.get("md5") != jp["md5"]
                    or proof.get("jp_group") != jp["jp_group"] or not jp.get("jp_sig8")):
                report.append([path, "season_unverified"])
                continue
            seasons.append(dict(row, scope_mutable=True, scope_source="season", jp_sig8=jp["jp_sig8"],
                                bundle_scope=scope, bundle_scopes=[scope]))
            continue
        if scope in owners and owners[scope]["sha256"] != row["sha256"]:
            raise ValueError(f"Conflicting direct owners of {name} in {scope}")
        owner = owners.setdefault(scope, dict(row, scope_source=source))
        owner["slots"] = sorted(set(owner["slots"]) | set(row["slots"]), reverse=True)
    for key, scopes in free.items():
        edits = {owners[s]["sha256"]: owners[s] for s in scopes if s in owners}
        default = rules["group_defaults"].get(name, {}).get(key[-1])
        chosen = next(iter(edits.values())) if len(edits) == 1 else edits.get(default)
        for scope in scopes:
            if scope not in owners:
                if scope in rules.get("share_exclusions", {}).get(name, []):
                    report.append([name, "sharing_excluded", scope])
                elif chosen:
                    owners[scope] = chosen
                elif edits:
                    report.append([name, "conflicting_shared_edits", scope])
    grouped = {}
    for scope, row in sorted(owners.items()):
        asset = grouped.setdefault(row["sha256"], dict(row, scope_mutable=False, bundle_scope=scope, bundle_scopes=[]))
        asset["bundle_scopes"].append(scope)
        asset["slots"] = sorted(set(asset["slots"]) | set(row["slots"]), reverse=True)
    unique = {}
    for row in seasons:
        key = row["bundle_scope"], row["jp_sig8"]
        owner = unique.setdefault(key, row)
        if owner["sha256"] != row["sha256"]:
            raise ValueError(f"Conflicting seasonal owners of {name} in {key[0]}")
        owner["slots"] = sorted(set(owner["slots"]) | set(row["slots"]), reverse=True)
    return list(grouped.values()) + list(unique.values())


def legacy_projection(index):
    return dict({k: v for k, v in index.items() if k != "scope_rules"}, duplicates={},
                textures={k: v for k, v in index["textures"].items() if v["slots"] == ["main"]})


def validate_projection(index, legacy, caps):
    rules = index["scope_rules"]
    defaults, blocked = set(rules["defaults"]), set(rules["blocked"])
    if (legacy_projection(index) != legacy or not re.fullmatch("[0-9a-f]{64}", rules["revision"])
            or index["alpha"] or index["alpha_prefixes"] or blocked & index["duplicates"].keys()
            or defaults != blocked | index["duplicates"].keys() or defaults & index["textures"].keys()
            or sorted(defaults) != rules["defaults"] or sorted(blocked) != rules["blocked"]):
        raise ValueError("Invalid texture projections")
    count = len(index["atlases"])
    for name, rows in [*index["duplicates"].items(), *((n, [r]) for n, r in index["textures"].items())]:
        protected = name in defaults
        if not rows:
            raise ValueError("Empty texture variants")
        used = defaultdict(set)
        for row in rows:
            count += 1
            if row["slots"] not in (["main"], ["main", "alpha"]):
                raise ValueError("Invalid texture slots")
            if not protected and "bundle_scopes" not in row:
                if "bundle_scope" in row or "scope_mutable" in row:
                    raise ValueError("Incomplete binding")
                continue
            scopes = row["bundle_scopes"]
            if (not scopes or scopes != sorted(set(scopes)) or row["bundle_scope"] != scopes[0]
                    or not row["scope_source"] or type(row["scope_mutable"]) is not bool):
                raise ValueError("Invalid bundle scopes")
            sig = row.get("jp_sig8", "")
            if row["scope_mutable"]:
                if not protected or len(scopes) != 1 or not re.fullmatch("[a-f0-9]{512}", sig):
                    raise ValueError("Missing JP proof")
            elif "jp_sig8" in row:
                raise ValueError("Unexpected JP signature")
            for scope in scopes:
                if bundle_scope(scope) != scope or sig in used[scope] or used[scope] and (not sig or "" in used[scope]):
                    raise ValueError(f"Conflicting ownership for {name} in {scope}")
                used[scope].add(sig)
    if caps["scoped_texture_count"] != count:
        raise ValueError("Full texture count mismatch")
