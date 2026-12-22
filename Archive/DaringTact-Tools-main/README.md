# DaringTact-Tools

A standalone, high-performance batch asset, text, and database dumper for **Princess Connect! Re:Dive JP**, tailored specifically for the **DaringTact** localization framework.

---

## ⚡ Features

* **Master Database Dumper (`dumped_master.json`)**:
  * Extracts translatable text across all 1,000 game tables (character profiles, unit/enemy info, skills, equipment, quest dialogue, story descriptions, etc.).
  * De-obfuscates the game's hashed tables (`v1_<hash>`) using precompiled column order queries.
  * Automatically skips character-sorting kana collation keys (e.g. `unit_data` column 2) and non-Japanese strings.
  * Formats output as a 3-level dictionary `{ "<table_name>": { "<row_key>": { "<col_idx>": "text" } } }` matching DaringTact 1:1.
  * Automatically downloads the latest `master_jp.db` if not found locally.
* **ConstText Database Dumper (`dumped_const_text.json`)**:
  * Decodes the game's `consttext_consttext.unity3d` bundle directly from the local cache.
  * Extracts all 9,200+ Japanese constant strings and UI labels using Unity 6 asset layouts.
  * Filters out Japanese kana collation keys (`CHARACTER_KANA_A`, `N`, `SO`, `TA`, `HO`, `MA`) and non-Japanese strings.
  * Formats output as `{ "<text_id>": "<japanese_text>" }` matching DaringTact 1:1.
* **Bulk Story Extractor (`dumped_stories/`)**:
  * Unpacks and decodes binary story bytecode (`PRINT`, `CHOICE`, `TOUCH`, `TITLE`) from downloaded story asset bundles without needing to run the game.
  * Matches DaringTact's story timeline schema (`title`/`story_id`, `text_block_list`, `name`, `text`, `choice_data_list`).
  * Automatically organizes files into the internal game hierarchy: `<Group>/<Chapter>/storytimeline_<id>.json` (e.g., `70/7003/storytimeline_7003000.json`).
* **Bulk UIAtlas Extractor (`dumped_textures/Atlas/`)**:
  * Unpacks NGUI `UIAtlas` sprite sheets into high-resolution PNG images.
  * Generates companion `<AtlasName>.json` sprite manifests with pixel-accurate coordinates, 9-slice borders, and padding.
* **Bulk Texture2D Extractor (`dumped_textures/Texture2D/`)**:
  * Unpacks standalone game textures and categorizes them automatically into `banner/`, `comic/`, `logo/`, `icon/`, `still/`, and `misc/`.
* **Movie Subtitle Extractor (`translations/movies/`)**:
  * Unpacks and parses pre-translated subtitle cues from `RedirectedResources/storydata_movie_*.unity3d` asset bundles into DaringTact native movie subtitle manifests (`translations/movies/movie_<id>.json`).
  * Extracts millisecond-accurate timing cues (`startTime`, `endTime`, `text`), speaker names, and rich-text markup.
  * Translates and validates 125 cutscene movie subtitle files (1,831 cues) for direct in-game overlay playback.
* **Offline `PriconneRe-TL` Translation Matching Engine (`translators/retl_matcher.py`)**:
  * Matches DaringTact's native JP dumps (`dumped_master.json`, `dumped_const_text.json`, `dumped_stories/`, `dumped_ui_paths.json`) against `ImaterialC/PriconneRe-TL` dictionaries and offline `r:` / `sr:` regex/splitter rules.
  * Extracts pre-translated `RedirectedResources/storydata_*.unity3d` story bundles directly into native `translations/stories/<Group>/<Chapter>/storytimeline_<id>.json`.
  * **Strict Format Placeholder & Sanitization Guards (Issues A, B, C Resolved)**:
    * **Issue A (Format Parity & Swapped Progress Strings)**: Enforces exact placeholder parity (`{0:F2}%`, `{0}`, `{1}`, `%d`, `%s`) between Japanese source and English translation. Resolves swapped `"Starting Game {0:F2}%"` and `"Downloading {0:F2}%"` strings so in-game percentages render without corrupting the progress bar.
    * **Issue B (Dynamic UI Path Filtering)**: Strips dynamic progress widget paths (`ProgressBarTitle`, `LabelPRogressPercent`) and dynamic percent templates from `ui_paths.json`, eliminating duplicate overlapping `{0:F2}%` labels.
    * **Issue C (Regex Backreference & Whitespace Defense)**: Automatically filters out unexpanded regex backreferences (`$1`..`$9`) and ignores untranslated `Key=\n` template lines, preventing blank `" "` strings from wiping out buttons or labels.
  * **Safe Text Layout Settings**: Emits `"global": {"overflow": ""}` in `text_settings.json` so native NGUI widget modes (`ResizeFreely`, `ResizeHeight`) are preserved at 1.0 font scale without collapsing into 1px text.
  * **Secondary Story Fallbacks**: Automatically pairs dumped Japanese story text to populate `orig_name` and `orig_text` in story timelines for robust runtime matching.
  * Outputs 100% pure native DaringTact translation files (`master.json`, `const_text.json`, `stories/`, `movies/`, `ui_paths.json`, `text_settings.json`, `version.json`) with zero runtime regex or converter overhead on the user's phone.
