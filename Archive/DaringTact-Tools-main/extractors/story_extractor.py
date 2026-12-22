import os
import re
import json
import base64
import struct
from pathlib import Path
from typing import List, Dict, Any, Tuple
import UnityPy

UnityPy.config.FALLBACK_UNITY_VERSION = '6000.0.0f1'

class StoryExtractor:
    def __init__(self, output_dir: Path):
        self.output_dir = output_dir

    @staticmethod
    def get_relative_path(story_id_str: str) -> Path:
        s = str(story_id_str)
        if len(s) >= 5:
            group = s[:2]
            chapter = s[:4]
            return Path(group) / chapter / f"storytimeline_{s}.json"
        elif len(s) >= 3:
            group = s[:2]
            return Path(group) / f"storytimeline_{s}.json"
        return Path(f"storytimeline_{s}.json")

    @staticmethod
    def normalize_story_text(text: str) -> str:
        if not text:
            return ""
        # 1. Convert literal backslash-n ("\n") into actual newline "\n"
        text = text.replace(r"\n", "\n")
        # 2. Normalize Windows CRLF and CR
        text = text.replace("\r\n", "\n").replace("\r", "\n")
        # 3. Collapse multiple consecutive newlines into at most a single "\n"
        text = re.sub(r'\n+', '\n', text)
        # 4. Strip leading and trailing newlines
        return text.strip('\n')

    def parse_story_binary(self, raw_bytes: bytes) -> Tuple[str, List[Dict[str, Any]]]:
        pos = 0
        file_size = len(raw_bytes)
        commands = []
        while pos < file_size:
            if pos + 2 > file_size:
                break
            cmd_num = struct.unpack('>h', raw_bytes[pos:pos+2])[0]
            pos += 2
            args = []
            while pos + 4 <= file_size:
                length = struct.unpack('>i', raw_bytes[pos:pos+4])[0]
                pos += 4
                if length == 0:
                    break
                arg_bytes = raw_bytes[pos:pos+length]
                pos += length
                b = bytearray(arg_bytes)
                for k in range(0, len(b), 3):
                    b[k] = 255 - b[k]
                try:
                    s = base64.b64decode(b).decode('utf-8')
                    args.append(s)
                except Exception:
                    args.append(arg_bytes.decode('utf-8', errors='ignore'))
            commands.append((cmd_num, args))

        title = ""
        pages: List[Dict[str, Any]] = []
        cur_speaker = ""
        cur_text = ""
        cur_choices: List[str] = []
        in_page = False

        def commit_page():
            nonlocal cur_speaker, cur_text, cur_choices, in_page
            clean_txt = self.normalize_story_text(cur_text)
            if clean_txt or cur_speaker or cur_choices:
                p: Dict[str, Any] = {
                    "name": cur_speaker,
                    "text": clean_txt
                }
                if cur_choices:
                    p["choice_data_list"] = [self.normalize_story_text(c) for c in cur_choices]
                    cur_choices.clear()
                pages.append(p)
            cur_speaker = ""
            cur_text = ""
            cur_choices = []
            in_page = False

        for cmd_num, args in commands:
            # 0: TITLE, 40: TITLE_TELOP
            if (cmd_num == 0 or cmd_num == 40) and args:
                if not title and args[0].strip():
                    title = self.normalize_story_text(args[0].strip())

            # 6: PRINT
            elif cmd_num == 6 and len(args) >= 2:
                spk = args[0]
                txt = args[1]

                if in_page and cur_speaker == spk:
                    if txt:
                        if not cur_text:
                            cur_text = txt
                        elif txt.startswith(cur_text):
                            cur_text = txt
                        elif not cur_text.startswith(txt):
                            cur_text += "\n" + txt
                else:
                    if in_page:
                        commit_page()

                    cur_speaker = spk
                    cur_text = txt
                    cur_choices = []
                    in_page = True

            # 11: CHOICE
            elif cmd_num == 11 and args:
                cur_choices.append(args[0])

            # 10: TOUCH, 104: TOUCH_TO_START
            elif cmd_num == 10 or cmd_num == 104:
                if in_page:
                    commit_page()

        if in_page:
            commit_page()

        return title, pages

    def extract_bundle(self, bundle_path: Path, story_id_str: str) -> bool:
        try:
            env = UnityPy.load(str(bundle_path))
            for obj in env.objects:
                if obj.type.name == 'TextAsset':
                    data = obj.read()
                    script_bytes = bytes(data.script)
                    if not script_bytes:
                        continue

                    title, blocks = self.parse_story_binary(script_bytes)
                    if not blocks:
                        continue

                    int_story_id = int(story_id_str) if story_id_str.isdigit() else 0

                    timeline_data: Dict[str, Any] = {}
                    if title:
                        timeline_data["title"] = title
                    elif int_story_id != 0:
                        timeline_data["story_id"] = int_story_id

                    timeline_data["text_block_list"] = blocks

                    # Determine target output path
                    rel_path = self.get_relative_path(story_id_str)
                    target_file = self.output_dir / rel_path
                    target_file.parent.mkdir(parents=True, exist_ok=True)

                    with open(target_file, 'w', encoding='utf-8') as f:
                        json.dump(timeline_data, f, ensure_ascii=False, indent=2)

                    return True
        except Exception:
            return False

        return False
