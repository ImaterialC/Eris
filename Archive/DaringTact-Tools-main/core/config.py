import os
from pathlib import Path
try:
    import UnityPy
    # Ensure UnityPy uses Unity 6 layout to parse stripped Priconne bundle headers
    UnityPy.config.FALLBACK_UNITY_VERSION = '6000.0.0f1'
except ImportError:
    UnityPy = None

class ToolConfig:
    def __init__(self, output_dir: str = None, cache_dir: str = None):
        user_profile = os.environ.get('USERPROFILE', os.path.expanduser('~'))
        
        # 1. Detect Priconne local cache directory
        default_cache = Path(user_profile) / 'AppData' / 'LocalLow' / 'Cygames' / 'PrincessConnectReDive'
        self.cache_dir = Path(cache_dir) if cache_dir else default_cache
        self.bundles_dir = self.cache_dir / 'a'
        self.manifest_dir = self.cache_dir / 'manifest'
        
        # 2. Detect Priconne installation folder
        candidate_games = [
            Path(user_profile) / 'priconner',
            Path(r'C:\Program Files (x86)\DMMGamePlayer\games\priconner'),
            Path(r'D:\DMMGamePlayer\games\priconner'),
            Path(r'C:\Games\PrincessConnectReDive'),
        ]
        self.game_dir = None
        for cand in candidate_games:
            if cand.exists() and (cand / 'PrincessConnectReDive.exe').exists():
                self.game_dir = cand
                break
                
        # 3. Determine default output directory
        if output_dir:
            self.output_dir = Path(output_dir)
        elif self.game_dir:
            self.output_dir = self.game_dir / 'DaringTact' / 'Dumps'
        else:
            self.output_dir = Path(__file__).resolve().parent.parent / 'Dumps'

    def is_cache_valid(self) -> bool:
        return self.cache_dir.exists() and self.bundles_dir.exists()

    def get_stories_output_dir(self) -> Path:
        return self.output_dir / 'dumped_stories'

    def get_textures_output_dir(self) -> Path:
        return self.output_dir / 'dumped_textures'
