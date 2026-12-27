from __future__ import annotations

import json
import logging
import re
import urllib.request
from pathlib import Path
from typing import Any, Optional

from eris_compiler import master_deobfuscator as master
from eris_compiler.guards import COLLATION_TEXT_IDS, contains_japanese


logger = logging.getLogger(__name__)

PACKAGED_MASTER_QUERIES_PATH = Path(__file__).resolve().parent.parent / "data" / "master_queries.json"
SQLITE_MAGIC = b"SQLite format 3\x00"
GIT_LFS_POINTER_PREFIX = b"version https://git-lfs.github.com/spec/v1"

_RE_GITHUB_RAW_URL = re.compile(
    r"^https?://github\.com/([^/]+/[^/]+)/raw/(.+)$",
    re.IGNORECASE,
)
_RE_RAW_GH_USERCONTENT_URL = re.compile(
    r"^https?://raw\.githubusercontent\.com/([^/]+/[^/]+)/(.+)$",
    re.IGNORECASE,
)


def is_sqlite_bytes(data: bytes) -> bool:
    return len(data) >= len(SQLITE_MAGIC) and data[: len(SQLITE_MAGIC)] == SQLITE_MAGIC


def is_sqlite_file(path: Path) -> bool:
    if not path.is_file():
        return False
    try:
        with path.open("rb") as fp:
            return is_sqlite_bytes(fp.read(len(SQLITE_MAGIC)))
    except OSError:
        return False


def resolve_github_lfs_media_url(url: str) -> Optional[str]:
    """Rewrite GitHub raw URLs to media.githubusercontent.com when Git LFS pointers are returned."""
    m = _RE_GITHUB_RAW_URL.match(url.strip())
    if m:
        return f"https://media.githubusercontent.com/media/{m.group(1)}/{m.group(2)}"
    m = _RE_RAW_GH_USERCONTENT_URL.match(url.strip())
    if m:
        return f"https://media.githubusercontent.com/media/{m.group(1)}/{m.group(2)}"
    return None


def load_master_queries(extra_path: Optional[Path] = None) -> tuple[dict[str, Any], set[str]]:
    queries = master.load(PACKAGED_MASTER_QUERIES_PATH)
    baseline = set(master.definitions(queries))
    if extra_path is not None:
        extras = master.load(extra_path)
        master.definitions(extras)
        for name, item in extras.items():
            if name in queries:
                queries[name]["_extras"] = [item]
            else:
                queries[name] = item
        master.definitions(queries)
    return queries, baseline


def _download_bytes(url: str, timeout: int) -> bytes:
    req = urllib.request.Request(url, headers={"User-Agent": "eris-compiler/0.1"})
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        return resp.read()


def fetch_master_db(url: str, dest: Path, timeout: int = 120) -> Path:
    dest.parent.mkdir(parents=True, exist_ok=True)
    active_url = url
    data = _download_bytes(active_url, timeout=timeout)

    if data.startswith(GIT_LFS_POINTER_PREFIX):
        media_url = resolve_github_lfs_media_url(active_url)
        if not media_url:
            raise ValueError(
                f"Downloaded Git LFS pointer ({len(data)} bytes) from '{active_url}' "
                "and could not derive a media.githubusercontent.com URL"
            )
        logger.info("Detected Git LFS pointer from %s; re-fetching binary via %s", active_url, media_url)
        active_url = media_url
        data = _download_bytes(active_url, timeout=timeout)

    if not is_sqlite_bytes(data):
        raise ValueError(
            f"Downloaded master_jp.db from '{active_url}' is not a valid SQLite 3 database "
            f"(got {len(data)} bytes, prefix={data[:24]!r})"
        )

    tmp = dest.with_suffix(dest.suffix + ".tmp")
    tmp.write_bytes(data)
    tmp.replace(dest)
    logger.info("Downloaded master_jp.db (%d bytes) -> %s", len(data), dest)
    return dest


def extract_master_details(
    db_path: Path,
    queries: dict[str, Any],
    extra_anchors: Optional[Path] = None,
    out_json: Optional[Path] = None,
) -> master.MasterExtractionResult:
    if not is_sqlite_file(db_path):
        raise ValueError(f"Master DB '{db_path}' is not a valid SQLite 3 database (check for LFS pointer)")
    result = master.extract(db_path, queries, extra_anchors)
    if out_json:
        out_json.parent.mkdir(parents=True, exist_ok=True)
        out_json.write_text(json.dumps(result.dumped_master, ensure_ascii=False, separators=(",", ":")),
                            encoding="utf8")
    return result


def extract_master_db(
    db_path: Path, queries: dict[str, Any], out_json: Optional[Path] = None
) -> dict[str, dict[str, dict[str, str]]]:
    return extract_master_details(db_path, queries, out_json=out_json).dumped_master


