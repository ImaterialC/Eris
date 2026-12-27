# Eris Translation Pack Format Specification (Schema v1)

- **Status:** Active Specification (Phase 2)
- **Schema Version:** `1`
- **Target Runtime:** `liberis.so` (`>= 0.1.0`)
- **Target Game:** *Princess Connect! Re:Dive JP* (`jp.co.cygames.princessconnectredive`, Unity `6000.x`)
- **JSON Schema:** [`eris-pack.schema.json`](eris-pack.schema.json)

---

## 1. Design Goals

1. **Language-Agnostic & Multi-Repo:** Any fan-translation team in any language (Latin, Cyrillic, Thai, Korean, Simplified/Traditional Chinese, etc.) can publish Eris-compatible packs in its own GitHub repository using one standardized manifest (`eris-pack.json`).
2. **Zero Runtime Regex Overhead:** Offline compilers pre-evaluate regex/splitter rules (e.g., XUnity.AutoTranslator `r:`/`sr:` entries) into flat, indexed JSON lookups so Android devices perform zero runtime regex compilation.
3. **Unity 6000 Font Safety:** Custom font AssetBundles are strictly audited for `UnityFS` major version compatibility (`6000`) and actual Unity `Font` asset presence before packaging; incompatible legacy bundles (e.g., Unity 2018 format `6`) are excluded.
4. **Tiered Mobile Downloads:** Lightweight core assets (`eris-pack-<lang>-core.zip`) are separated from optional heavy textures (`eris-pack-<lang>-textures.zip`), each carrying independent SHA-256 verification and per-file checksum manifests for stale-file pruning.
5. **Attribution Preservation:** Upstream translator credits, team names, and repository links are preserved verbatim inside compiled translation entries and surfaced structurally in `eris-pack.json`.

---

## 2. On-Device Directory Contract

`liberis.so` reads active packs from `<ErisDir>/translations/` (default Android path: `/sdcard/Android/media/jp.co.cygames.princessconnectredive/Eris/translations/`, with app-storage fallbacks):

```text
<ErisDir>/translations/
├── eris-pack.json                                   # Pack manifest (metadata, counts, compatibility)
├── pack-checksums.core.json                         # Per-file SHA-256 map for core tier pruning
├── pack-checksums.textures.json                     # Per-file SHA-256 map for textures tier (optional)
├── master.json                                      # MasterDB table translations (compact UTF-8 JSON)
├── master_tables.json                               # Optional non-baseline physical table aliases
├── const_text.json                                  # ConstText int32 ID translations (compact UTF-8 JSON)
├── ui_paths.json                                    # Hierarchy UI path overrides + "*" global fallback
├── story.json                                       # Lean single-key story fallback dictionary
├── stories/
│   ├── index.json                                   # Story ID -> relative POSIX path (O(1) lazy load)
│   └── <Group>/<Chapter>/storytimeline_<id>.json    # Per-story dialogue timelines
├── text_settings.json                               # Typography & layout overrides (exact / * / **)
├── fonts/
│   └── <name>.unity3d                               # Unity 6000-verified custom Font AssetBundles
├── bundles/
│   ├── storydata_movie_<id>.unity3d                 # Cutscene subtitle AssetBundle swaps (crc=0)
│   └── lipsyncothers_<name>.unity3d                 # Lipsync AssetBundle swaps (crc=0)
├── movies/                                          # Optional CRIWARE .usm movie overrides
├── audio/                                           # Optional CRIWARE .acb/.awb audio overrides
└── textures/
    ├── Atlas/
    │   ├── <AtlasName>.png                          # Localized NGUI atlas texture (clean stem)
    │   └── <AtlasName>.json                         # Normalized UV overrides ("sprites" schema)
    └── Texture2D/
        └── <Subdir>/<AssetName>.png                 # Standalone PNG/JPG texture replacements
```

### Tier ZIP Extraction Root Rule

Both `eris-pack-<lang>-core.zip` and `eris-pack-<lang>-textures.zip` **MUST extract directly into `<ErisDir>/translations/`** with **NO** wrapping `translations/` top-level directory and **NO** `..` path traversal entries.

---

## 3. Manifest Specification (`eris-pack.json`)

