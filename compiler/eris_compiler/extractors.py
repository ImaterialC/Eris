from __future__ import annotations

import json
import logging
import re
import sqlite3
import urllib.request
from pathlib import Path
from typing import Any, Optional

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
    queries: dict[str, Any] = json.loads(PACKAGED_MASTER_QUERIES_PATH.read_text(encoding="utf-8"))
    baseline_hashes: set[str] = {
        str(info["hash"])
        for info in queries.values()
        if isinstance(info, dict) and info.get("hash")
    }
    if extra_path is not None and extra_path.is_file():
        extra: dict[str, Any] = json.loads(extra_path.read_text(encoding="utf-8"))
        for tbl_name, info in extra.items():
            if isinstance(info, dict):
                queries[tbl_name] = info
    return queries, baseline_hashes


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


def extract_master_db(
    db_path: Path,
    queries: dict[str, Any],
    out_json: Optional[Path] = None,
) -> dict[str, dict[str, dict[str, str]]]:
    if not is_sqlite_file(db_path):
        raise ValueError(
            f"Master DB '{db_path}' is not a valid SQLite 3 database "
            "(check if a Git LFS pointer file was downloaded instead of the binary)"
        )

    conn = sqlite3.connect(str(db_path))
    try:
        cur = conn.cursor()
        existing_tables: set[str] = {
            str(row[0])
            for row in cur.execute("SELECT name FROM sqlite_master WHERE type='table'")
            if row and row[0]
        }

        master_dump: dict[str, dict[str, dict[str, str]]] = {}
        hashed_matches = 0
        plain_matches = 0

        for tbl_name, info in queries.items():
            if not isinstance(info, dict):
                continue
            query = info.get("query")
            v1_hash = str(info.get("hash", "")).strip()
            is_comp = bool(info.get("is_composite", False))

            sql_to_run: Optional[str] = None
            used_plain = False
            if query and (not v1_hash or v1_hash in existing_tables):
                sql_to_run = query
            elif tbl_name in existing_tables:
                escaped = tbl_name.replace('"', '""')
                sql_to_run = f'SELECT * FROM "{escaped}"'
                used_plain = True

            if not sql_to_run:
                continue

            try:
                cur.execute(sql_to_run)
                rows = cur.fetchall()
            except sqlite3.Error as exc:
                logger.debug("Skipping master table %s: %s", tbl_name, exc)
                continue

            if used_plain:
                plain_matches += 1
            else:
                hashed_matches += 1

            tbl_data: dict[str, dict[str, str]] = {}
            for row in rows:
                if not row:
                    continue
                col0 = row[0]
                if col0 is None or (isinstance(col0, int) and col0 <= 0):
                    continue
                row_key = f"{col0}_{row[1]}" if is_comp and len(row) > 1 else str(col0)
                cells: dict[str, str] = {}
                for idx, val in enumerate(row):
                    if tbl_name == "unit_data" and idx == 2:
                        continue
                    if isinstance(val, str) and contains_japanese(val):
                        cells[str(idx)] = val
                if cells:
                    tbl_data[row_key] = cells
            if tbl_data:
                master_dump[tbl_name] = tbl_data

        if plain_matches > 0:
            logger.warning(
                "Used plain-table SELECT * fallback for %d table(s); ensure column order matches "
                "runtime master.db (do not pass subset/reordered derived DBs).",
                plain_matches,
            )
        logger.info(
            "Extracted %d translatable MasterDB tables (hashed=%d, plain=%d, total_sqlite_tables=%d)",
            len(master_dump),
            hashed_matches,
            plain_matches,
            len(existing_tables),
        )
    finally:
        conn.close()

    if out_json is not None:
        out_json.parent.mkdir(parents=True, exist_ok=True)
        out_json.write_text(
            json.dumps(master_dump, ensure_ascii=False, separators=(",", ":")),
            encoding="utf-8",
        )
    return master_dump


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
