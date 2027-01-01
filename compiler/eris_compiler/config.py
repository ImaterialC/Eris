from __future__ import annotations

import json
import subprocess
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Optional


DEFAULT_MASTER_DB_URL = "https://media.githubusercontent.com/media/Expugn/priconne-database/master/master_jp.db"
DEFAULT_TRUTH_VERSION_URL = "https://redive.estertion.win/last_version_jp.json"
CONST_TEXT_BUNDLE_HASH = "31f5725e1b0c5502de995fadff966b9ef3e5ffc0"


@dataclass
class PackProfile:
    id: str
    name: str
    language: str
    language_name: str = ""
    author: str = "Unknown"
    license: str = "MIT"
    credits: list[str] = field(default_factory=list)
    upstream_repo: str = ""
    translation_subpath: str = "src/BepInEx/Translation/en"
    min_runtime_version: str = "0.1.0"
    target_game_package: str = "jp.co.cygames.princessconnectredive"
    target_unity_major: int = 6000
    default_font: str = ""
    story_fallback_mode: str = "uncovered"
    texture_collision_policy: str = "skip-ambiguous"
    exclude_texture_dirs: list[str] = field(default_factory=lambda: ["ForAMD"])
    exclude_texture_substrings: list[str] = field(default_factory=lambda: ["bg_tex_01_chara3"])
    exclude_text_dirs: list[str] = field(default_factory=lambda: ["OLD_MasterDB"])
    texture_test_mode: bool = False
    test_include_atlas_stems: list[str] = field(default_factory=list)
    test_include_texture_dirs: list[str] = field(default_factory=list)
    require_credits: bool = True

    @classmethod
    def from_json_file(cls, path: Path) -> "PackProfile":
        data: dict[str, Any] = json.loads(path.read_text(encoding="utf-8"))
        tg = data.get("target_game") or {}
        return cls(
            id=str(data["id"]),
            name=str(data["name"]),
            language=str(data["language"]),
            language_name=str(data.get("language_name", "")),
            author=str(data.get("author", "Unknown")),
            license=str(data.get("license", "MIT")),
            credits=[str(c) for c in data.get("credits", []) if str(c).strip()],
            upstream_repo=str(data.get("upstream_repo", "")),
            translation_subpath=str(data.get("translation_subpath", "src/BepInEx/Translation/en")),
            min_runtime_version=str(data.get("min_runtime_version", "0.1.0")),
            target_game_package=str(tg.get("package", "jp.co.cygames.princessconnectredive")),
            target_unity_major=int(tg.get("unity_major", 6000)),
            default_font=str(data.get("default_font", "")),
            story_fallback_mode=str(data.get("story_fallback_mode", "uncovered")),
            texture_collision_policy=str(data.get("texture_collision_policy", "skip-ambiguous")),
            exclude_texture_dirs=[str(x) for x in data.get("exclude_texture_dirs", ["ForAMD"])],
            exclude_texture_substrings=[str(x) for x in data.get("exclude_texture_substrings", ["bg_tex_01_chara3"])],
            exclude_text_dirs=[str(x) for x in data.get("exclude_text_dirs", ["OLD_MasterDB"])],
            texture_test_mode=bool(data.get("texture_test_mode", False)),
            test_include_atlas_stems=[str(x) for x in data.get("test_include_atlas_stems", []) if str(x).strip()],
            test_include_texture_dirs=[str(x) for x in data.get("test_include_texture_dirs", []) if str(x).strip()],
            require_credits=bool(data.get("require_credits", True)),
        )


@dataclass
class BuildOptions:
    retl_dir: Path
    out_dir: Path
    profile: PackProfile
    dumps_dir: Optional[Path] = None
    master_db_path: Optional[Path] = None
    fetch_master_db: bool = False
    master_db_url: str = DEFAULT_MASTER_DB_URL
    const_text_bundle: Optional[Path] = None
    fetch_const_text: bool = False
    truth_version: Optional[str] = None
    truth_version_url: Optional[str] = DEFAULT_TRUTH_VERSION_URL
    extra_master_anchors: Optional[Path] = None
    extra_master_queries: Optional[Path] = None
    story_fallback_mode: Optional[str] = None
    texture_collision_policy: Optional[str] = None
    include_alpha_dir: bool = False
    passthrough_story_bundles: bool = False
    story_timelines_format: str = "loose"
    emit_textures_zip: bool = False
    skip_textures: bool = False
    texture_catalog: Optional[Path] = None
    cdn_dir: Optional[Path] = None
    fetch_cdn_texture_scopes: bool = False
    full_textures: bool = False
    version_override: Optional[str] = None
    cache_dir: Optional[Path] = None
    emit_unpacked: Optional[Path] = None
    compiler_sha: Optional[str] = None
    stamp_archives: bool = False
    donor_fonts_dir: Optional[Path] = None
    fetch_font_donors: bool = False
    jp_donor: Optional[Path] = None

    @property
    def effective_story_fallback_mode(self) -> str:
        mode = self.story_fallback_mode or self.profile.story_fallback_mode
        if mode not in ("uncovered", "compact", "full"):
            raise ValueError(f"Unsupported story_fallback_mode: {mode}")
        return mode

    @property
    def effective_texture_collision_policy(self) -> str:
        policy = self.texture_collision_policy or self.profile.texture_collision_policy
        if policy not in ("skip-ambiguous", "latest"):
            raise ValueError(f"Unsupported texture_collision_policy: {policy}")
        return policy

    @property
    def effective_texture_test_mode(self) -> bool:
        return bool(self.profile.texture_test_mode and not self.full_textures)

    @property
    def effective_include_atlas_stems(self) -> list[str]:
        if not self.effective_texture_test_mode:
            return []
        return list(self.profile.test_include_atlas_stems)

    @property
    def effective_include_texture_dirs(self) -> list[str]:
        if not self.effective_texture_test_mode:
            return []
        return list(self.profile.test_include_texture_dirs)


def resolve_translation_root(retl_dir: Path, subpath: str) -> Path:
    candidates = [
        retl_dir / subpath,
        retl_dir / "BepInEx" / "Translation" / "en",
        retl_dir,
    ]
    for cand in candidates:
        if (cand / "Text").is_dir():
            return cand.resolve()
    raise FileNotFoundError(
        f"Could not locate a translation directory containing 'Text/' inside '{retl_dir}'"
    )


def detect_git_commit(repo_dir: Path) -> str:
    if not (repo_dir / ".git").exists():
        return "unknown"
    try:
        res = subprocess.run(
            ["git", "-C", str(repo_dir), "rev-parse", "HEAD"],
            capture_output=True,
            text=True,
            check=False,
            timeout=10,
        )
        if res.returncode == 0 and res.stdout.strip():
            return res.stdout.strip()
    except (OSError, subprocess.SubprocessError):
        pass
    return "unknown"
