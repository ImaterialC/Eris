from __future__ import annotations

import json
import zipfile
from pathlib import Path

from eris_compiler.contract_fixture import generate_contract_fixture
from eris_compiler.validator import validate_pack


REPO_ROOT = Path(__file__).resolve().parent.parent.parent
SCHEMA_PATH = REPO_ROOT / "docs" / "specs" / "eris-pack.schema.json"


def test_end_to_end_fixture_build_and_validator(tmp_path: Path) -> None:
    errors = generate_contract_fixture(tmp_path, schema_path=SCHEMA_PATH)
    assert errors == []

    pack_dir = tmp_path / "pack"
    manifest = json.loads((pack_dir / "eris-pack.json").read_text(encoding="utf-8"))
    assert manifest["schema_version"] == 1
    assert "core" in manifest["tiers"] and "textures" in manifest["tiers"]
    assert manifest["counts"]["fonts"] == 1  # Unity 2018 font skipped

    with zipfile.ZipFile(pack_dir / manifest["tiers"]["core"]["archive"], "r") as zf:
        names = zf.namelist()
        assert "eris-pack.json" in names
        assert "stories/index.json" in names
        assert not any(n.startswith("translations/") for n in names)


def test_validator_rejects_tampered_overflow_and_msprites(tmp_path: Path) -> None:
    assert generate_contract_fixture(tmp_path, schema_path=SCHEMA_PATH) == []
    pack_dir = tmp_path / "pack"
    manifest = json.loads((pack_dir / "eris-pack.json").read_text(encoding="utf-8"))

    # Tamper core.zip text_settings.json to re-introduce forbidden "overflow": "".
    core_zip = pack_dir / manifest["tiers"]["core"]["archive"]
    with zipfile.ZipFile(core_zip, "r") as src:
        entries = {n: src.read(n) for n in src.namelist()}
    ts = json.loads(entries["text_settings.json"].decode("utf-8"))
    ts["global"]["overflow"] = ""
    entries["text_settings.json"] = json.dumps(ts).encode("utf-8")
    with zipfile.ZipFile(core_zip, "w", compression=zipfile.ZIP_DEFLATED) as dst:
        for k, v in entries.items():
            dst.writestr(k, v)

    errors = validate_pack(pack_dir, schema_path=SCHEMA_PATH)
    assert any("SHA-256 mismatch" in e for e in errors)
    assert any("empty overflow string" in e for e in errors)
