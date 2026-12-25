# Eris Translation Pack Compiler (`eris-compiler`)

Clean-sheet, offline-first Python 3.10+ compiler that converts XUnity.AutoTranslator corpora (default profile: [`ImaterialC/PriconneRe-TL`](https://github.com/ImaterialC/PriconneRe-TL)) into compact, zero-regex **Project Eris** translation packs matching [`docs/specs/translation-pack-format.md`](../docs/specs/translation-pack-format.md).

## Key Properties

- **Zero credit-stripping:** Preserves `Caution Splash screen.txt` and all upstream translator/team attributions verbatim.
- **Unity 6000 font safety:** Validates `UnityFS` headers and Unity `Font` asset objects before packaging custom fonts; skips legacy major-version bundles (e.g., Unity `2018.4.30f1` format `6`) and reroutes misplaced `storydata_*.unity3d` files out of `fonts/`.
- **Exact `liberis.so` contracts:** Emits `trans_name`/`trans_text` timelines with `stories/index.json`, `"sprites"` atlas JSONs with explicit border fields, `text_settings.json` with `**` wildcards (omitting unset `"overflow"`), and compact single-key `story.json`.
- **Ambiguity-safe textures:** Drops `ForAMD/`, `Other/Alpha/` (opt-in), `.psd`/`.bak`, strips `[HASH]` duplicates, and defaults to `--texture-collision-policy=skip-ambiguous`.
- **Offline-first:** Never scrapes third-party CDNs or pushes to external remotes unless explicitly opted in.

## Installation

```bash
pip install -e "./compiler[dev]"
```

## CLI Usage

```bash
# Build a pack from a local PriconneRe-TL checkout (offline-first)
eris-compile build \
  --profile compiler/profiles/priconne-retl-en.json \
  --retl-dir /path/to/PriconneRe-TL \
  --dumps-dir /path/to/Dumps \
  --out dist/pack

# Build with opt-in Master DB fetch from GitHub (used in Pack CI)
eris-compile build \
  --profile compiler/profiles/priconne-retl-en.json \
  --retl-dir /path/to/PriconneRe-TL \
  --fetch-master-db \
  --cache-dir .cache/eris \
  --out dist/pack

# Validate compiled pack strictly against JSON Schema & runtime invariants
eris-compile validate-pack dist/pack --schema docs/specs/eris-pack.schema.json --verify-font-objects

# Standalone offline extractors
eris-compile extract-master --db master_jp.db --out Dumps/dumped_master.json
eris-compile extract-const-text --bundle consttext_consttext.unity3d --out Dumps/dumped_const_text.json
```

## Multi-Language Profiles

Any translation team can target Project Eris by creating a profile JSON similar to [`profiles/priconne-retl-en.json`](profiles/priconne-retl-en.json) specifying `id`, `name`, `language`, `language_name`, `author`, `credits`, `upstream_repo`, `translation_subpath`, and `default_font`.

## Tests

```bash
pytest compiler/tests -v
```
