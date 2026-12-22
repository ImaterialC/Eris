import json
import logging
import sqlite3
import urllib.request
from pathlib import Path
from typing import Optional, Tuple, Dict, Any

logger = logging.getLogger(__name__)

MASTER_DB_URL = "https://github.com/Expugn/priconne-database/raw/master/master_jp.db"

def contains_japanese(text: str) -> bool:
    for ch in text:
        cp = ord(ch)
        if (0x3040 <= cp <= 0x309F) or (0x30A0 <= cp <= 0x30FF) or (0x4E00 <= cp <= 0x9FFF) or (0x3000 <= cp <= 0x303F):
            return True
    return False

class MasterExtractor:
    def __init__(self, output_dir: Path, db_path: Optional[Path] = None):
        self.output_dir = output_dir
        self.db_path = db_path
        self.queries_file = Path(__file__).resolve().parent.parent / "core" / "master_queries.json"

    def ensure_database(self) -> Optional[Path]:
        if self.db_path and self.db_path.exists():
            return self.db_path

        # Check default local directory
        local_cand = Path(__file__).resolve().parent.parent / "master_jp.db"
        if local_cand.exists():
            self.db_path = local_cand
            return self.db_path

        # If not present, download it
        logger.info(f"master_jp.db not found locally. Downloading from {MASTER_DB_URL}...")
        try:
            def reporthook(blocknum, blocksize, totalsize):
                readsofar = blocknum * blocksize
                if totalsize > 0:
                    percent = readsofar * 100 / totalsize
                    s = f"\rDownloading master_jp.db: {readsofar / (1024*1024):.1f} MB / {totalsize / (1024*1024):.1f} MB ({percent:.1f}%)"
                    print(s, end="", flush=True)

            urllib.request.urlretrieve(MASTER_DB_URL, str(local_cand), reporthook)
            print()
            logger.info("master_jp.db download complete.")
            self.db_path = local_cand
            return self.db_path
        except Exception as e:
            logger.exception(f"Failed to download master_jp.db: {e}")
            return None

    def extract(self) -> Tuple[bool, int, int]:
        db_file = self.ensure_database()
        if not db_file or not db_file.exists():
            logger.error("Master DB file could not be resolved.")
            return False, 0, 0

        if not self.queries_file.exists():
            logger.error(f"master_queries.json not found at {self.queries_file}")
            return False, 0, 0

        try:
            with open(self.queries_file, "r", encoding="utf-8") as f:
                queries_map = json.load(f)
        except Exception as e:
            logger.exception(f"Failed to load master_queries.json: {e}")
            return False, 0, 0

        logger.info(f"Opening Master DB: {db_file}")
        try:
            conn = sqlite3.connect(str(db_file))
            cur = conn.cursor()

            master_dump: Dict[str, Dict[str, Dict[str, str]]] = {}
            total_cells = 0

            for tbl_name, info in queries_map.items():
                query = info.get("query")
                is_comp = info.get("is_composite", False)
                if not query:
                    continue

                try:
                    cur.execute(query)
                    rows = cur.fetchall()
                except Exception as e:
                    logger.debug(f"Query failed for table {tbl_name}: {e}")
                    continue

                tbl_data: Dict[str, Dict[str, str]] = {}
                for r in rows:
                    col0 = r[0]
                    if col0 is None:
                        continue
                    if isinstance(col0, int) and col0 <= 0:
                        continue

                    row_key = f"{col0}_{r[1]}" if is_comp else str(col0)
                    row_cells: Dict[str, str] = {}

                    for idx, val in enumerate(r):
                        if tbl_name == "unit_data" and idx == 2:
                            continue
                        if isinstance(val, str) and contains_japanese(val):
                            row_cells[str(idx)] = val
                            total_cells += 1

                    if row_cells:
                        tbl_data[row_key] = row_cells

                if tbl_data:
                    master_dump[tbl_name] = tbl_data

            conn.close()

            out_file = self.output_dir / "dumped_master.json"
            self.output_dir.mkdir(parents=True, exist_ok=True)
            with open(out_file, "w", encoding="utf-8") as f:
                json.dump(master_dump, f, ensure_ascii=False, indent=2)

            logger.info(f"Successfully dumped {len(master_dump)} tables ({total_cells} cells) to {out_file}")
            return True, len(master_dump), total_cells

        except Exception as e:
            logger.exception(f"Failed extracting Master DB: {e}")
            return False, 0, 0