def extract_const_text_bundle(
    bundle_path: Path,
    out_json: Optional[Path] = None,
) -> dict[str, str]:
    import UnityPy

    UnityPy.config.FALLBACK_UNITY_VERSION = "6000.0.0f1"
    env = UnityPy.load(str(bundle_path))

    data_array = None
    for obj in env.objects:
        if obj.type.name != "MonoBehaviour":
            continue
        try:
            mb = obj.read()
        except Exception:
            continue
        if hasattr(mb, "dataArray") and len(mb.dataArray) > 0:
            data_array = mb.dataArray
            break

    if data_array is None:
        raise ValueError(f"No ConstText dataArray MonoBehaviour found in '{bundle_path}'")

    dump: dict[str, str] = {}
    for rec in data_array:
        text_id = getattr(rec, "TextId", None)
        text_str = getattr(rec, "TextString", None)
        if text_id is None or not isinstance(text_str, str) or not text_str:
            continue
        if int(text_id) in COLLATION_TEXT_IDS:
            continue
        if not contains_japanese(text_str):
            continue
        dump[str(int(text_id))] = text_str

    if out_json is not None:
        out_json.parent.mkdir(parents=True, exist_ok=True)
        out_json.write_text(
            json.dumps(dump, ensure_ascii=False, separators=(",", ":")),
            encoding="utf-8",
        )
    return dump


def fetch_const_text_cdn(
    dest_bundle: Path,
    truth_version: Optional[str] = None,
    truth_version_url: Optional[str] = None,
    timeout: int = 15,
) -> Optional[Path]:
    """Opt-in, strictly non-fatal CDN fetch for consttext_consttext.unity3d."""
    try:
        ver = truth_version
        if not ver and truth_version_url:
            req = urllib.request.Request(truth_version_url, headers={"User-Agent": "eris-compiler/0.1"})
            with urllib.request.urlopen(req, timeout=timeout) as resp:
                vdata = json.loads(resp.read().decode("utf-8"))
            ver = str(vdata.get("TruthVersion", "")).strip()
        if not ver:
            logger.warning("ConstText CDN fetch skipped: no TruthVersion available.")
            return None

        manifest_base = (
            f"http://prd-priconne-redive.akamaized.net/dl/Resources/{ver}/Jpn/AssetBundles/Windows/manifest"
        )
        m_req = urllib.request.Request(
            f"{manifest_base}/manifest_assetmanifest",
            headers={"User-Agent": "eris-compiler/0.1"},
        )
        with urllib.request.urlopen(m_req, timeout=timeout) as resp:
            root_lines = resp.read().decode("utf-8", errors="replace").splitlines()

        candidate_manifests: list[str] = []
        for line in root_lines:
            name = line.split(",")[0].strip()
            if "consttext" in name.lower() or name.endswith("assetmanifest"):
                candidate_manifests.append(name)

        # Prefer manifest names explicitly mentioning consttext first.
        candidate_manifests.sort(key=lambda s: (0 if "consttext" in s.lower() else 1, s))

        cdn_hash: Optional[str] = None
        for mname in candidate_manifests:
            rel = mname if mname.startswith("manifest/") else f"manifest/{mname}"
            url = f"http://prd-priconne-redive.akamaized.net/dl/Resources/{ver}/Jpn/AssetBundles/Windows/{rel}"
            try:
                sub_req = urllib.request.Request(url, headers={"User-Agent": "eris-compiler/0.1"})
                with urllib.request.urlopen(sub_req, timeout=timeout) as resp:
                    for line in resp.read().decode("utf-8", errors="replace").splitlines():
                        parts = line.split(",")
                        if len(parts) >= 3 and "consttext_consttext.unity3d" in parts[0]:
                            cdn_hash = parts[2].strip()
                            break
            except Exception:
                continue
            if cdn_hash:
                break

        if not cdn_hash:
            logger.warning("ConstText bundle entry not found in CDN manifests (TruthVersion=%s).", ver)
            return None

        bundle_url = (
            f"http://prd-priconne-redive.akamaized.net/dl/pool/AssetBundles/{cdn_hash[:2]}/{cdn_hash}"
        )
        dest_bundle.parent.mkdir(parents=True, exist_ok=True)
        tmp = dest_bundle.with_suffix(dest_bundle.suffix + ".tmp")
        b_req = urllib.request.Request(bundle_url, headers={"User-Agent": "eris-compiler/0.1"})
        with urllib.request.urlopen(b_req, timeout=timeout) as resp:
            tmp.write_bytes(resp.read())
        tmp.replace(dest_bundle)
        logger.info("Downloaded consttext_consttext.unity3d -> %s", dest_bundle)
        return dest_bundle
    except Exception as exc:
        logger.warning("Opt-in ConstText CDN fetch failed (non-fatal): %s", exc)
        return None