The canonical outer manifest (`<release>/eris-pack.json`, ~3 KB) is validated against [`eris-pack.schema.json`](eris-pack.schema.json):

| Field | Type | Required | Description |
| :--- | :--- | :--- | :--- |
| `schema_version` | `int` | Yes | Must be `1`. |
| `id` | `string` | Yes | Stable slug identifying the pack (e.g., `"imaterialc-priconne-en"`). |
| `name` | `string` | Yes | Human-readable pack display name (`liberis.so` reads `name`). |
| `language` | `string` | Yes | BCP-47 language code (e.g., `"en"`, `"zh-CN"`, `"ko"`, `"id"`). |
| `language_name` | `string` | No | Display name of the language (e.g., `"English"`). |
| `version` | `string` | Yes | Pack release version (e.g., `"2026.12.25+1ecc839"`). |
| `author` | `string` | Yes | Team or maintainer attribution string (`liberis.so` reads `author`). |
| `license` | `string` | No | SPDX license identifier (e.g., `"MIT"`). |
| `credits` | `string[]` | No | Structured translator/developer credit lines preserved from upstream. |
| `upstream_repo` | `string` | No | Upstream translation source repository URL. |
| `upstream_commit` | `string` | No | Exact upstream Git commit SHA compiled into this pack. |
| `min_runtime_version` | `string` | Yes | Minimum compatible `liberis.so` SemVer (`major.minor.patch`). |
| `target_game` | `object` | No | `{ "package": "jp.co.cygames.princessconnectredive", "unity_major": 6000 }`. |
| `generated_at` | `string` | Yes | UTC ISO-8601 generation timestamp (`YYYY-MM-DDTHH:MM:SSZ`). |
| `counts` | `object` | Yes | Non-negative integer counts for every asset class (`master_tables`, `master_entries`, `const_text`, `ui_paths`, `ui_path_entries`, `story_dict`, `stories`, `text_settings`, `fonts`, `bundles`, `atlas_pngs`, `atlas_jsons`, `texture2d`). |
| `tiers` | `object` | Yes | Contains required `core` object and optional `textures` object. Each tier specifies `archive`, `size_bytes`, `sha256` (64 lowercase hex), `required`, `file_count`, and `checksums_file`. |

### Anti-Cycle Rule for Embedded `eris-pack.json`

A ZIP archive cannot embed its own SHA-256 hash. Therefore:
- The **outer standalone** `<release>/eris-pack.json` carries the finalized `tiers.{core,textures}.{size_bytes,sha256}` values and is strictly validated against `eris-pack.schema.json`.
- The **embedded** `eris-pack.json` inside `eris-pack-<lang>-core.zip` carries all identical metadata fields (`schema_version`, `id`, `name`, `language`, `version`, `author`, `credits`, `upstream_repo`, `upstream_commit`, `min_runtime_version`, `target_game`, `generated_at`, `counts`) plus `embedded: true` and `checksums_file: "pack-checksums.core.json"`, omitting `tiers`. `liberis.so`'s `ParsePackManifest()` reads metadata fields identically from both forms.
- When unpacking locally for runtime tests or manual deployment, deploy the outer `eris-pack.json` directly into `<ErisDir>/translations/eris-pack.json` alongside the extracted tier contents.

---

## 4. Per-File Asset Contracts

### 4.1 `master.json` and `master_tables.json`
- **`master.json`** (compact UTF-8 JSON):
  ```json
  { "<table_name>": { "<row_key>": { "<col_idx>": "<translated_text>" } } }
  ```
  - Row keys use the first client SELECT column or `"<col0>_<col1>"` for composite keys. Column indices refer to that logical projection even if SQLite fields move. The client key can differ from the SQLite primary key.
  - Store each logical cell once across generations. Suppress a slot if source values conflict. The overlay cannot remap column indices between client projections.
  - **`unit_data` column `"2"`** (Japanese kana sort key) MUST be excluded.
