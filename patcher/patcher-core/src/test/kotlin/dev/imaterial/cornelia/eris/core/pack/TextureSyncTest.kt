package dev.imaterial.cornelia.eris.core.pack

import dev.imaterial.cornelia.eris.bridge.TextureDownload
import java.io.*
import java.security.MessageDigest
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicInteger
import java.util.zip.*
import kotlinx.coroutines.*
import okhttp3.HttpUrl.Companion.toHttpUrl
import org.junit.jupiter.api.io.TempDir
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

    @TempDir lateinit var dir: File
    private val prefix = "o/r/$commit/"

    private fun asset(text: String) = TextureSync.Asset(
        "src/BepInEx/Translation/en/Texture/$text.png",
        MessageDigest.getInstance("SHA-256").digest(text.toByteArray()).toHexString(), text.length,
    )

    @Test fun allCachedReturnsBeforeChoiceOrStaging() = runBlocking {
        val manifest = PackManifest(schemaVersion = 1, id = "pack", name = "Fixture", language = "en",
            version = "1", author = "Fixture", upstreamRepo = repo, upstreamCommit = commit,
            minRuntimeVersion = "0.1.0", generatedAt = "", counts = PackCounts())
        val raw = """{"schema_version":1,"upstream_repo":"$repo","upstream_commit":"$commit",
            "raw_host":"raw.githubusercontent.com","raw_prefix":"$prefix",
            "atlases":{"a":{"path":"$path","size_bytes":3,"sha256":"$sha"}},
            "textures":{},"alpha":{},"duplicates":{}}""".toByteArray()
        val expected = MessageDigest.getInstance("SHA-256").digest(raw).toHexString()
        val count = TextureSync.sync(manifest, raw, expected, true, File(dir, "cache"), dir,
            existing = { "abc".byteInputStream() }, publish = { error("unexpected publish") },
            choose = { error("unexpected dialog") }, progress = {})
        assertEquals(0, count)
        assertTrue(dir.listFiles()!!.isEmpty())
    }

    @Test fun preScanCountsCorruptCacheAndThresholdUsesMissingOnly() = runBlocking {
        val assets = (0..1001).map { asset(it.toString()) }
        val plan = TextureSync.Plan(prefix, assets)
        val summary = TextureSync.inspectMissing(plan, {
            when (it) {
                assets[0].sha + ".png" -> "0".byteInputStream()
                assets[1].sha + ".png" -> "x".byteInputStream()
                else -> null
            }
        }) {}
        assertEquals(1001, summary.missingAssets.size)
        assertEquals(assets.drop(1).sumOf { it.size.toLong() }, summary.missingBytes)
        assertTrue(summary.needsChoice(true))
        assertFalse(summary.needsChoice(false))
        assertFalse(summary.copy(missingAssets = assets.take(1000)).needsChoice(true))
        val offer = TextureSync.BulkOffer(1001, 10000, "PriconneTL_1.zip", 999, 0)
        val required = 10999L + (150L shl 20)
        assertFalse(offer.copy(availableBytes = required - 1).canDownload)
        assertTrue(offer.copy(availableBytes = required).canDownload)
        assertFalse(offer.copy(filename = null, availableBytes = Long.MAX_VALUE).canDownload)
    }

    private fun zipBytes(): ByteArray {
        val bytes = ByteArrayOutputStream()
        ZipOutputStream(bytes).use { zip ->
            fun add(name: String, text: String) {
                zip.putNextEntry(ZipEntry(name))
                zip.write(text.toByteArray())
                zip.closeEntry()
            }
            add("clutter.png", "wrong size")
            add("same.txt", "def")
            add("ForAMD\\bad.PNG", "def")
            add("BepInEx/Translation/en/ForAMD/a.jpg", "def")
            add("BepInEx/Translation/en/Texture/old.png", "xxx")
            add("BepInEx/Translation/en/Texture/moved.JPEG", "abc")
            add("duplicate.png", "abc")
            add("../escape.png", "ghi")
        }
        return bytes.toByteArray()
    }

    @Test fun sizeFilterSkipsInflationAndOnlyVerifiedContentIsPublished() = runBlocking {
        val source = File(dir, "fixture.zip").apply { writeBytes(zipBytes()) }
        val staged = File(dir, "stage")
        val seen = mutableListOf<String>()
        val writes = mutableListOf<String>()
        val remaining = listOf(asset("abc"), asset("def"), asset("ghi")).associateBy { it.sha }.toMutableMap()
        val dest = TextureSync.Destination(dir) {
            assertEquals(asset(it.readText()).sha + ".png", it.name)
            writes += it.readText()
        }
        object : ZipFile(source) {
            override fun getInputStream(entry: ZipEntry): InputStream {
                seen += entry.name
                return super.getInputStream(entry)
            }
        }.use { TextureSync.seedEntries(it, staged, remaining, dest) {} }
        assertEquals(listOf("abc", "ghi"), writes)
        assertEquals(setOf(asset("def").sha), remaining.keys)
        assertEquals(listOf("old.png", "moved.JPEG", "duplicate.png", "escape.png"),
            seen.map { it.substringAfterLast('/') })
        assertFalse(File(dir.parentFile, "escape.png").exists())
    }

    @Test fun originalZipCleanupOnSuccessAndFailure() = runBlocking {
        val scratch = File(dir, "texture_sync").apply { mkdir() }
        val dest = File(dir, "cache").apply { mkdir() }
        for (bytes in listOf("bad zip".toByteArray(), zipBytes())) {
            val archive = PriconneReleaseArchive(textureClient { it.reply(200, bytes) })
            val release = PriconneReleaseArchive.Asset("v1",
                "https://github.com/o/r/releases/download/v1/PriconneTL_v1.zip".toHttpUrl(), bytes.size.toLong())
            val remaining = mutableMapOf(sha to asset("abc"))
            TextureSync.seed(archive, release, scratch, remaining, TextureSync.Destination(dest, null)) {}
            assertEquals(bytes.size > 7, remaining.isEmpty())
            assertTrue(scratch.listFiles()!!.isEmpty())
        }
        assertEquals("abc", File(dest, "$sha.png").readText())
        listOf("priconne-release-old.zip", "priconne-release-old.zip.part", "keep.zip").forEach {
            File(scratch, it).createNewFile()
        }
        TextureSync.cleanupStaleUpdates(dir)
        assertEquals(listOf("keep.zip"), scratch.list()!!.toList())
    }

    @Test fun fiveNetworkWorkersAndSerializedProviderWrites() = runBlocking {
        val barrier = CountDownLatch(5)
        val active = AtomicInteger()
        val peak = AtomicInteger()
        val publishing = AtomicBoolean()
        val writes = mutableSetOf<String>()
        val assets = (1..15).map { asset(it.toString()) }
        val client = textureClient { req ->
            assertEquals("raw.githubusercontent.com", req.url.host)
            val count = active.incrementAndGet()
            peak.updateAndGet { maxOf(it, count) }
            barrier.countDown()
            assertTrue(barrier.await(5, TimeUnit.SECONDS))
            active.decrementAndGet()
            req.reply(200, req.url.pathSegments.last().removeSuffix(".png").toByteArray())
        }
        val destination = TextureSync.Destination(dir) {
            assertTrue(publishing.compareAndSet(false, true))
            Thread.sleep(5)
            assertTrue(writes.add(it.name))
            publishing.set(false)
        }
        TextureSync.delta(client, prefix, assets, dir, destination, 0, {})
        assertEquals(5, peak.get())
        assertEquals(assets.map { it.sha + ".png" }.toSet(), writes)
        assertTrue(dir.listFiles()!!.isEmpty())
    }

    @Test fun transientBackoffAndPermanentFailures() = runBlocking {
        val delays = mutableListOf<Long>()
        var calls = 0
        val client = textureClient { req ->
            when (++calls) {
                1 -> req.reply(429)
                2 -> req.reply(503)
                else -> req.reply(200, "abc".toByteArray())
            }
        }
        val destination = TextureSync.Destination(dir, null)
        TextureSync.delta(client, prefix, listOf(asset("abc")), dir, destination, 0, {}) { delays += it }
        assertEquals(listOf(500L, 1500L), delays)
        assertEquals("abc", File(dir, "$sha.png").readText())
        for (code in listOf(404, 200)) {
            val bad = textureClient { it.reply(code, "xxx".toByteArray()) }
            val result = runCatching {
                TextureSync.delta(bad, prefix, listOf(asset("abc")), dir, destination, 0, {}) { error("retry") }
            }
            assertTrue(result.exceptionOrNull() is IOException)
            assertEquals("abc", File(dir, "$sha.png").readText())
        }
    }

    @Test fun breakerStopsSchedulingAndCancellationCleansWorkers() = runBlocking {
        val calls = AtomicInteger()
        val offline = textureClient { calls.incrementAndGet(); throw IOException("offline") }
        val destination = TextureSync.Destination(dir, null)
        val assets = (1..100).map { asset(it.toString()) }
        val failure = runCatching {
            TextureSync.delta(offline, prefix, assets, dir, destination, 2, {}) {}
        }.exceptionOrNull()
        assertTrue(failure is IOException && "2 downloaded, 100 remaining" in failure.message.orEmpty())
        assertTrue(calls.get() in 15..19)
        val waiting = CompletableDeferred<Unit>()
        val job = launch {
            TextureSync.delta(offline, prefix, assets, dir, destination, 0, {}) {
                waiting.complete(Unit)
                awaitCancellation()
            }
        }
        withTimeout(5000) { waiting.await() }
        job.cancelAndJoin()
        assertTrue(job.isCancelled)
        assertTrue(dir.listFiles()!!.isEmpty())
    }
}
