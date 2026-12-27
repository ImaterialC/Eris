# DaringTact — Translation & Modding Guide

This guide details the file hierarchy, JSON formats, asset replacement workflows, font packaging, and layout configuration options for Princess Connect! Re:Dive JP using **DaringTact**.

---

## 📁 Directory & File Hierarchy

All translation dictionaries, custom assets, fonts, logs, and configuration files reside inside the `DaringTact/` directory.

* **On Windows (DMM PC)**: Located directly inside the game folder (next to `dxgi.dll` and `PrincessConnectReDive.exe`).
* **On Android**: Located in the game's external media directory (`/sdcard/Android/media/jp.co.cygames.princessconnectredive/DaringTact/`), or managed automatically via [**HachiDroid**](https://github.com/HachiFridge/HachiDroid). See [**ANDROID_GUIDE.md**](ANDROID_GUIDE.md).

> [!TIP]
> **Subdirectory Flexibility**: For clean organization, files can reside in `DaringTact/translations/` (default structure below) or placed directly inside root `DaringTact/` (e.g. `DaringTact/master.json`, `DaringTact/const_text.json`). The mod loader checks both locations automatically.

```text
PrincessConnectReDive/
├── dxgi.dll                                # Compiled DaringTact proxy mod
└── DaringTact/                             # Mod root directory
    ├── config.json                         # Mod configuration file
    ├── daringtact.log                      # Runtime diagnostic log (standardized name)
    │
    ├── translations/                       # Active translation dictionaries & custom assets
    │   ├── version.json                    # Local OTA patch manifest tracked by OtaUpdater
    │   ├── const_text.json                 # Translated eTextId UI strings & format templates
    │   ├── ui_paths.json                   # Translated UI labels by GameObject hierarchy path
    │   ├── text_settings.json              # Granular font sizing, overflow, spacing, and position offsets
    │   ├── fonts/                          # Custom Unity AssetBundle font files (.unity3d, .bundle)
    │   │   └── <FontBundle>.unity3d
    │   ├── bundles/                        # Custom replacement AssetBundles (.unity3d, .bundle)
    │   │   └── <BundleName>.unity3d
    │   ├── movies/                         # Custom replacement CRIWARE movies (.usm)
    │   │   └── <MovieName>.usm
    │   ├── audio/                          # Custom replacement audio/sound (.acb, .awb)
    │   │   └── <AudioName>.acb
    │   ├── textures/                       # Translated UIAtlas sheets, textures & UV configs
    │   │   ├── Atlas/                      # UIAtlas sprite sheets (.png) & UV manifests (.json)
    │   │   │   ├── <AtlasName>.png
    │   │   │   └── <AtlasName>.json
    │   │   └── Texture2D/                  # Standalone textures, banners, comics (.png)
    │   │       └── <TextureName>.png
    │   ├── master.json                     # Primary unified master.mdb dictionary (nested by table -> row -> col)
    │   ├── master/                         # Optional modular master.mdb tables (overlaid on top of master.json)
    │   │   ├── unit_data.json
    │   │   ├── skill_data.json
    │   │   └── ...
    │   ├── stories/                        # Translated story timelines
    │   │   └── storytimeline_<id>.json
    │   └── story.json                      # Optional flat key-value fallback for story strings
    │
    └── Dumps/                              # Auto-dumped assets & untranslated strings (off by default; enable in TL Debug)
        ├── dumped_const_text.json          # Auto-dumped eTextId strings encountered in-game
        ├── dumped_ui_paths.json            # Auto-dumped prefab/scene UI labels by hierarchy path
        ├── dumped_master.json              # Auto-dumped master.mdb records (nested by table -> row -> col)
        ├── dumped_stories/                 # Auto-dumped story timelines (hierarchical Group/Chapter folders)
        │   └── <Group>/<Chapter>/
        │       └── storytimeline_<id>.json
        └── dumped_textures/                # Auto-dumped UIAtlas sheets, textures & sprite/bundle manifests
            ├── Atlas/                      # Auto-dumped UIAtlas sheets (.png), UV manifests (.json) & .bundle_meta.json
            │   └── <AtlasName>/
            │       ├── <AtlasName>.png
            │       ├── <AtlasName>.json
            │       └── <AtlasName>.bundle_meta.json
            └── Texture2D/                  # Auto-dumped standalone textures & optional .bundle_meta.json
                ├── banner/                 # Event & quest banners (.png)
                ├── comic/                  # 4-koma comics (.png)
                ├── logo/                   # Clan battle & mode logos (.png)
                ├── icon/                   # Item & character icons (.png)
                └── misc/                   # Miscellaneous standalone graphics (.png)
```

