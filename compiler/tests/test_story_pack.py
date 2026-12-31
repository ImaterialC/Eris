import hashlib
import json
import struct
import zipfile
from pathlib import Path

import pytest

from eris_compiler.builders.stories import write_story_pack
from eris_compiler.contract_fixture import generate_contract_fixture
from eris_compiler.validator import _validate_story_pack


def test_packed_contract_preserves_loose_payload(tmp_path: Path) -> None:
    schema = Path(__file__).resolve().parents[2] / "docs/specs/eris-pack.schema.json"
    assert generate_contract_fixture(tmp_path / "loose", schema) == []
    assert generate_contract_fixture(tmp_path / "packed", schema, "pack") == []

    def manifest_for(mode):
        return json.loads((tmp_path / mode / "pack/eris-pack.json").read_bytes())

    loose, packed = manifest_for("loose"), manifest_for("packed")
    assert loose["counts"]["stories"] == packed["counts"]["stories"] == 1
    assert "story_timelines_pack" not in loose["capabilities"]
    with zipfile.ZipFile(tmp_path / "loose/pack" / loose["tiers"]["core"]["archive"]) as core:
        wildcard = json.loads(core.read("ui_paths.json"))["*"]
        fallback = json.loads(core.read("story.json"))
        assert wildcard["こんにちは"] == "Hello!"
        assert wildcard["やばいですね☆"] == "That's crazy!"
        assert wildcard.keys().isdisjoint(fallback)
        filename = json.loads(core.read("stories/index.json"))["1001001"]
        payload = core.read("stories/" + filename)
        assert "stories/timelines.pack" not in core.namelist()

    with zipfile.ZipFile(tmp_path / "packed/pack" / packed["tiers"]["core"]["archive"]) as core:
        assert json.loads(core.read("ui_paths.json"))["*"] == wildcard
        assert json.loads(core.read("story.json")) == fallback
        assert core.read("stories/index.json") == b"{}"
        assert "stories/" + filename not in core.namelist()
        raw = core.read("stories/timelines.pack")
        digest = hashlib.sha256(raw).hexdigest()
        assert packed["capabilities"]["story_timelines_pack"] is True
        assert packed["capabilities"]["story_timelines_sha256"] == digest
        assert json.loads(core.read("pack-checksums.core.json"))["stories/timelines.pack"] == digest
        assert raw == struct.pack("<8sIIIIiIQ", b"ERISST01", 1, 1, 0, 0, 1001001, len(payload), 40) + payload


def test_sorted_directory_and_corruption(tmp_path: Path) -> None:
    dest = tmp_path / "timelines.pack"
    records = {i: f'{{"story_id":{i},"text_block_list":[]}}'.encode() for i in (42, 7)}
    write_story_pack(dest, records)
    raw = dest.read_bytes()
    write_story_pack(dest, dict(reversed(list(records.items()))))
    assert raw == dest.read_bytes()
    assert struct.unpack_from("<iIQ", raw, 24) == (7, len(records[7]), 56)
    assert struct.unpack_from("<iIQ", raw, 40) == (42, len(records[42]), 56 + len(records[7]))
    errors = []
    _validate_story_pack(raw, 2, errors)
    assert not errors
    for pos, value in ((0, 0), (8, 2), (12, 3), (16, 1), (20, 1), (24, -1),
                       (28, 0), (28, 2**24 + 1), (32, 55), (40, 7), (40, 6), (52, -1)):
        bad = bytearray(raw)
        struct.pack_into("<i", bad, pos, value)
        with pytest.raises(ValueError):
            _validate_story_pack(bytes(bad), 2, [])
    for bad in (raw[:23], raw[:55], raw[:-1], raw + b"x"):
        with pytest.raises(ValueError):
            _validate_story_pack(bad, 2, [])


@pytest.mark.parametrize("field,value", [
    ("story_id", 8), ("trans_name", False), ("trans_text", "$1"), ("choice_data_list", [42]),
])
def test_packed_timeline_validation(tmp_path: Path, field, value) -> None:
    block = {"trans_name": "", "trans_text": "Hello"}
    timeline = {"story_id": 7, "text_block_list": [block]}
    (timeline if field == "story_id" else block)[field] = value
    dest = tmp_path / "timelines.pack"
    write_story_pack(dest, {7: json.dumps(timeline).encode()})
    errors = []
    _validate_story_pack(dest.read_bytes(), 1, errors)
    assert any(field in message for message in errors)
