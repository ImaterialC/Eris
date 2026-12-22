import os
import json
from pathlib import Path
from typing import Dict, Any, List
import UnityPy

class TextureExtractor:
    def __init__(self, output_dir: Path):
        self.output_dir = output_dir
        self.atlas_dir = output_dir / 'Atlas'
        self.texture2d_dir = output_dir / 'Texture2D'

    def extract_atlas(self, bundle_path: Path, atlas_name: str) -> bool:
        try:
            env = UnityPy.load(str(bundle_path))
            target_tex = None
            sprites_data: List[Dict[str, Any]] = []

            for obj in env.objects:
                if obj.type.name == 'Texture2D':
                    target_tex = obj.read()
                elif obj.type.name == 'MonoBehaviour':
                    mb = obj.read()
                    if hasattr(mb, 'mSprites'):
                        for sp in mb.mSprites:
                            sprites_data.append({
                                "name": getattr(sp, 'name', ''),
                                "x": int(getattr(sp, 'x', 0)),
                                "y": int(getattr(sp, 'y', 0)),
                                "width": int(getattr(sp, 'width', 0)),
                                "height": int(getattr(sp, 'height', 0)),
                                "border": [
                                    int(getattr(sp, 'borderLeft', 0)),
                                    int(getattr(sp, 'borderBottom', 0)),
                                    int(getattr(sp, 'borderRight', 0)),
                                    int(getattr(sp, 'borderTop', 0)),
                                ],
                                "padding": [
                                    int(getattr(sp, 'paddingLeft', 0)),
                                    int(getattr(sp, 'paddingBottom', 0)),
                                    int(getattr(sp, 'paddingRight', 0)),
                                    int(getattr(sp, 'paddingTop', 0)),
                                ]
                            })

            if not target_tex:
                return False

            self.atlas_dir.mkdir(parents=True, exist_ok=True)
            out_name = target_tex.name if target_tex.name else atlas_name
            png_path = self.atlas_dir / f"{out_name}.png"
            json_path = self.atlas_dir / f"{out_name}.json"

            # Save PNG image
            img = target_tex.image
            img.save(str(png_path), format='PNG')

            # Save sprite manifest
            manifest = {
                "atlas_name": out_name,
                "sprites": sprites_data
            }
            with open(json_path, 'w', encoding='utf-8') as f:
                json.dump(manifest, f, ensure_ascii=False, indent=2)

            return True
        except Exception:
            return False

    def extract_texture2d(self, bundle_path: Path, category: str) -> bool:
        try:
            env = UnityPy.load(str(bundle_path))
            extracted_any = False

            cat_dir = self.texture2d_dir / category
            cat_dir.mkdir(parents=True, exist_ok=True)

            for obj in env.objects:
                if obj.type.name == 'Texture2D':
                    tex = obj.read()
                    if not tex.name:
                        continue
                    png_path = cat_dir / f"{tex.name}.png"
                    img = tex.image
                    img.save(str(png_path), format='PNG')
                    extracted_any = True

            return extracted_any
        except Exception:
            return False