> **Strict JSON Validation & Quarantine (`StrictJsonValidator`)**: All JSON files (`config.json`, translation dictionaries, atlas sprite manifests, `.bundle_meta.json`, and `version.json`) are validated strictly on load (UTF-8 BOM tolerated, max depth `128`). Malformed or corrupted files are logged under `[JsonLinter]` in `daringtact.log`, quarantined on disk with a `.corrupt` extension, and safely skipped (or regenerated cleanly for `config.json`).

---

## 📖 Localization Modules & Formats

---

### Story & Dialogue Timelines (`translations/stories/storytimeline_<id>.json`)

#### Overview
Stories and dialogue in Princess Connect! Re:Dive are executed as sequential command scripts (`CommandStruct`). DaringTact intercepts the entire script before execution begins, allowing full-story dumping the instant a story opens (even if skipped immediately) and clean dialogue translation.

#### How It Works
* **Pre-Translation & Instant Full Timeline Dumping**: Hooks `StoryManager::StartStory` and `TutorialStoryManager::StartStory`. Dumps all speaker names, dialogue blocks, and interactive branch choices to `DaringTact/Dumps/dumped_stories/<Group>/<Chapter>/storytimeline_<id>.json` (e.g. `10/1001/storytimeline_100101.json`). Both flat and nested folder structures are recursively supported in `translations/stories/`.
* **Tutorial Story Engine & Memory Isolation**: `TutorialStoryManager` differs in memory layout from `StoryManager` (`+0x198` contains `commandTimeScaleButton` instead of `StoryScene`). DaringTact isolates tutorial story managers to prevent `SIGSEGV` crashes, dynamically parses the tutorial story ID from audio cue commands (`cmd.number == 12` `vo_adv_<storyId>_`) in `storyCommandList` (falling back to `113` for the unvoiced Kokkoro tutorial), and pre-translates multi-`PRINT` dialogue pages before script execution begins.
* **Paragraph Merging & Redistribution**: Continuation `PRINT` commands (`cmd.number == 6`) within the same dialogue page are automatically merged into single paragraphs for translation and redistributed across commands during playback.
* **Native Player Name Placeholder (`{0}`)**: Preserves the native `{0}` placeholder in dumped files. The game automatically replaces `{0}` with the player's name (`UserData.UserName`) at runtime (legacy `{playername}` tags are automatically converted to `{0}`).
* **Backlog (`StoryLogContainer`) Support**: Rebuilds the in-game dialogue and voice backlog so translated speaker names, dialogues, and choices are displayed correctly.
* **Scene BBCode Color Tag Inheritance**: Strips ruby/furigana markup (`[rub:...]...[/rub]`, `[dot]...[/dot]`) when dumping, and automatically inherits scene color tags (e.g. `[3C404E]...[-]`) onto translated lines while cleanly stripping them for the backlog.

#### File Format & Example
Create or edit `translations/stories/storytimeline_<id>.json`:

```json
{
  "title": "第1話 冒険の始まり",
  "text_block_list": [
    {
      "name": "ペコリーヌ",
      "text": "やばいですね☆、{0}さん！",
      "trans_name": "Pecorine",
      "trans_text": "How crazy is that☆, {0}!",
      "choice_data_list": [
        "Sounds delicious!",
        "Are you hungry again?"
      ]
    },
    {
      "name": "キャル",
      "text": "ちょっと、あんた何言ってるのよ！",
      "orig_name": "キャル",
      "orig_text": "ちょっと、あんた何言ってるのよ！",
      "trans_name": "Karyl",
      "trans_text": "Hold on, what are you even saying?!"
    }
  ]
}
```

