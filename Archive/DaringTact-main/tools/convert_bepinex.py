#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
DaringTact - BepInEx Translation Converter
=================================================
Converts BepInEx (XUnity.AutoTranslator) text translations from:
  BepInEx\Translation\en\Text (or specified via --src)
into DaringTact format:
  translations/
    ui.json      - UI menus, buttons, system dialogs, arena, caravan, missions
    master.json  - Database: character names, voice actresses, items, equipment, enemies, skills
    story.json   - Story dialogue, event dialogue, home screen quotes, guildhouse quotes
    regex_rules.json - Dynamic pattern rules
"""

import os
import sys
import json
import argparse
import time
from collections import defaultdict

# Default paths relative to repository root
DEFAULT_SRC = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", "BepInEx", "Translation", "en", "Text"))
DEFAULT_DST = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "dist", "translations"))

# Category classification based on BepInEx folder structure
UI_CATEGORIES = {
    "<root>", "System", "Settings", "Mission", "DawnLabyrinth", 
    "Caravan", "MiniGames", "Dimension", "Abyss Battle", "Beginner"
}

MASTER_CATEGORIES = {
    "Character", "Item", "Ex Equip", "Enemy", "PrincessKnight", 
    "Adventure", "Album"
}

STORY_CATEGORIES = {
    "Story", "Event", "Home Screen", "GuildHouse"
}

# Files to ignore (e.g. font asset mappings, watermark scripts, fake credits)
IGNORE_FILES = {
    "01.font.txt",
    "Version.txt",
    "Caution Splash screen.txt"
}

def unescape_bepinex_str(s: str) -> str:
    """Unescape BepInEx single-line escaped strings to standard string."""
    # Strip surrounding quotes if wrapped
    if len(s) >= 2 and s[0] == '"' and s[-1] == '"':
        s = s[1:-1]
    
    # Unescape common sequences
    s = s.replace(r"\n", "\n").replace(r"\r", "\r").replace(r"\t", "\t")
    return s

def is_comment_or_header(line: str) -> bool:
    """Check if line is a comment or category heading."""
    l = line.strip()
    if not l:
        return True
    if l.startswith("//") or l.startswith("#"):
        return True
    if l.startswith("---") and l.endswith("---"):
        return True
    if "=" not in l:
        return True
    return False

def parse_bepinex_dir(src_dir: str):
    """Scan and parse all .txt files from BepInEx directory."""
    ui_dict = {}
    master_dict = {}
    story_dict = {}
    regex_list = []
    
    stats = {
        "total_files": 0,
        "parsed_pairs": 0,
        "regex_rules": 0,
        "skipped_lines": 0,
        "per_category": defaultdict(int)
    }

    print(f"[*] Scanning BepInEx translation files in: {src_dir}")
    
    for dirpath, _, filenames in os.walk(src_dir):
        rel_dir = os.path.relpath(dirpath, src_dir)
        top_cat = rel_dir.split(os.sep)[0] if rel_dir != "." else "<root>"
        
        for fn in filenames:
            if not fn.endswith(".txt") or fn in IGNORE_FILES:
                continue
            
            file_path = os.path.join(dirpath, fn)
            stats["total_files"] += 1
            rel_file = os.path.relpath(file_path, src_dir)
            
            try:
                with open(file_path, "r", encoding="utf-8-sig", errors="replace") as fp:
                    for line_num, raw_line in enumerate(fp, 1):
                        line = raw_line.strip()
                        if not line:
                            continue
                        
                        # Handle regex lines: r:"^..."=... or sr:"^..."=...
                        if line.startswith("r:") or line.startswith("sr:"):
                            prefix_len = 2 if line.startswith("r:") else 3
                            rest = line[prefix_len:].strip()
                            
                            # Some lines start with r: but are actually plain text without regex patterns
                            if not rest.startswith('"^') and not rest.startswith('^') and "=" in rest:
                                line = rest
                            else:
                                if "=" in rest:
                                    pattern, repl = rest.split("=", 1)
                                    pattern = pattern.strip()
                                    repl = repl.strip()
                                    if pattern.startswith('"') and pattern.endswith('"'):
                                        pattern = pattern[1:-1]
                                    if repl.startswith('"') and repl.endswith('"'):
                                        repl = repl[1:-1]
                                    # Properly unescape replacement string so \n becomes actual line breaks
                                    repl = repl.replace(r"\n", "\n").replace(r"\r", "\r").replace(r"\t", "\t")
                                    # Skip other teams' watermarks / credits injection into version display
                                    if "Re:TL" in repl or "🌸" in repl or pattern.startswith("^Ver"):
                                        stats["skipped_lines"] += 1
                                        continue
                                    regex_list.append({
                                        "pattern": pattern,
                                        "replacement": repl
                                    })
                                    stats["regex_rules"] += 1
                                continue
                        
                        if is_comment_or_header(line):
                            stats["skipped_lines"] += 1
                            continue
                        
                        parts = line.split("=", 1)
                        if len(parts) != 2:
                            stats["skipped_lines"] += 1
                            continue
                        
                        key = unescape_bepinex_str(parts[0].strip())
                        val = unescape_bepinex_str(parts[1].strip())
                        
                        if not key or not val:
                            stats["skipped_lines"] += 1
                            continue
                        
                        # Filter out AutoTranslator font-size & hierarchy path directives
                        if key.startswith("/") or "changefontsize" in val.lower():
                            stats["skipped_lines"] += 1
                            continue
                        
                        stats["parsed_pairs"] += 1
                        stats["per_category"][top_cat] += 1
                        
                        # Route to appropriate dictionary
                        if top_cat in UI_CATEGORIES:
                            ui_dict[key] = val
                        elif top_cat in MASTER_CATEGORIES:
                            master_dict[key] = val
                        elif top_cat in STORY_CATEGORIES:
                            story_dict[key] = val
                        else:
                            # Fallback unknown category to UI
                            ui_dict[key] = val
                            
            except Exception as e:
                print(f" [!] Error reading {rel_file}: {e}")

    # Check for additional dictionaries in sibling 'Other' directory (e.g. unit_names.txt)
    parent_dir = os.path.dirname(os.path.abspath(src_dir))
    other_dir = os.path.join(parent_dir, "Other")
    if os.path.isdir(other_dir):
        print(f"[*] Scanning supplementary dictionaries in: {other_dir}")
        unit_names_file = os.path.join(other_dir, "unit_names.txt")
        if os.path.isfile(unit_names_file):
            unit_count = 0
            try:
                with open(unit_names_file, "r", encoding="utf-8-sig", errors="replace") as fp:
                    for line in fp:
                        line = line.strip()
                        if not line or line.startswith("//") or line.startswith("#") or "=" not in line:
                            continue
                        parts = line.split("=", 1)
                        k = parts[0].strip()
                        raw_val = parts[1].strip()
                        if not k or not raw_val:
                            continue
                        tokens = [t.strip() for t in raw_val.split(";") if t.strip()]
                        if not tokens:
                            continue
                        chosen = tokens[0]
                        # If first token is a short acronym (e.g. KKRLG), pick the full name
                        if len(chosen) <= 6 and chosen.isupper() and len(tokens) > 1:
                            candidates = [t for t in tokens if len(t) > 3 and not (t.isupper() and len(t) <= 6)]
                            if candidates:
                                with_details = [c for c in candidates if "(" in c or " " in c]
                                chosen = with_details[0] if with_details else candidates[0]
                        if chosen == "Little GuidanceKokkoro":
                            chosen = "Kokkoro (Little Guidance)"
                        chosen = unescape_bepinex_str(chosen)
                        master_dict[k] = chosen
                        unit_count += 1
                print(f"    [+] Imported {unit_count:,} character unit names into master.json")
                stats["parsed_pairs"] += unit_count
            except Exception as e:
                print(f"    [!] Error reading unit_names.txt: {e}")

        text_id_file = os.path.join(other_dir, "text_id.txt")
        if os.path.isfile(text_id_file):
            tid_count = 0
            try:
                with open(text_id_file, "r", encoding="utf-8-sig", errors="replace") as fp:
                    for line in fp:
                        line = line.strip()
                        if not line or line.startswith("//") or line.startswith("#") or "=" not in line:
                            continue
                        parts = line.split("=", 1)
                        k = parts[0].strip()
                        v = unescape_bepinex_str(parts[1].strip())
                        if k and v:
                            ui_dict[k] = v
                            tid_count += 1
                print(f"    [+] Imported {tid_count} text constants into ui.json")
                stats["parsed_pairs"] += tid_count
            except Exception as e:
                print(f"    [!] Error reading text_id.txt: {e}")

    return ui_dict, master_dict, story_dict, regex_list, stats

def load_existing_json(path: str) -> dict:
    """Load existing json dictionary if present."""
    if os.path.exists(path):
        try:
            with open(path, "r", encoding="utf-8") as f:
                data = json.load(f)
                if isinstance(data, dict):
                    return data
        except Exception as e:
            print(f" [!] Warning: Failed to read existing {os.path.basename(path)}: {e}")
    return {}

def save_json(path: str, data: dict):
    """Write dictionary to sorted, nicely formatted UTF-8 JSON."""
    os.makedirs(os.path.dirname(path), exist_ok=True)
    # Sort keys for clean diffs and determinism
    sorted_data = dict(sorted(data.items(), key=lambda x: x[0]))
    with open(path, "w", encoding="utf-8") as f:
        json.dump(sorted_data, f, ensure_ascii=False, indent=2)

def main():
    parser = argparse.ArgumentParser(description="Convert BepInEx translations into DaringTact format.")
    parser.add_argument("--src", default=DEFAULT_SRC, help="Path to BepInEx Translation en/Text folder")
    parser.add_argument("--dst", default=DEFAULT_DST, help="Path to DaringTact translations folder")
    parser.add_argument("--merge", action="store_true", default=True, help="Merge into existing JSON files (default: True)")
    parser.add_argument("--overwrite", action="store_true", help="Overwrite existing JSON files completely")
    args = parser.parse_args()

    src_dir = args.src
    dst_dir = args.dst
    merge_mode = not args.overwrite

    if not os.path.isdir(src_dir):
        print(f"[ERROR] Source directory does not exist: {src_dir}")
        sys.exit(1)

    t0 = time.time()
    ui_new, master_new, story_new, regex_list, stats = parse_bepinex_dir(src_dir)
    t1 = time.time()

    print(f"\n[+] Scan completed in {t1 - t0:.2f} seconds.")
    print(f"    Total text files scanned : {stats['total_files']:,}")
    print(f"    Total translation pairs   : {stats['parsed_pairs']:,}")
    print(f"    Regex patterns found      : {stats['regex_rules']:,}")
    print(f"    Skipped/header lines      : {stats['skipped_lines']:,}")

    ui_path = os.path.join(dst_dir, "ui.json")
    master_path = os.path.join(dst_dir, "master.json")
    story_path = os.path.join(dst_dir, "story.json")
    regex_path = os.path.join(dst_dir, "regex_rules.json")

    ui_final = {}
    master_final = {}
    story_final = {}

    if merge_mode:
        print("\n[*] Merge mode enabled: Preserving existing entries...")
        ui_final = load_existing_json(ui_path)
        master_final = load_existing_json(master_path)
        story_final = load_existing_json(story_path)
        
        print(f"    Existing ui.json keys     : {len(ui_final):,}")
        print(f"    Existing master.json keys : {len(master_final):,}")
        print(f"    Existing story.json keys  : {len(story_final):,}")

    # Merge newly converted pairs (new pairs populate empty or missing entries)
    ui_final.update(ui_new)
    master_final.update(master_new)
    story_final.update(story_new)

    # Ensure official clean caution splash screen translations
    caution_texts = {
        "■ご注意■": "■ Notice ■",
        "このアプリは基本無料で遊べますが、一部有料でアイテムを買うこともできます。": "This application is free to play, but you can also purchase some paid items.",
        "■未成年（１８歳未満）の方へ■": "■ To Minors (Under 18 Years Old) ■",
        "このアプリを遊ぶときは、法定代理人（ご両親等）の許可をもらってください。": "When playing this application, please obtain permission from your legal guardian (parents, etc.).",
        "有料でアイテムを買うときは、必ず法定代理人（ご両親等）に許可をもらうか、一緒に買うようにしてください。": "When purchasing paid items, be sure to obtain permission from your legal guardian (parents, etc.) or purchase them together.",
        "アプリの利用方法（利用時間等）は、法定代理人（ご両親等）とよく相談して決めてください。": "Please thoroughly discuss and decide how to use the application (usage time, etc.) with your legal guardian (parents, etc.)."
    }
    ui_final.update(caution_texts)

    # Purge any remaining fake team credits that hijacked legal labels
    keys_to_clean = []
    for k, v in ui_final.items():
        if any(bad in v for bad in ["Priconne TL Team", "Cornelia", "Shinkirou", "Nonstopmop"]):
            keys_to_clean.append(k)
    for k in keys_to_clean:
        if k not in caution_texts:
            del ui_final[k]

    print(f"\n[*] Writing converted translations to: {dst_dir}")
    save_json(ui_path, ui_final)
    print(f"    [OK] Saved ui.json      ({len(ui_final):,} keys, {os.path.getsize(ui_path) / 1024 / 1024:.2f} MB)")
    
    save_json(master_path, master_final)
    print(f"    [OK] Saved master.json  ({len(master_final):,} keys, {os.path.getsize(master_path) / 1024 / 1024:.2f} MB)")
    
    save_json(story_path, story_final)
    print(f"    [OK] Saved story.json   ({len(story_final):,} keys, {os.path.getsize(story_path) / 1024 / 1024:.2f} MB)")

    if regex_list:
        with open(regex_path, "w", encoding="utf-8") as f:
            json.dump(regex_list, f, ensure_ascii=False, indent=2)
        print(f"    [OK] Saved regex_rules.json ({len(regex_list):,} rules)")

    print("\n========================================================")
    print(" CONVERSION SUCCESSFUL!")
    print(f" Total active translations ready: {len(ui_final) + len(master_final) + len(story_final):,} strings!")
    print(" In-game, press F1 -> 'Reload Translations' to apply immediately.")
    print("========================================================")

if __name__ == "__main__":
    main()
