package dev.imaterial.cornelia.eris.core.pack

import dev.imaterial.cornelia.eris.bridge.TextureDownload
import java.io.IOException
import org.junit.jupiter.api.Assertions.*
import org.junit.jupiter.api.Test

class TextureSyncTest {
    private val repo = "https://github.com/o/r"
    private val commit = "a".repeat(40)
    private val sha = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"
    private val path = "src/BepInEx/Translation/en/Texture/Event/104/button [AB].png"

    @Test fun scopedPlanKeepsDualSlotsAndRejectsOverlappingOwnership() {
        val row = """{"path":"$path","size_bytes":3,"sha256":"$sha","slots":["main","alpha"],
            "bundle_scope":"event_a","bundle_scopes":["event_a","event_b"],"scope_source":"event",
            "scope_mutable":false,"sig8":"${"a".repeat(512)}"}"""
        val raw = """{"schema_version":1,"upstream_repo":"$repo","upstream_commit":"$commit",
            "raw_host":"raw.githubusercontent.com","raw_prefix":"o/r/$commit/",
            "atlases":{},"textures":{"hint":$row},"alpha":{},"alpha_prefixes":[],
            "duplicates":{"button":[$row]},
            "scope_rules":{"revision":"$sha","defaults":["button","missing"],"blocked":["missing"]}}"""
        val plan = TextureSync.plan(raw, repo, commit, true, "pack")
        val scopes = requireNotNull(plan.scopes)
        assertEquals(1, plan.assets.size)
        assertEquals(2, scopes.count)
        assertEquals(setOf("hint"), scopes.hints)
        assertEquals(setOf("button", "hint"), scopes.available)
        assertEquals(setOf("missing"), scopes.blocked)
        assertThrows(IllegalArgumentException::class.java) {
            TextureSync.plan(raw.replace("[$row]", "[$row,$row]"), repo, commit, true, "pack")
        }
    }

    @Test fun atlasOnlyAndOfflinePlansDeduplicateContent() {
        val row = """{"path":"$path","size_bytes":3,"sha256":"$sha"}"""
        val other = row.replace(sha, "b".repeat(64))
        val raw = """{"schema_version":1,"upstream_repo":"$repo","upstream_commit":"$commit",
            "raw_host":"raw.githubusercontent.com","raw_prefix":"o/r/$commit/",
            "atlases":{"a":$row},"textures":{},"alpha":{"mask":$row},"duplicates":{"button":[$row,$other]}}"""
        assertEquals(1, TextureSync.plan(raw, repo, commit, false).assets.size)
        assertEquals(2, TextureSync.plan(raw, repo, commit, true).assets.size)
        assertThrows(IllegalArgumentException::class.java) {
            TextureSync.plan(raw, repo, "b".repeat(40), true)
        }
    }

    @Test fun rejectWrongDigestAndUnsafePathsBeforeDownload() {
        assertTrue(TextureDownload.valid("abc".byteInputStream(), sha, 3))
        assertFalse(TextureDownload.valid("abd".byteInputStream(), sha, 3))
        assertFalse(TextureDownload.valid("abc".byteInputStream(), sha, 2))
        val prefix = "o/r/$commit/"
        assertEquals("raw.githubusercontent.com", TextureDownload.url(prefix, path, sha, 3).host)
        assertThrows(IOException::class.java) { TextureDownload.url("o/r/main/", path, sha, 3) }
        assertThrows(IOException::class.java) { TextureDownload.url(prefix, path.replace("104", ".."), sha, 3) }
    }
}