* **`trans_name`**: The localized character name.
* **`trans_text`**: The localized dialogue line. Can contain `\n` for line breaks and `{0}` for the player name.
* **`orig_name` / `orig_text`** *(Optional)*: The source Japanese character name and dialogue line. Used as secondary fallback when `name` or `text` already contains translated English (e.g. extracted bundles).
* **`choice_data_list`**: Array of localized choice options presented during interactive dialogue prompts.

---

### Constant UI & Format Strings (`translations/const_text.json`)

#### Overview
Used for static UI labels, system alerts, button captions, and C# `string.Format` templates defined in the game's `eTextId` enumeration (over 17,400 IDs).

#### How It Works
* **Pre-Format Interception**: Hooks `TextManager::GetText(eTextId)` to intercept strings **before** runtime numbers, dates, or player names are formatted in.
* **Prefab UILabel Inspection**: Inspects `CustomUILabel.useTextId` on NGUI labels so static labels bound to an `eTextId` in Unity scenes are also captured.
* **Format Specifier Sanitization**: Validates `{0}`/`{1}` placeholders to prevent `FormatException` runtime errors.
* **Kana Collation Guard**: Protects Japanese kana sorting headers (`CHARACTER_KANA_A` through `CHARACTER_KANA_N`) so character list sorting functions normally.
* **Auto-Purging**: Unencountered IDs are dumped to `DaringTact/Dumps/dumped_const_text.json` and automatically removed once added to `translations/const_text.json`.

#### File Format & Example
In `translations/const_text.json`:

```json
{
  "1141797023": "Character Details",
  "1847261904": "Lv. {0}",
  "2001000101": "Are you sure you want to proceed?",
  "2001000102": "OK",
  "2001000103": "Cancel"
}
```

---

### ID-Based `master.mdb` Database (`translations/master.json` & `translations/master/`)

#### Overview
Princess Connect! stores game data (character profiles, skill descriptions, equipment stats, quest names, item titles) in an obfuscated SQLite database (`master.mdb`) with 1,000 hashed tables (`v1_<sha256>`). DaringTact de-obfuscates these queries into structured, human-readable JSON.

#### How It Works
* **Hybrid Dictionary System**:
  - **`translations/master.json` (Primary)**: A single unified dictionary storing all master tables using a 3-level nested JSON hierarchy: `{ "<table_name>": { "<row_key>": { "<col_idx>": "text" } } }`. Loaded first.
  - **`translations/master/<table_name>.json` (Modular Overlay)**: Optional per-table files (`{ "<row_key>": { "<col_idx>": "text" } }`) overlaid on top of `master.json`. This provides full backwards compatibility with earlier translations and allows translators to work on modular files without touching the main dictionary.
* **De-Obfuscated Queries**: Intercepts `LibNative.Runtime.dll` SQLite queries and maps hashed query statements to human-readable table names (`unit_data`, `skill_data`, `unit_profile`, etc.).
* **Cross-Table Character Name (`unit_name`) Fallback**: Translating a character's name in `unit_data` (column `1`) automatically propagates to `unit_profile`, `unlock_unit_condition`, `unit_background`, and `story_data` (including Gacha Character Detail popups).
* **Live In-Memory Hot-Reloading**: Intercepts `ObscuredString::op_Implicit` so clicking **"Reload Translations from Disk"** in the in-game menu (`F1` / `DT` badge) immediately updates cached character profiles, comments, and skills without restarting the game.
* **Unified Auto-Purging Dump**: Encountered database records are dumped into `DaringTact/Dumps/dumped_master.json`. As soon as a row and column are translated in either `master.json` or `translations/master/<table_name>.json`, that key is automatically purged from `dumped_master.json`. Legacy per-table dump files (`dumped_master/*.json`) are also read seamlessly on load to ensure no prior dumps are lost.

