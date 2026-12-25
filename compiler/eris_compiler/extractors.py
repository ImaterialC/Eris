from __future__ import annotations

import json
import logging
import sqlite3
import urllib.request
from pathlib import Path
from typing import Any, Optional

from eris_compiler.guards import COLLATION_TEXT_IDS, contains_japanese


logger = logging.getLogger(__name__)

PACKAGED_MASTER_QUERIES_PATH = Path(__file__).resolve().parent.parent / "data" / "master_queries.json"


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


def fetch_master_db(url: str, dest: Path, timeout: int = 30) -> Path:
    dest.parent.mkdir(parents=True, exist_ok=True)
    tmp = dest.with_suffix(dest.suffix + ".tmp")
    req = urllib.request.Request(url, headers={"User-Agent": "eris-compiler/0.1"})
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        data = resp.read()
    tmp.write_bytes(data)
    tmp.replace(dest)
    logger.info("Downloaded master_jp.db (%d bytes) -> %s", len(data), dest)
    return dest


def extract_master_db(
    db_path: Path,
    queries: dict[str, Any],
    out_json: Optional[Path] = None,
) -> dict[str, dict[str, dict[str, str]]]:
    conn = sqlite3.connect(str(db_path))
    try:
        cur = conn.cursor()
        master_dump: dict[str, dict[str, dict[str, str]]] = {}
        for tbl_name, info in queries.items():
            query = info.get("query") if isinstance(info, dict) else None
            is_comp = bool(info.get("is_composite", False)) if isinstance(info, dict) else False
            if not query:
                continue
            try:
                cur.execute(query)
                rows = cur.fetchall()
            except sqlite3.Error as exc:
                logger.debug("Skipping master table %s: %s", tbl_name, exc)
                continue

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