- **`master_tables.json`** maps active physical aliases to logical names. Omit it when all mappings are built into `liberis.so`. Otherwise include one nonempty UTF-8 JSON object at the core ZIP root and list it in `pack-checksums.core.json`. Nested copies, case variants and copies in the textures tier are invalid.

  ```json
  {
    "v1_aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa": {"table_name":"fixture_pair","is_composite_pk":true},
    "v2_bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb": {"table_name":"fixture_pair","is_composite_pk":true}
  }
  ```

  - Each physical key must fully match `[A-Za-z][A-Za-z0-9]*_[0-9a-f]{64}` and must be absent from the 1,000 baseline definitions. Duplicate JSON keys at any depth are invalid.
  - Each entry contains exactly `table_name` (full ASCII match `[A-Za-z_][A-Za-z0-9_]*`) and `is_composite_pk` (JSON boolean). The flag must agree across aliases and with any baseline definition of the same logical name.
  - Both aliases above address the same `fixture_pair` rows. A confirmed alias may have no translated cells. Manifest `counts.master_tables` and `counts.master_entries` count translated logical tables and distinct cells. The external build report counts physical overlay keys in `delta_master_tables` and records resolution evidence in `master_extraction`.

See the [compiler rotation guide](../../compiler/README.md#masterdb-rotation) for `refresh-master-anchors`, `--extra-master-anchors` and diagnostic fields. Catalogs and build reports stay outside the payload.

### 4.2 `const_text.json`
- Compact UTF-8 JSON mapping stringified `int32` `eTextId` → translated string:
  ```json
  { "2137886758": "Stamina" }
  ```
- MUST exclude the 6 Japanese 50-on kana collation IDs (`1264528800`, `1396196809`, `1494424835`, `1422318528`, `1626577707`, `1857597950`) and 10 kana row headers (`あ行`..`わ行`).
- Placeholder parity (`{0}`, `{0:F2}`, `%d`, `%s`) MUST match source strings, and unexpanded regex backreferences (`$1`..`$9`, `${1}`, `$&`) are forbidden.

### 4.3 `ui_paths.json`
- Compact UTF-8 JSON mapping normalized hierarchy path (no leading `/`, no `(Clone)` suffixes) → `{ "<orig_jp>": "<translated_text>" }`.
- Special path key **`"*"`** serves as the global UI fallback in `TranslationStore::TranslateUIPath()`, matched strictly against non-empty `orig_jp` (never empty default `""`). Exact hierarchy paths always take precedence over `"*"`.
- Dynamic progress widgets (`ProgressBarTitle`, `LabelPRogressPercent`, `{0:F2}%` templates) MUST be excluded.

### 4.4 `stories/index.json` and `storytimeline_<id>.json`
- **`stories/index.json`** maps stringified positive integer `story_id` → POSIX path **relative to `translations/stories/`**:
  ```json
  { "1001001": "10/1001/storytimeline_1001001.json" }
  ```
  Eliminates recursive directory scanning across thousands of files on Android FUSE.
- **Timeline file** (`storytimeline_<id>.json`):
  ```json
  {
    "story_id": 1001001,
    "title": "Prologue",
    "text_block_list": [
      {
        "name": "ペコリーヌ",
        "text": "やばいですね☆",
        "trans_name": "Pecorine",
        "trans_text": "That's crazy!",
        "choice_data_list": ["Yes!", "Of course!"]
      }
    ]
  }
  ```
  - **CRITICAL:** `liberis.so` reads translated speaker/dialogue strictly from **`trans_name`** and **`trans_text`**. When extracting pre-translated bundles without JP dumps, `name` and `text` remain `""` while `trans_name` and `trans_text` hold the translated text. `{playername}` MUST be normalized to `{0}`.

### 4.5 `story.json`
- Compact UTF-8 JSON single-key fallback dictionary `{ "<normalized_jp>": "<translated_text>" }`.
- Packs MUST emit **one canonical normalized key per entry** (no multi-variant `raw`/`trimmed`/`flat` duplication) to bound Android RAM consumption. `liberis.so` performs ruby/tag stripping on load.

### 4.6 `text_settings.json`
- Pretty-printed JSON supporting `global` (or `*`), `story_dialogue`, `story_name`, and hierarchy path rules using exact segments, single-segment `*`, and multi-segment `**` (zero or more segments).
- **Composition order (per field, later wins):** `global` → `**` wildcards → `*` wildcards → exact path.
- Supported keys: `font` (exact case-sensitive filename in `fonts/`, e.g., `"font_nunitoextrabold.unity3d"`, or loaded Unity `Font` `m_Name`), `font_size`, `font_size_scale`, `font_size_delta`, `overflow` (`ShrinkContent`, `ClampContent`, `ResizeFreely`, `ResizeHeight`, `ScalingWidth`), `max_lines`, `alignment`, `offset_x`, `offset_y`, `width`, `width_scale`, `height`, `height_scale`, `spacing_x`, `spacing_y`, `ellipsis`.
- **CRITICAL:** Never emit `"overflow": ""`. Omit `"overflow"` whenever unset so native NGUI widget overflow modes remain intact.

### 4.7 `fonts/*.unity3d` vs `bundles/*.unity3d`
- **`fonts/`:** Every bundle MUST have a valid `UnityFS` header whose `unity_version` major number matches `target_game.unity_major` (`6000`) AND contain at least one Unity `Font` asset. Legacy major-version font bundles (e.g., Unity `2018.4.30f1` format `6`) and non-font bundles (e.g., `storydata_*.unity3d`) MUST NOT be placed in `fonts/`.
- **`bundles/`:** Data-only AssetBundles (`storydata_movie_*.unity3d`, `lipsyncothers_*.unity3d`) are passed through untouched for `BundleHook` redirection (`crc = 0`) regardless of legacy `2018.4.36f1` / `0.0.0` headers.

### 4.8 `textures/Atlas/` and `textures/Texture2D/`
- **Allowed image formats:** `.png`, `.jpg`, `.jpeg` only (no `.psd`, no WebP transcoding; `UnityEngine.ImageConversion.LoadImage` supports PNG/JPG natively).
- **Clean asset stems:** Strip XUnity hash suffixes (`\s*\[[0-9A-Fa-f\-]+\]`). Emit one canonical file per asset (no `[HASH]` duplicates).
- **Atlas UV JSON (`textures/Atlas/<AtlasName>.json`):**
  ```json
  {
    "atlas_name": "AtlasSixStar",
    "sprites": [
      {
        "name": "TwinkleSixStar_star",
        "x": 489,
        "y": 0,
        "width": 40,
        "height": 38,
        "borderLeft": 0,
        "borderRight": 0,
        "borderTop": 0,
        "borderBottom": 0
      }
    ]
  }
  ```
  - MUST use root key **`"sprites"`** (never `"mSprites"`) and explicit named border keys (`borderLeft`, `borderRight`, `borderTop`, `borderBottom`) to avoid `[L,B,R,T]` vs `[L,T,R,B]` array ambiguity.
- **Ambiguous Texture Collisions:** When multiple distinct source-hash images collide on one generic `Texture2D` stem (e.g., `Btn_EvQuest` across different events), default packaging policy is `skip-ambiguous` (quarantined in `build-report.json`) rather than corrupting other events with mismatched art.

---

## 5. Multi-Repo Discovery & Upgrade Protocol (Phase 3 Patcher)

Any translation team hosting a GitHub repository (`https://github.com/<owner>/<repo>`) publishes these assets on its latest GitHub Release:
1. `eris-pack.json`
2. `eris-pack-<lang>-core.zip`
3. `eris-pack-<lang>-textures.zip` *(optional)*

Phase 3's Android Patcher (`dev.imaterial.cornelia.eris`) executes:
1. Fetch `eris-pack.json` (~3 KB) from the configured repository's latest release.
2. Validate `schema_version == 1` and verify installed `liberis.so` version `>= min_runtime_version`.
3. Compare `tiers.core.sha256` (and optional `tiers.textures.sha256` if opted in) against the locally recorded installed tier hashes; download only changed tiers.
4. Verify each downloaded ZIP's byte size and SHA-256 against `eris-pack.json`.
5. Extract each ZIP directly into `<ErisDir>/translations/`, verify extracted files against `pack-checksums.<tier>.json`, and delete any stale files listed in the previous `pack-checksums.<tier>.json` that are absent in the new one.
6. Write the outer `eris-pack.json` into `<ErisDir>/translations/eris-pack.json` last (atomic completion marker).