#### File Format & Examples

##### 1. Primary Unified Format (`translations/master.json`)
```json
{
  "unit_data": {
    "100101": {
      "1": "Pecorine",
      "2": "Pecorine",
      "20": "[Physical] A ravenously hungry swordswoman on the front lines.\nActs as a shield for her allies with high HP and DEF."
    },
    "100201": {
      "1": "Kokkoro",
      "2": "Kokkoro",
      "20": "[Support] A loyal guide who aids her companions with buffs and healing."
    }
  },
  "skill_data": {
    "1001011": {
      "1": "Princess Strike",
      "3": "Deals massive physical damage to the enemy directly in front."
    }
  }
}
```

##### 2. Modular Table Overlay Format (`translations/master/<table_name>.json`)
In `translations/master/unit_data.json` (keyed by row ID, then column index):
```json
{
  "100101": {
    "1": "Pecorine",
    "20": "[Physical] A ravenously hungry swordswoman on the front lines.\nActs as a shield for her allies with high HP and DEF."
  }
}
```

* Common Table Names: `unit_data`, `unit_profile`, `skill_data`, `skill_action`, `item_data`, `equipment_data`, `quest_data`, `story_data`.

---

### Component Hierarchy Path UI (`translations/ui_paths.json`)

#### Overview
Used for static UI labels embedded directly in Unity scene prefabs that do not use `eTextId` or `master.mdb`.

#### How It Works
* **Hierarchy Path Resolution**: Resolves the full Unity GameObject transform path (e.g. `UI Root/ViewFrame/Menu/Header/TitleLabel`), strips `(Clone)` suffixes, and normalizes clone/cell indices (`Cell (2)` -> `*`).
* **Homonym Disambiguation**: Different buttons sharing the same Japanese word (e.g. "戻る") can have distinct translations based on their location in the UI.
* **Wildcard & Fallback Matching**:
  - `Exact Path + Japanese String`: Highest priority.
  - `Path + ""` (empty string key): Matches all labels under that path regardless of text.
  - `"*"` (global path): Universal text fallback.
* **Dynamic String Filtering**: Strings originating from `const_text.json`, `master.mdb`, or active story timelines are filtered out so `DaringTact/Dumps/dumped_ui_paths.json` only contains genuine static prefab labels.
* **In-Game Path Inspection (`Label Inspector` & `Text Debugger`)**: Enable **Enable translation debug settings** in **Status & Info** (Windows) or **Diagnostics** (Android) to inspect live active `UILabel` hierarchy paths (`Scan Active UI Paths`) and trace which dictionary matched or missed each rendered string.

#### File Format & Example
In `translations/ui_paths.json`:

```json
{
  "UI Root/ViewFrame/Menu/Header/TitleLabel": {
    "メニュー": "Menu"
  },
  "UI Root/ViewFrame/Menu/ButtonGrid/*/Label": {
    "アイテム一覧": "Item List",
    "称号": "Emblems",
    "設定": "Settings"
  },
  "UI Root/ViewFrame/Common/Dialog/CloseBtn/Label": {
    "閉じる": "Close"
  },
  "*": {
    "決定": "Confirm",
    "キャンセル": "Cancel"
  }
}
```

---

### UIAtlas & Texture2D Graphics (`translations/textures/`)

#### Overview
Replaces in-game textures, event banners, campaign graphics, gacha splashes, comic strips, and NGUI `UIAtlas` sprite sheets with custom `.png` graphics.

#### How It Works
* **Separated Texture & Atlas Folders**:
  - `translations/textures/Atlas/`: Put custom atlas sprite sheets (`<AtlasName>.png`), sprite coordinate override files (`<AtlasName>.json`), and optional `.bundle_meta.json` manifests here.
  - `translations/textures/Texture2D/`: Put custom standalone textures (`<TextureName>.png`) here (subdirectories such as `banner/`, `comic/`, `logo/` are recursively supported).
  - `translations/textures/` (root): Legacy flat folder is also scanned as a fallback.
