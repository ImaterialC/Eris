from __future__ import annotations

import hashlib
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
            records = obj.read_typetree().get("dataArray")
        except Exception:
            records = None
        if not records:
            try:
                records = getattr(obj.read(), "dataArray", None)
            except Exception:
                continue
        if records:
            data_array = records
            break

    if data_array is None:
        raise ValueError(f"No ConstText dataArray MonoBehaviour found in '{bundle_path}'")

    dump: dict[str, str] = {}
    for rec in data_array:
        text_id = rec.get("TextId") if isinstance(rec, dict) else getattr(rec, "TextId", None)
        text_str = rec.get("TextString") if isinstance(rec, dict) else getattr(rec, "TextString", None)
        if text_id is None or not isinstance(text_str, str) or not text_str:
            continue
        if int(text_id) in COLLATION_TEXT_IDS:
            continue
        if not contains_japanese(text_str):
            continue
        key = str(int(text_id))
        if dump.setdefault(key, text_str) != text_str:
            raise ValueError(f"Conflicting ConstText records for ID {key}")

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
    timeout: int = 20,
    *, platform: str = "Windows", provenance: Optional[dict[str, str]] = None,
) -> Optional[Path]:
    """Versioned CDN fetch for consttext_consttext.unity3d."""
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

        if not re.fullmatch(r"[0-9]+", ver) or platform not in {"Windows", "Android"}:
            raise ValueError("invalid TruthVersion or platform")
        cdn = "https://prd-priconne-redive.akamaized.net/dl"
        base = f"{cdn}/Resources/{ver}/Jpn/AssetBundles/{platform}/manifest"
        with urllib.request.urlopen(f"{base}/consttext2_assetmanifest", timeout=timeout) as resp:
            manifest = resp.read()
        rows = [row.split(",") for row in manifest.decode("utf-8-sig").splitlines()]
        matches = [r for r in rows if r[0].split("/")[-1] == "consttext_consttext.unity3d"]
        if len(matches) != 1 or len(matches[0]) < 5:
            raise ValueError("expected one ConstText entry")
        _, md5, token, _, size, *_ = matches[0]
        if not re.fullmatch(r"[a-zA-Z0-9_-]{2,128}", token):
            raise ValueError("invalid ConstText pool token")
        bundle_url = f"{cdn}/pool/AssetBundles/{token[:2]}/{token}"
        dest_bundle.parent.mkdir(parents=True, exist_ok=True)
        tmp = dest_bundle.with_suffix(dest_bundle.suffix + ".tmp")
        b_req = urllib.request.Request(bundle_url, headers={"User-Agent": "eris-compiler/0.1"})
        with urllib.request.urlopen(b_req, timeout=timeout) as resp:
            data = resp.read()
        if len(data) != int(size) or hashlib.md5(data, usedforsecurity=False).hexdigest() != md5.lower():
            raise ValueError("ConstText content differs from manifest")
        tmp.write_bytes(data)
        tmp.replace(dest_bundle)
        if provenance is not None:
            provenance.update(truth_version=ver, manifest_sha256=hashlib.sha256(manifest).hexdigest(),
                              bundle_sha256=hashlib.sha256(data).hexdigest())
        logger.info("Downloaded consttext_consttext.unity3d -> %s", dest_bundle)
        return dest_bundle
    except Exception as exc:
        logger.warning("Opt-in ConstText CDN fetch failed (non-fatal): %s", exc)
        return None
