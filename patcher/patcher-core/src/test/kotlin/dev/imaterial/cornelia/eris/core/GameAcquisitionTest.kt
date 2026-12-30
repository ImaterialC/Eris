package dev.imaterial.cornelia.eris.core

import dev.imaterial.cornelia.eris.core.apk.InputSplitDetector.PRICONNE_JP_PACKAGE
import dev.imaterial.cornelia.eris.core.release.ErisGameRelease
import dev.imaterial.cornelia.eris.core.source.ApkPureClient
import org.junit.jupiter.api.Assertions.assertEquals
import org.junit.jupiter.api.Assertions.assertThrows
import org.junit.jupiter.api.Test

class GameAcquisitionTest {
    @Test fun highestValidAssetAcceptsDecimalStrings() {
        val url = "https://data.winudf.com/XAPK/game"
        val item = """{"package_name":"$PRICONNE_JP_PACKAGE","version_code":"330","version_name":"12.10.0",
            "asset":{"type":"XAPK","url":"$url","size":"163643024"}}"""
        val newer = item.replace("330", "331")
        val older = item.replace("\"330\"", "327").replace("\"163643024\"", "1")
        val invalid = listOf(newer.replace(PRICONNE_JP_PACKAGE, "other"), newer.replace("https:", "http:"),
            newer.replace("163643024", "0"), newer.replace("XAPK", "ZIP"), newer.replace("winudf.com", "example.org"))
        fun parse(rows: List<String>) = ApkPureClient.parse("""{"retcode":0,"version_list":[${rows.joinToString()}]}""")
        assertEquals(ApkPureClient.Asset(330, "12.10.0", 163643024, url), parse(invalid + item + older))
        assertEquals(327L, parse(listOf(older)).code)
        assertThrows(IllegalStateException::class.java) { parse(invalid) }
    }

    @Test fun releaseRequiresLocalPinAndStampedAsset() {
        val pin = "a".repeat(64)
        val raw = """{"schema_version":1,"package_name":"$PRICONNE_JP_PACKAGE","game_version_name":"12.10.0",
            "game_version_code":330,"build_revision":4,"runtime_version":"0.1.0","runtime_sha256":"$pin",
            "bridge_dex_sha256":"$pin","signer_sha256":"$pin","storage_mode":"android_media",
            "xapk":{"asset":"eris-priconne-jp-12.10.0-r4.xapk","size_bytes":42,"sha256":"$pin"}}"""
        assertEquals(4L, ErisGameRelease.parse(raw, pin).revision)
        for (wrong in listOf("", "b".repeat(64))) {
            assertThrows(IllegalArgumentException::class.java) { ErisGameRelease.parse(raw, wrong) }
        }
        for (bad in listOf(raw.replace("r4.xapk", "r5.xapk"), raw.replace("android_media", "internal"),
            raw.replace(":42", ":0"), raw.replace(PRICONNE_JP_PACKAGE, "other"), raw.replaceFirst(pin, "bad"))) {
            assertThrows(IllegalArgumentException::class.java) { ErisGameRelease.parse(bad, pin) }
        }
    }
}