* **Unified Bundle Stem & Additive Atlas Matching**: Normalizes atlas/bundle stems across Windows and Android (and maps `*_Additive` alpha-split atlases to their base `a/atlasngui_<base>.unity3d` bundle) so custom sheets match consistently across both platforms.
* **`.bundle_meta.json` & Guard 2 CRC Check**: Dumped textures/atlases record `.bundle_meta.json` (`bundle_name`, `bundle_stem`, `crc`, `crc_hex`, `manifest_hash`), allowing asset replacement and dumper guards to check `Live CRC` / `Manifest CRC` metadata cleanly. All `.json` sprite and bundle metadata files are validated by `StrictJsonValidator` (malformed files are logged under `[JsonLinter]` and renamed to `.corrupt`).
* **On-Demand Directory Creation**: Folders are created only when files are actively written, preventing empty folder clutter.
* **Texture & Atlas Interception**: Hooks `UISprite::set_atlas`, `UITexture::set_mainTexture`, and `Material::set_mainTexture`. Replaces textures on the fly.
* **Asset Lifecycle Protection**: Dynamically instantiated textures are marked `HideFlags.HideAndDontSave` and `DontDestroyOnLoad` so Unity's garbage collector (`Resources.UnloadUnusedAssets`) never unloads them during scene transitions.
* **Atlas UV & Border Remapping (`<AtlasName>.json`)**: Localized text often differs in size or aspect ratio from the Japanese original. An accompanying `<AtlasName>.json` allows pixel-accurate remapping of sprite bounding boxes, 9-slice borders, and padding.
* **GPU Blit Auto-Dumper**: Disabled by default (`dump_textures: false`). Enabling **"Dump Textures & Atlases to Disk"** (under the gated **Translation Debug** / **TL Debug** tab) dumps encountered textures (including non-readable compressed textures via GPU blit) to `DaringTact/Dumps/dumped_textures/Atlas/` and `dumped_textures/Texture2D/<category>/` (categorized into `banner/`, `comic/`, `logo/`, `icon/`, `still/`, etc.). Already-translated files are automatically skipped.

#### File Format & Example
To override an atlas named `AtlasTitle`, provide:
1. `translations/textures/Atlas/AtlasTitle.png` (the modified sprite sheet image)
2. `translations/textures/Atlas/AtlasTitle.json` (optional coordinate adjustments)

To override a standalone texture named `bg_title`, provide:
1. `translations/textures/Texture2D/bg_title.png`

```json
{
  "atlas_name": "AtlasTitle",
  "sprites": [
    {
      "name": "title_logo",
      "x": 12,
      "y": 45,
      "width": 512,
      "height": 220,
      "border": [0, 0, 0, 0],
      "padding": [0, 0, 0, 0]
    },
    {
      "name": "touch_to_start",
      "x": 120,
      "y": 350,
      "width": 380,
      "height": 64,
      "border": [8, 8, 8, 8],
      "padding": [0, 0, 0, 0]
    }
  ]
}
```

---

### AssetBundle, Movie (.usm) & Audio Redirection (`translations/bundles/`, `movies/`, `audio/`)

#### Overview
Enables complete redirection of engine AssetBundles, CRIWARE Sofdec2 cutscene movies, and audio files without modifying game cache directories or triggering re-downloads.

#### How It Works
* **Asset Cache Interception (`Cute.AssetManager`)**: Hooks `BuildAssetLocalCachePath` and `AssetFileExists`. Checks for local override files by their official logical name (e.g. `m/cutin_100101.usm`, `a/storydata_movie_200000103.unity3d`, `b/bgm_M38.acb`).
* **CRC Checksum Bypass**: Automatically sets `crc = 0` on `AssetBundle.LoadFromFile_Internal` for replacement bundles, bypassing Unity's CRC32 validation and allowing modified or custom-built bundles to load without errors.
* **CRIWARE Sofdec2 Movie Redirection**: Hooks `CriManaMovieMaterial::set_moviePath` and `CriMana.Player::SetFile` to stream subtitled `.usm` video cutscenes directly from `translations/movies/`.

