import os
import hashlib
import sqlite3
from pathlib import Path
from typing import Dict, List, Tuple

class ManifestIndex:
    def __init__(self, cache_dir: Path):
        self.cache_dir = cache_dir
        self.bundles_dir = cache_dir / 'a'
        self.manifest_dir = cache_dir / 'manifest'
        self.manifest_db_path = cache_dir / 'manifest.db'
        
        # Maps internal path -> disk hash
        self.stories: List[Tuple[str, str, Path]] = []      # (internal_name, story_id, file_path)
        self.atlases: List[Tuple[str, str, Path]] = []      # (internal_name, atlas_name, file_path)
        self.textures: List[Tuple[str, str, Path]] = []     # (internal_name, category, file_path)
        
    @staticmethod
    def get_bundle_hash(internal_name: str) -> str:
        raw_name = internal_name[2:] if internal_name.startswith('a/') else internal_name
        return hashlib.sha1(raw_name.encode('utf-8')).hexdigest()

    def build_index(self) -> None:
        raw_names: Dict[str, str] = {} # internal_name -> disk_hash

        # 1. Parse manifest CSV files in manifest/
        if self.manifest_dir.exists():
            for entry in os.scandir(self.manifest_dir):
                if entry.is_file():
                    try:
                        with open(entry.path, 'r', encoding='utf-8', errors='ignore') as fp:
                            for line in fp:
                                line = line.strip()
                                if not line:
                                    continue
                                parts = line.split(',')
                                if parts and parts[0].startswith('a/'):
                                    int_name = parts[0]
                                    if int_name not in raw_names:
                                        raw_names[int_name] = self.get_bundle_hash(int_name)
                    except Exception:
                        pass

        # 2. Parse manifest.db fallback if available
        if self.manifest_db_path.exists():
            try:
                conn = sqlite3.connect(str(self.manifest_db_path))
                c = conn.cursor()
                for row in c.execute("SELECT k FROM t WHERE k LIKE 'a/%'"):
                    int_name = row[0]
                    if int_name not in raw_names:
                        raw_names[int_name] = self.get_bundle_hash(int_name)
                conn.close()
            except Exception:
                pass

        # 3. Filter entries that actually exist on disk in a/
        for int_name, h in raw_names.items():
            bundle_path = self.bundles_dir / h
            if not bundle_path.exists():
                continue

            base_name = int_name[2:] if int_name.startswith('a/') else int_name

            # Story data
            if base_name.startswith('storydata_') and base_name.endswith('.unity3d'):
                # Extract story id
                sub = base_name[10:-8] # strip 'storydata_' and '.unity3d'
                # Skip icon, fx, movie, btl_tl
                if sub.isdigit():
                    self.stories.append((int_name, sub, bundle_path))
                elif '_' in sub and not any(sub.startswith(p) for p in ['icon_', 'fx_', 'movie_', 'btl_tl_']):
                    self.stories.append((int_name, sub, bundle_path))

            # UIAtlas
            elif base_name.startswith('atlasngui_') and base_name.endswith('.unity3d'):
                atlas_name = base_name[10:-8]
                self.atlases.append((int_name, atlas_name, bundle_path))

            # Standalone Textures & Graphics
            elif base_name.endswith('.unity3d'):
                cat = 'misc'
                if any(x in base_name for x in ['banner', 'campaign', 'gacha']):
                    cat = 'banner'
                elif any(x in base_name for x in ['comic', '4koma']):
                    cat = 'comic'
                elif any(x in base_name for x in ['logo', 'clan_battle', 'mode']):
                    cat = 'logo'
                elif any(x in base_name for x in ['icon', 'item', 'unit', 'equip', 'plate']):
                    cat = 'icon'
                elif any(x in base_name for x in ['still', 'event_still', 'bg']):
                    cat = 'still'

                if cat != 'misc' or any(kw in base_name for kw in ['view', 'texture', 'parts', 'dialog']):
                    self.textures.append((int_name, cat, bundle_path))

        # Sort for consistent processing
        self.stories.sort(key=lambda x: x[1])
        self.atlases.sort(key=lambda x: x[1])
        self.textures.sort(key=lambda x: x[0])
