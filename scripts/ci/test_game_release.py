"""Offline tests for APKPure selection, signer checks and the rolling game feed."""

import tempfile
import unittest
import zipfile
from unittest.mock import patch
from pathlib import Path

import build_game_manifest as release
import fetch_priconne_jp as stock


class GameReleaseTest(unittest.TestCase):
    def test_latest_valid_asset(self):
        def row(code, **changes):
            return dict(version_name="12.10.0", version_code=code, package_name=stock.PACKAGE,
                        asset={"size": "163643024", "type": "XAPK",
                               "url": "https://data.winudf.com/XAPK/stock", **changes})

        bad = [row(340, size=0), row(339, type="ZIP"), row(338, url="https://example.org/"),
               {**row(337), "package_name": "other"}, None]
        self.assertEqual(330, stock.select_asset({"version_list": bad + [row("330"), row(327)]})["code"])
        with self.assertRaises(ValueError):
            stock.select_asset({"version_list": bad})

    def test_require_apk_signer_not_source_stamp(self):
        scheme = "Verified using v2 scheme (APK Signature Scheme v2): true\n"
        cert = f"Signer #1 certificate SHA-256 digest: {stock.CYGAMES}\n"
        stamp = f"Source Stamp Signer certificate SHA-256 digest: {stock.CYGAMES}\n"
        stock.validate_signer(scheme + cert + stamp, stock.CYGAMES)
        for bad in (cert, scheme + stamp, scheme + cert * 2,
                    scheme + cert.replace(stock.CYGAMES, "a" * 64) + stamp):
            with self.assertRaises(ValueError):
                stock.validate_signer(bad, stock.CYGAMES)

    def test_missing_or_duplicate_abi_never_reaches_patcher(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            archive = root / "game.xapk"
            with zipfile.ZipFile(archive, "w") as outer:
                outer.writestr("base.apk", b"base")
                outer.writestr("arm.apk", b"arm")
            for i, second in enumerate([("config.en", False), ("", False), ("config.arm64_v8a", True)]):
                dest = root / str(i)
                dest.mkdir()
                with patch.object(stock, "inspect_apk", side_effect=[("", False), second]):
                    if i < 2:
                        with self.assertRaises(ValueError):
                            stock.verify_archive(archive, dest, 330, "12.10.0")
                    else:
                        self.assertEqual(2, len(stock.verify_archive(archive, dest, 330, "12.10.0")))

    def test_revision_skip_continuity_and_grace(self):
        with tempfile.TemporaryDirectory() as tmp:
            payload = Path(tmp) / "file"
            payload.write_bytes(b"fixture")
            pin = "a" * 64

            def create(previous=None, signer=pin):
                return release.build(330, "12.10.0", "0.1.0", payload, payload, signer, payload, previous)

            first = create()
            prior = create(first)
            current = create(prior)
            digest = stock.sha256(payload)
            self.assertTrue(stock.unchanged(first, 330, digest, digest))
            for args in [(331, digest, digest), (330, "x", digest), (330, digest, "y")]:
                self.assertFalse(stock.unchanged(first, *args))
            with self.assertRaises(ValueError):
                stock.unchanged(first, 329, digest, digest)
            with self.assertRaises(ValueError):
                create(first, "b" * 64)
            with self.assertRaises(ValueError):
                release.validate({**current, "xapk": first["xapk"]}, pin)
            names = [m["xapk"]["asset"] for m in (first, prior, current)]
            self.assertEqual("eris-priconne-jp-12.10.0-r3.xapk", names[-1])
            self.assertEqual([names[0]], release.stale_game_assets(
                names + ["eris-app-senbei-1.apk", "eris-game.json", "unrelated.xapk"], current, prior))


if __name__ == "__main__":
    unittest.main()