#### Supported Directories:
* `translations/bundles/`: Drop `.unity3d`, `.bundle`, or `.assetbundle` files here to replace 3D models, UI prefabs, or story assets.
* `translations/movies/`: Drop custom or subtitled `.usm` video files here (e.g. `cutin_100101.usm`, `view_gacha_animation.usm`).
* `translations/audio/`: Drop replacement `.acb` / `.awb` sound archives here.

#### File Naming Options:
Files are matched flexibly in the following order:
1. **Logical Path Match**: `translations/movies/m/cutin_100101.usm`
2. **Flat Filename Match**: `translations/movies/cutin_100101.usm`
3. **Extension-Stripped Match**: `translations/movies/cutin_100101`

---

## 🎨 BBCode & Text Styling Reference

Princess Connect! Re:Dive renders text using **Unity NGUI (`UILabel`)** combined with its native **`Elements.RubyText`** typography engine. DaringTact preserves BBCode and rich text formatting completely, allowing translators to use colors, text emphasis, and Japanese-style ruby/furigana annotations directly in their translation files.

### 1. NGUI Standard BBCode Tags

Any standard NGUI BBCode tags written inside `"trans_text"`, `master.json`, `const_text.json`, or `ui_paths.json` are passed directly to the game's font renderer:

| Tag | Purpose | Example | Description |
| :--- | :--- | :--- | :--- |
| `[RRGGBB]...[-]` | Hex Color | `[FF7C4E]Warning![-]` | Colors text with standard 6-digit hex code. Reset color with `[-]`. |
| `[RRGGBBAA]...[-]` | Hex Color + Alpha | `[FFFFFF80]Ghostly[-]` | Colors text with 8-digit hex code including alpha transparency. |
| `[b]...[/b]` | Bold | `[b]Critical Hit![/b]` | Renders text in bold weight. |
| `[i]...[/i]` | Italic | `[i]She whispered...[/i]` | Renders text in italic/oblique style. |
| `[u]...[/u]` | Underline | `[u]Important[/u]` | Underlines the enclosed text. |
| `[s]...[/s]` | Strikethrough | `[s]Deleted[/s]` | Draws a strikethrough line across text. |
| `[sub]...[/sub]` | Subscript | `H[sub]2[/sub]O` | Lowers text baseline and reduces font size. |
| `[sup]...[/sup]` | Superscript | `Level 1[sup]st[/sup]` | Raises text baseline and reduces font size. |

> [!NOTE]
> Tags can be nested seamlessly:
> ```text
> [b][FF5500]Warning:[-] [u]Boss incoming![/u][/b]
> ```

---

### 2. Priconne-Specific Ruby & Emphasis Tags (`Elements.RubyText`)

Priconne includes a built-in ruby engine (`Elements.RubyText.PrintWithRuby`) that renders floating text annotations and character emphasis dots. These are fully supported in your translations:

#### Furigana / Ruby Text (`[rub:...]...[/rub]`)
Places smaller annotation text floating directly above the base word:

* **Syntax**:
  ```text
  [rub:annotation]BaseWord[/rub]
  ```
* **Examples**:
  ```text
  [rub:Knight]Yuuki[/rub]
  ```
  *(Renders "Knight" in tiny text above "Yuuki")*

  ```text
  The legendary [rub:Excalibur]Sword of Light[/rub] has awakened!
  ```
  *(Renders "Excalibur" floating directly over "Sword of Light")*

* **When to use**:
  * Dual-meaning terms, mythological weapon readings, comedic dialogue interruptions, or preserving phonetic Japanese names above localized English titles.

#### Emphasis Dots (`[dot]...[/dot]`)
Places Japanese typographic emphasis dots (`・`) above every character in the enclosed text:

* **Syntax**:
  ```text
  [dot]EmphasizedWord[/dot]
  ```
* **Example**:
  ```text
  You must [dot]never[/dot] open that treasure chest!
  ```
  *(Renders an emphasis dot centered above 'n', 'e', 'v', 'e', and 'r')*

---

### 3. Automatic Scene Color Tag Inheritance

In story scenes, Priconne dynamically prefixes entire dialogue blocks with ambient scene lighting colors (e.g. `[3C404E]` for evening or flashback scenes, `[808080]` for inner monologue).

* **How DaringTact Handles It**:
  * You do **not** need to manually copy or worry about scene tint tags when translating stories.
  * If the original dialogue had an ambient scene color (like `[3C404E]`) and your `"trans_text"` does not define a custom color, DaringTact **automatically preserves and prepends the scene color** to your translated line.
  * In the in-game Backlog (`StoryLogContainer`), scene colors and ruby tags are automatically cleaned up so history logs stay clear and readable.

---

### 4. JSON Translation Examples

#### Story Dialogue (`storytimeline_<id>.json`):
```json
{
  "name": "キャル",
  "text": "あんた、[rub:バカ]本当にお人好し[/rub]なんだから……！",
  "trans_name": "Karyl",
  "trans_text": "You really are a [rub:Fool]hopeless softie[/rub], you know that...!"
}
```

#### Skill & Item Descriptions (`master.json`):
```json
{
  "skill_data": {
    "1001001": {
      "6": "前方範囲内の敵すべてに[FF2200]物理特大ダメージ[-]を与える。"
    }
  }
}
```

#### Constant Text (`const_text.json`):
```json
{
  "1961503624": "[FF7C4E,D62146]Expired gifts are automatically deleted.[-] Max capacity is 100."
}
```

---

## 🔤 Custom Font Engine & Packaging

### Why AssetBundles Are Required
In compiled standalone Unity games, the engine strips the dynamic FreeType runtime rasterizer. Loading raw `.ttf` or `.otf` files at runtime via GDI or `Font.Internal_CreateFont` produces an empty font shell with 0 rasterized glyphs, causing text to become invisible.

To render custom typography, custom fonts **must** be packaged into a Unity AssetBundle (`.unity3d`). The AssetBundle contains the serialized `UnityEngine.Font`, its complete character glyph table, and its linked font `Material` / texture atlas.

### How to Install a Custom Font
1. Create or obtain a Unity AssetBundle containing your font (e.g. built in Unity 2022/6000 with a TrueType Font asset).
2. Place the `.unity3d` bundle in `translations/fonts/` (e.g. `translations/fonts/font_nunitobold.unity3d`).
3. Set the font name in `translations/text_settings.json`:
   ```json
   {
     "global": {
       "font": "Nunito-Bold",
       "font_size_scale": 0.85
     }
   }
   ```
4. Open the in-game menu (`F1` / `DT` badge), enable **"Enable translation debug settings"** under **Status & Info** (Windows) or **Diagnostics** (Android), ensure **"Custom Font Replacement"** (`enable_custom_font`) is checked under **Translation Debug** / **TL Debug**, and click **"Reload Translations from Disk"** in **Translations**.

### Typewriter Effect, NGUI Synchronization & Atlas-Repack Safety
Priconne UI components (`Elements.CustomUILabel`) use both the TrueType font pipeline and NGUI's `UIFont` bitmap pipeline. DaringTact synchronizes both pipelines simultaneously without nullifying `mFont`, guaranteeing smooth typewriter effects in story scenes with zero flickering or disappearing text. For untranslated Japanese text, mixed JP/Latin strings, and active font-atlas rebuilds, DaringTact preserves the label's original Unity `Font` so shared dynamic-font glyph UVs stay intact across frames.

---

## 📐 Text Layout & Formatting (`translations/text_settings.json`)

English translations often occupy different horizontal and vertical space than compact Japanese text. `text_settings.json` allows fine-grained control over font sizing, overflow behavior, spacing, and positioning globally or per UI path.