* **Zero Engine Dependencies & Auto-Detection**:
  * Automatically detects your local game cache at `%USERPROFILE%\AppData\LocalLow\Cygames\PrincessConnectReDive\`.
  * Automatically targets your active game installation's `DaringTact/Dumps/` and `DaringTact/translations/` directories.

---

## 🚀 Quick Start

### 1. Requirements
Ensure Python 3.10+ is installed on your system. Install dependencies:
```bash
pip install -r requirements.txt
```

### 2. Interactive Menu
Double-click **`run_tools.bat`** (or run `python main.py` in your terminal):

```text
========================================================================
       DaringTact-Tools: Priconne Asset Dumper & Translation Engine     
========================================================================
 Cache Directory:        C:\Users\...\AppData\LocalLow\Cygames\PrincessConnectReDive
 Dumps Directory:        C:\...\priconner\DaringTact\Dumps
 Translations Directory: C:\...\priconner\DaringTact\translations
------------------------------------------------------------------------
 [1] Bulk Dump All Stories            (dumped_stories/<Group>/<Chapter>/)
 [2] Bulk Dump All UIAtlases          (dumped_textures/Atlas/)
 [3] Bulk Dump Standalone Textures    (dumped_textures/Texture2D/)
 [4] Bulk Dump Master Database        (dumped_master.json)
 [5] Bulk Dump ConstText Database     (dumped_const_text.json)
 [6] Bulk Dump EVERYTHING             (Stories, Atlases, Textures, Master, ConstText)
 [7] Build Native Translations        (Match Dumps with PriconneRe-TL -> translations/)
 [8] Full Pipeline: Dump + Build      (Extract JP Dumps + Build Native Translations)
 [P] Push to DaringTact-tl Repo       (Push Translations & Textures to GitHub)
 [9] Change Output Directory
 [0] Exit
========================================================================
```

---

## 💻 CLI & Headless CI/CD Usage

You can run extraction and translation-matching tasks non-interactively from the command line:

```bash
# Headless CI pipeline: Extract Master DB + Match against PriconneRe-TL -> translations/
python main.py --headless --extract-master --build-translations \
  --dumps-dir ./Dumps --translations-out ./translations

# Build native translations using an existing local PriconneRe-TL checkout
python main.py --build-translations --retl-dir /path/to/PriconneRe-TL

# Standalone execution of the ReTL Matcher engine with optional device/mod sync
python translators/retl_matcher.py --dumps-dir ./Dumps --translations-out ./translations --sync-dest /path/to/DaringTact/translations

# Bulk dump Master database (dumped_master.json)
python main.py --master

# Bulk dump ConstText database (dumped_const_text.json)
python main.py --const-text

# Bulk dump all downloaded story timelines
python main.py --stories

# Bulk dump all UIAtlases (PNG & JSON UV manifests)
python main.py --atlases

# Bulk dump standalone textures categorized by type
python main.py --textures

