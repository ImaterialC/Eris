from __future__ import annotations

import sqlite3
from pathlib import Path

import pytest

from eris_compiler.extractors import (
    GIT_LFS_POINTER_PREFIX,
    extract_master_db,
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