### Configuration Format & Example

```json
{
  "global": {
    "font_size_scale": 1.0,
    "overflow": ""
  },
  "story_dialogue": {
    "font_size_scale": 0.95,
    "spacing_y": 1,
    "offset_y": -2.0
  },
  "story_name": {
    "font_size_scale": 1.0
  },
  "UI Root/ViewFrame/Menu/Header/TitleLabel": {
    "font_size": 20,
    "offset_x": 0.0,
    "offset_y": -2.0,
    "overflow": "ShrinkContent",
    "max_lines": 1
  },
  "UI Root/ViewFrame/Quest/*/Title": {
    "font_size_scale": 0.85,
    "overflow": "ShrinkContent",
    "max_lines": 2,
    "width_scale": 1.15
  }
}
```

### Supported Layout Properties Reference

| Property | Type | Description |
| :--- | :--- | :--- |
| `font` | `string` | Custom font file or font family to use for this label. |
| `font_size` | `int` | Explicit font size override in pixels (e.g. `18`). |
| `font_size_scale` | `float` | Multiplier relative to original Japanese size (e.g. `0.85` = 85%). |
| `font_size_delta` | `int` | Relative size shift (e.g. `-2` or `+1`). |
| `overflow` | `string` | Overflow handling: `"ShrinkContent"` (0), `"ClampContent"` (1), `"ResizeFreely"` (2), `"ResizeHeight"` (3), `"ScalingWidth"` (4). |
| `max_lines` | `int` | Maximum line count (e.g. `2` allows 2 lines instead of 1; `0` = unlimited). |
| `alignment` | `string` | Text alignment: `"Left"`, `"Center"`, `"Right"`, `"Justified"`. |
| `offset_x` | `float` | Horizontal pixel offset (`Transform.localPosition.x`). |
| `offset_y` | `float` | Vertical pixel offset (`Transform.localPosition.y`). |
| `width` / `width_scale` | `int` / `float` | Widget bounding box width override or multiplier. |
| `height` / `height_scale` | `int` / `float` | Widget bounding box height override or multiplier. |
| `spacing_x` / `spacing_y` | `int` / `float` | Character and line spacing adjustments in pixels. |
| `ellipsis` | `bool` | Enables or disables truncation ellipsis (`...`). |

### Key Features:
* **Native Overflow Preservation**: Leaving `"overflow": ""` in `"global"` preserves each label's native NGUI overflow setting (`ResizeFreely`, `ResizeHeight`, `ClampContent`). Avoid forcing `ShrinkContent` globally, as labels configured with `ResizeFreely` have small default dimensions and will shrink to 1px. Optional **Auto-Shrink Single-Line Labels** (`auto_shrink_single_line`, enabled by default) safely shrinks overflowing single-line translated labels inside fixed containers.
* **Multi-Line Button Relaxation**: When an English translation contains `\n` (e.g. `"Data\nLink"` or `"Back to\nTitle"`), DaringTact automatically relaxes `mMaxLineCount` from 1 to 0 if the button height supports two lines, rendering readable text without manual per-path overrides.
* **Whitespace & Blank Text Defense**: Hooks reject empty or whitespace-only translation strings across all UI text hooks, guaranteeing that blank values never overwrite valid Japanese text.
* **Universal Latin Text Detection & Global Font Scale**: Labels displaying translated Latin text (`hasLatin == true`) automatically receive `text_settings.json` scaling as well as the global UI font scale setting (`global_font_scale_pct`: `60%–150%` in `config.json`, `70%–130%` slider under **Translation Debug** / **TL Debug**).
* **Zero-Drift Preservation**: The pristine original Japanese layout properties and local positions are captured once on encounter. Disabling translations or removing rules restores original dimensions with 100% precision.
* **Live Main-Thread Hot-Reloading**: Clicking **"Reload Translations from Disk"** in the in-game menu (`Translations` tab) immediately recalculates on-screen geometry without having to reopen dialogs or menus.