# Bulk dump EVERYTHING (Stories, Atlases, Textures, Master DB, ConstText)
python main.py --all
```

### CLI Flag Reference

| Flag | Description |
| :--- | :--- |
| `--headless` | Run non-interactively in headless CLI/CI mode. |
| `--master`, `--extract-master` | Dump all translatable Master DB tables to `dumped_master.json`. |
| `--const-text`, `--extract-const-text` | Dump all constant strings and labels to `dumped_const_text.json`. |
| `--stories`, `--extract-stories` | Dump dialogue timelines to `dumped_stories/<Group>/<Chapter>/`. |
| `--atlases` | Dump UIAtlases (PNG & JSON UVs) to `dumped_textures/Atlas/`. |
| `--textures` | Dump standalone Texture2D files to `dumped_textures/Texture2D/<Category>/`. |
| `--all` | Run all dump extractors at once. |
| `--build-translations` | Match JP dumps against `ImaterialC/PriconneRe-TL` and emit native `translations/`. |
| `--output-dir`, `--dumps-dir <path>` | Override target JP dump folder (defaults to `<GameDir>/DaringTact/Dumps`). |
| `--translations-out <path>` | Override target native translations folder (defaults to `<DumpsDir>/../translations`). |
| `--retl-dir <path>` | Path to local `PriconneRe-TL` checkout (auto-cloned/pulled into `.cache/PriconneRe-TL` if omitted). |
| `--cache-dir <path>` | Override game cache folder (defaults to `%USERPROFILE%\AppData\LocalLow\Cygames\PrincessConnectReDive`). |
| `--db-path <path>` | Specify a custom path for `master_jp.db` (auto-downloaded if omitted). |
| `--sync-dest <path>` | Target directory to synchronize native translations into (defaults to `DaringTact/assets/translations`). |
| `--no-sync` | Skip auto-syncing translations to target directory. |
| `--push-tl-repo`, `--push` | Push clean translation assets and textures to DaringTact-tl GitHub repository. |
| `--reports-dir <path>` | Target directory for missing translation reports (default: `reports/`). |
| `--import-missing <path>` | Path to translated `missing_translations.json` file to validate and merge. |
| `--limit <n>` | Limit number of bundles processed (useful for testing). |

---

## 📁 Output Directory Layout

All dumped files strictly mirror the directory hierarchy and JSON schemas expected by **DaringTact**:

```text
DaringTact/
└── Dumps/
    ├── dumped_master.json
    ├── dumped_const_text.json
    ├── dumped_stories/
    │   └── <Group>/<Chapter>/
    │       └── storytimeline_<id>.json
    └── dumped_textures/
        ├── Atlas/
        │   ├── <AtlasName>.png
        │   └── <AtlasName>.json
        └── Texture2D/
            ├── banner/
            ├── comic/
            ├── logo/
            ├── icon/
            └── still/
```

---

## 📝 Schema Reference

### 1. `dumped_master.json`
Matches DaringTact's runtime `MasterTableData` snapshot structure:
```json
{
  "unit_enemy_data": {
    "200100": {
      "1": "ウキキー",
      "12": "【物理】遠距離攻撃\n大きな岩を投げて、遠くから\n攻撃してくるサルの魔物。"
    }
  },
  "skill_data": {
    "1001001": {
      "1": "スパイラルレイ",
      "6": "前方範囲内の敵すべてに魔法大ダメージを与える。"
    }
  }
}
```

### 2. `dumped_const_text.json`
Matches DaringTact's `SaveDumpedConstTextSnapshot` structure:
```json
{
  "2137886758": "スタミナ",
  "1625566884": "マナ",
  "1383954797": "ダンジョンコイン",
  "1293829476": "アリーナコイン"
}
```

### 3. `dumped_stories/.../storytimeline_<id>.json`
Matches DaringTact's story timeline dump format:
```json
{
  "title": "プロローグ",
  "text_block_list": [
    {
      "name": "？？？",
      "text": "くっ……！\n\\nまだこんな力が残ってたのか……！"
    },
    {
      "name": "ユウキ",
      "text": "……ここは……？",
      "choice_data_list": [
        "立ち上がる",
        "周囲を見回す"
      ]
    }
  ]
}
```
*(If no title command is present in the binary script, `"story_id": <id>` is provided instead).*

---

## 🔄 Translating Dumps in DaringTact

Once dumped, files can be translated and placed into DaringTact's `translations/` directory:

| Dump Location | Target Translation Location |
| :--- | :--- |
| `Dumps/dumped_master.json` | `translations/master.json` *(or split into `translations/master/<table_name>.json`)* |
| `Dumps/dumped_const_text.json` | `translations/const_text.json` |
| `Dumps/dumped_stories/<Path>` | `translations/stories/<Path>` |
| `RedirectedResources/storydata_movie_*.unity3d` | `translations/movies/movie_<id>.json` |
| `Dumps/dumped_textures/Atlas/<Path>` | `translations/textures/Atlas/<Path>` |
| `Dumps/dumped_textures/Texture2D/<Path>` | `translations/textures/Texture2D/<Path>` |

---

## 📜 License

This project is licensed under the [MIT License](LICENSE) &copy; 2026 **HachiFridge**. See `LICENSE` for the full license terms and third-party intellectual property disclaimer.

