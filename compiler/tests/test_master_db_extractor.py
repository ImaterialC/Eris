from __future__ import annotations

import json
import sqlite3
from contextlib import closing
from pathlib import Path

import pytest

from eris_compiler.cli import main
from eris_compiler.contract_fixture import _rotated_anchors
from eris_compiler.extractors import (
    GIT_LFS_POINTER_PREFIX,
    extract_master_db,
    extract_master_details,
    fetch_master_db,
    is_sqlite_file,
    load_master_queries,
    resolve_github_lfs_media_url,
)


def test_resolve_github_lfs_media_url() -> None:
    assert (
        resolve_github_lfs_media_url("https://github.com/Expugn/priconne-database/raw/master/master_jp.db")
        == "https://media.githubusercontent.com/media/Expugn/priconne-database/master/master_jp.db"
    )
    assert (
        resolve_github_lfs_media_url("https://raw.githubusercontent.com/Expugn/priconne-database/master/master_jp.db")
        == "https://media.githubusercontent.com/media/Expugn/priconne-database/master/master_jp.db"
    )
    assert resolve_github_lfs_media_url("https://example.org/master_jp.db") is None


def test_extract_master_db_rejects_lfs_pointer_and_supports_plain_tables(tmp_path: Path) -> None:
    queries, _ = load_master_queries()

    lfs_ptr = tmp_path / "lfs_pointer.db"
    lfs_ptr.write_bytes(
        GIT_LFS_POINTER_PREFIX
        + b"\noid sha256:0000000000000000000000000000000000000000000000000000000000000000\nsize 105508864\n"
    )
    assert not is_sqlite_file(lfs_ptr)
    with pytest.raises(ValueError, match="not a valid SQLite 3 database"):
        extract_master_db(lfs_ptr, queries)

    plain_db = tmp_path / "plain_master_jp.db"
    conn = sqlite3.connect(str(plain_db))
    try:
        conn.execute("CREATE TABLE unit_data (unit_id INTEGER, unit_name TEXT, kana TEXT)")
        conn.execute("INSERT INTO unit_data VALUES (100101, 'ヒヨリ', 'ひより')")
        conn.commit()
    finally:
        conn.close()

    assert is_sqlite_file(plain_db)
    dump = extract_master_db(plain_db, queries)
    assert "unit_data" in dump
    assert dump["unit_data"]["100101"]["1"] == "ヒヨリ"
    assert "2" not in dump["unit_data"]["100101"]


