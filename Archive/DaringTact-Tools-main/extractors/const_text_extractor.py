import json
import logging
from pathlib import Path
from typing import Optional, Tuple
import UnityPy

logger = logging.getLogger(__name__)

# Japanese kana collation keys used by character sort index in game
COLLATION_TEXT_IDS = {
    1264528800,  # CHARACTER_KANA_A
    1396196809,  # CHARACTER_KANA_N
    1494424835,  # CHARACTER_KANA_SO
    1422318528,  # CHARACTER_KANA_TA
    1626577707,  # CHARACTER_KANA_HO
    1857597950,  # CHARACTER_KANA_MA
}

CONST_TEXT_HASH = "31f5725e1b0c5502de995fadff966b9ef3e5ffc0"

def contains_japanese(text: str) -> bool:
    for ch in text:
        cp = ord(ch)
        if (0x3040 <= cp <= 0x309F) or (0x30A0 <= cp <= 0x30FF) or (0x4E00 <= cp <= 0x9FFF) or (0x3000 <= cp <= 0x303F):
            return True
    return False

class ConstTextExtractor:
    def __init__(self, output_dir: Path):
        self.output_dir = output_dir

    def extract(self, bundle_path: Optional[Path] = None, cache_dir: Optional[Path] = None) -> Tuple[bool, int]:
        target_path = None
        if bundle_path and bundle_path.exists():
            target_path = bundle_path
        elif cache_dir:
            cand = cache_dir / "a" / CONST_TEXT_HASH
            if cand.exists():
                target_path = cand

        if not target_path or not target_path.exists():
            logger.error(f"consttext bundle not found (looked for hash {CONST_TEXT_HASH})")
            return False, 0

        try:
            UnityPy.config.FALLBACK_UNITY_VERSION = '6000.0.0f1'
            env = UnityPy.load(str(target_path))

            data_array = None
            for obj in env.objects:
                if obj.type.name == 'MonoBehaviour':
                    try:
                        mb = obj.read()
                        if hasattr(mb, 'dataArray') and len(mb.dataArray) > 0:
                            data_array = mb.dataArray
                            break
                    except Exception:
                        pass

            if data_array is None:
                logger.error("Could not find ConstText dataArray in MonoBehaviour.")
                return False, 0

            dump_dict = {}
            for rec in data_array:
                text_id = getattr(rec, 'TextId', None)
                text_str = getattr(rec, 'TextString', None)
                if text_id is None or text_str is None:
                    continue
                if text_id in COLLATION_TEXT_IDS:
                    continue
                if not text_str or not contains_japanese(text_str):
                    continue
                dump_dict[str(text_id)] = text_str

            out_file = self.output_dir / "dumped_const_text.json"
            self.output_dir.mkdir(parents=True, exist_ok=True)
            with open(out_file, "w", encoding="utf-8") as f:
                json.dump(dump_dict, f, ensure_ascii=False, indent=2)

            logger.info(f"Successfully dumped {len(dump_dict)} const_text entries to {out_file}")
            return True, len(dump_dict)

        except Exception as e:
            logger.exception(f"Failed to extract const_text: {e}")
            return False, 0