def test_fetch_master_db_rewrites_lfs_pointer_to_media_url(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    sqlite_sample = tmp_path / "sample.db"
    conn = sqlite3.connect(str(sqlite_sample))
    conn.execute("CREATE TABLE unit_data (unit_id INTEGER, unit_name TEXT)")
    conn.commit()
    conn.close()
    valid_bytes = sqlite_sample.read_bytes()

    seen_urls: list[str] = []

    def fake_download(url: str, timeout: int) -> bytes:
        seen_urls.append(url)
        if "github.com/" in url:
            return GIT_LFS_POINTER_PREFIX + b"\noid sha256:deadbeef\nsize 123\n"
        return valid_bytes

    monkeypatch.setattr("eris_compiler.extractors._download_bytes", fake_download)
    out = fetch_master_db(
        "https://github.com/Expugn/priconne-database/raw/master/master_jp.db",
        tmp_path / "downloaded.db",
    )
    assert is_sqlite_file(out)
    assert seen_urls == [
        "https://github.com/Expugn/priconne-database/raw/master/master_jp.db",
        "https://media.githubusercontent.com/media/Expugn/priconne-database/master/master_jp.db",
    ]


def test_evolved_sibling_keeps_logical_slots_and_suppresses_conflicts(tmp_path: Path) -> None:
    db = tmp_path / "target.db"
    anchors = _rotated_anchors(db)
    first, second = "v1_" + "a" * 64, "v2_" + "b" * 64
    with closing(sqlite3.connect(db)) as conn, conn:
        conn.execute(f"ALTER TABLE {second} ADD COLUMN added INTEGER")
        conn.execute(f"DELETE FROM {second} WHERE a=7")
        conn.execute(f"UPDATE {second} SET label='ヒヨリ' WHERE a=8")
        conn.execute(f"INSERT INTO {second}(a,b,label) VALUES (99,9,'ヒヨリ')")

    result = extract_master_details(db, {}, anchors)
    assert result.diagnostics["control_pairs"] == ["fixture_control_a", "fixture_control_b"]
    assert result.diagnostics["aliases"]["fixture_pair"] == [first, second]
    rows = result.dumped_master["fixture_pair"]
    assert rows["7_9"] == {"2": "ペコリーヌ"}
    assert rows["99_9"] == {"2": "ヒヨリ"}
    assert "8_9" not in rows
    assert result.diagnostics["suppressed"] == {"fixture_pair": 1}


def test_single_generation_withholds_identical_decoy(tmp_path: Path) -> None:
    db = tmp_path / "target.db"
    anchors = _rotated_anchors(db)
    real, decoy = "v1_" + "a" * 64, "t_" + "f" * 64
    with closing(sqlite3.connect(db)) as conn, conn:
        for digit in "bdf":
            conn.execute(f"DROP TABLE v2_{digit * 64}")
    single = extract_master_details(db, {}, anchors)
    assert set(single.resolved_hashes) == {"v1_" + digit * 64 for digit in "ace"}
    with closing(sqlite3.connect(db)) as conn, conn:
        conn.execute(f"CREATE TABLE {decoy}(a INTEGER,b INTEGER,label TEXT,unused INTEGER,PRIMARY KEY(a,b))")
        conn.execute(f"INSERT INTO {decoy} SELECT * FROM {real}")
    result = extract_master_details(db, {}, anchors)
    assert result.diagnostics["disputed"] == {"fixture_pair": sorted([real, decoy])}
    assert set(result.resolved_hashes) == set(single.resolved_hashes) - {real}
    assert "fixture_pair" not in result.dumped_master


def test_refresh_and_resolve_non_pk_key_then_withhold_tied_owners(tmp_path: Path) -> None:
    db, queries, anchors = (tmp_path / name for name in ("seed.db", "queries.json", "anchors.json"))
    old, other, rotated = "v1_" + "1" * 64, "v1_" + "2" * 64, "t_" + "3" * 64
    with closing(sqlite3.connect(db)) as conn, conn:
        for table in (old, other):
            conn.execute(f"CREATE TABLE {table}(id INTEGER PRIMARY KEY, client INTEGER, label TEXT)")
            conn.execute(f"INSERT INTO {table} VALUES (1,42,'ヒヨリ'), (2,0,'ヒヨリ')")
    definitions = {"example": {"hash": old, "query": f"SELECT client,label FROM {old}"}}
    queries.write_text(json.dumps(definitions), encoding="utf8")
    refresh = ["refresh-master-anchors", "--db", str(db), "--out", str(anchors),
               "--extra-master-queries", str(queries)]
    assert main(refresh) == 0
    original = anchors.read_bytes()
    assert main(refresh) == 0 and anchors.read_bytes() == original

    target = tmp_path / "target.db"
    with closing(sqlite3.connect(target)) as conn, conn:
        conn.execute(f"CREATE TABLE {rotated}(label TEXT, id INTEGER PRIMARY KEY, client INTEGER)")
        conn.execute(f"INSERT INTO {rotated} VALUES ('ヒヨリ',1,42), ('ヒヨリ',2,0)")
    result = extract_master_details(target, {}, anchors)
    assert result.resolved_hashes == {rotated: {"table_name": "example", "is_composite_pk": False}}
    assert result.dumped_master == {"example": {"42": {"1": "ヒヨリ"}}}
    assert result.diagnostics["rejected_keys"] == {"example": 1}

    definitions["twin"] = {"hash": other, "query": f"SELECT client,label FROM {other}"}
    queries.write_text(json.dumps(definitions), encoding="utf8")
    assert main(refresh) == 0
    tied = extract_master_details(target, {}, anchors)
    assert not tied.resolved_hashes and not tied.dumped_master
    assert set(tied.diagnostics["ambiguous"][rotated]) == {"example", "twin"}
