package dev.imaterial.cornelia.eris.core

import dev.imaterial.cornelia.eris.core.pack.GitHubReleaseClient
import dev.imaterial.cornelia.eris.core.pack.PackInstaller
import dev.imaterial.cornelia.eris.core.pack.PackManifestParser
import dev.imaterial.cornelia.eris.core.pack.PackProgress
import dev.imaterial.cornelia.eris.core.pack.PackProgressUnit
import dev.imaterial.cornelia.eris.core.pack.TierDownloader
import okhttp3.OkHttpClient
import okhttp3.Protocol
import okhttp3.Response
import okhttp3.ResponseBody.Companion.toResponseBody
import org.junit.jupiter.api.Assertions.assertEquals
import org.junit.jupiter.api.Assertions.assertFalse
import org.junit.jupiter.api.Assertions.assertTrue
import org.junit.jupiter.api.Test
import org.junit.jupiter.api.io.TempDir
import java.io.File
import java.security.MessageDigest
import java.util.zip.ZipEntry
import java.util.zip.ZipOutputStream

class PackManagerTest {

    @Test
    fun resolvesDirectZeroQuotaGitHubManifestUrls() {
        assertEquals(
            "https://github.com/ImaterialC/PriconneRe-TL/releases/latest/download/eris-pack.json",
            GitHubReleaseClient.resolveManifestUrl("ImaterialC/PriconneRe-TL"),
        )
        assertEquals(
            "https://github.com/ImaterialC/PriconneRe-TL/releases/latest/download/eris-pack.json",
            GitHubReleaseClient.resolveManifestUrl("https://github.com/ImaterialC/PriconneRe-TL"),
        )
        assertEquals(
            "https://example.org/custom/eris-pack.json",
            GitHubReleaseClient.resolveManifestUrl("https://example.org/custom/eris-pack.json"),
        )
    }

    @Test
    fun semverCompatibilityMatchesRuntime() {
        assertTrue(PackManifestParser.isRuntimeVersionCompatible("0.1.0", "0.1.0"))
        assertTrue(PackManifestParser.isRuntimeVersionCompatible("0.2.0", "0.1.5"))
        assertFalse(PackManifestParser.isRuntimeVersionCompatible("0.1.0", "0.2.0"))
    }

    @Test
    fun remoteUpdateDownloadsOnlyMissingTextures(@TempDir tmp: File) {
        val source = File(tmp, "pack").apply { mkdirs() }
        val target = File(tmp, "translations")
        createPackFixture(source, "test-en", "1.0.0",
            mapOf("master.json" to "{}"), mapOf("textures/logo.png" to "PNG"))
        PackInstaller.installFromLocalDir(source, target, "0.1.0")

        val requests = mutableListOf<String>()
        val client = OkHttpClient.Builder().addInterceptor { chain ->
            val name = chain.request().url.pathSegments.last()
            requests += name
            Response.Builder().request(chain.request()).protocol(Protocol.HTTP_1_1)
                .code(200).message("OK").body(File(source, name).readBytes().toResponseBody()).build()
        }.build()
        val progress = mutableListOf<PackProgress>()
        PackInstaller.installFromRemote(
            "https://example.org/eris-pack.json", target, File(tmp, "downloads"), "0.1.0",
            includeTextures = true, releaseClient = GitHubReleaseClient(client), downloader = TierDownloader(client),
            onProgress = { progress += it },
        )
        assertEquals(listOf("eris-pack.json", "eris-pack-en-textures.zip"), requests)
        val download = progress.last { it.detailUnit == PackProgressUnit.BYTES }
        assertEquals(File(source, requests.last()).length(), download.detailCurrent)
        assertEquals(4, progress.last().stageTotal)
        assertTrue(File(target, "textures/logo.png").isFile)
    }

    @Test
    fun installUpgradePrunesStaleAndTexturesOffCleansOrphans(@TempDir tmp: File) {
        val translationsDir = File(tmp, "translations")

        // v1 pack with core (master.json + stale.json) + textures (textures/Texture2D/logo.png)
        val packV1 = File(tmp, "pack-v1").apply { mkdirs() }
        createPackFixture(
            outDir = packV1,
            packId = "test-en",
            version = "1.0.0",
            coreFiles = mapOf(
                "master.json" to """{"a":{"1":{"0":"Hello"}}}""",
                "stale.json" to """{"old":true}""",
            ),
            textureFiles = mapOf(
                "textures/Texture2D/logo.png" to "PNG_V1_DATA",
            ),
        )

        val progress = mutableListOf<PackProgress>()
        val r1 = PackInstaller.installFromLocalDir(
            localPackDir = packV1,
            translationsDir = translationsDir,
            activeRuntimeVersion = "0.1.0",
            includeTextures = true,
            onProgress = { progress += it },
        )
        val stages = progress.groupBy { it.stageIndex }
        assertEquals((1..6).toList(), stages.keys.toList())
        assertTrue(progress.zipWithNext().all { (a, b) -> a.stageIndex <= b.stageIndex })
        for (index in 2..6) {
            val events = stages.getValue(index)
            assertTrue(events.all { it.stageTotal == 6 })
            assertTrue(events.zipWithNext().all { (a, b) -> a.detailCurrent <= b.detailCurrent })
            val end = events.last()
            assertEquals(if (index <= 3) PackProgressUnit.BYTES else PackProgressUnit.FILES, end.detailUnit)
            assertTrue(end.detailTotal > 0)
            assertEquals(end.detailTotal, end.detailCurrent)
        }
        assertEquals(listOf(1L, 2L), stages.getValue(4).map { it.detailCurrent }.filter { it > 0 })
        assertTrue(r1.coreUpdated)
        assertTrue(r1.texturesUpdated)
        assertTrue(File(translationsDir, "master.json").isFile)
        assertTrue(File(translationsDir, "stale.json").isFile)
        assertTrue(File(translationsDir, "textures/Texture2D/logo.png").isFile)
        // Outer eris-pack.json must retain 'tiers' (not overwritten by embedded manifest)
        val installedOuter = PackManifestParser.parseOuter(File(translationsDir, "eris-pack.json").readText())
        assertEquals("1.0.0", installedOuter.version)

        // Rechecking an unchanged pack should skip both archive reads and extractions.
        progress.clear()
        PackInstaller.installFromLocalDir(packV1, translationsDir, "0.1.0", includeTextures = true,
            onProgress = { progress += it })
        assertEquals(2, progress.last().stageTotal)
        assertEquals(2, progress.last().stageIndex)
        assertFalse(progress.any { it.detailUnit == PackProgressUnit.BYTES })

        // v2 pack removes stale.json and user turns Textures OFF -> orphaned texture must be pruned!
        val packV2 = File(tmp, "pack-v2").apply { mkdirs() }
        createPackFixture(
            outDir = packV2,
            packId = "test-en",
            version = "2.0.0",
            coreFiles = mapOf(
                "master.json" to """{"a":{"1":{"0":"Hello v2"}}}""",
            ),
            textureFiles = mapOf(
                "textures/Texture2D/logo.png" to "PNG_V2_DATA",
            ),
        )

        val r2 = PackInstaller.installFromLocalDir(
            localPackDir = packV2,
            translationsDir = translationsDir,
            activeRuntimeVersion = "0.1.0",
            includeTextures = false,
        )
        assertTrue(r2.coreUpdated)
        assertFalse(r2.texturesUpdated)
        assertTrue(File(translationsDir, "master.json").readText().contains("Hello v2"))
        assertFalse(File(translationsDir, "stale.json").exists(), "Stale core file must be pruned")
        assertFalse(
            File(translationsDir, "textures/Texture2D/logo.png").exists(),
            "Orphaned texture must be pruned when textures disabled",
        )
        assertFalse(File(translationsDir, "pack-checksums.textures.json").exists())
    }

    private fun createPackFixture(
        outDir: File,
        packId: String,
        version: String,
        coreFiles: Map<String, String>,
        textureFiles: Map<String, String>,
    ) {
        val coreZip = File(outDir, "eris-pack-en-core.zip")
        val coreChecksums = coreFiles.mapValues { sha256(it.value.toByteArray()) }
        val coreChecksumsJson = coreChecksums.entries.joinToString(",", "{", "}") { (k, v) -> "\"$k\":\"$v\"" }
        val embeddedManifest = """
            {
              "schema_version": 1,
              "id": "$packId",
              "name": "Test Pack",
              "language": "en",
              "version": "$version",
              "author": "Tester",
              "min_runtime_version": "0.1.0",
              "generated_at": "2026-12-25T00:00:00Z",
              "counts": {},
              "embedded": true,
              "checksums_file": "pack-checksums.core.json"
            }
        """.trimIndent()

        ZipOutputStream(coreZip.outputStream()).use { zos ->
            coreFiles.forEach { (name, content) ->
                zos.putNextEntry(ZipEntry(name))
                zos.write(content.toByteArray())
                zos.closeEntry()
            }
            zos.putNextEntry(ZipEntry("pack-checksums.core.json"))
            zos.write(coreChecksumsJson.toByteArray())
            zos.closeEntry()
            zos.putNextEntry(ZipEntry("eris-pack.json"))
            zos.write(embeddedManifest.toByteArray())
            zos.closeEntry()
        }

        val texZip = File(outDir, "eris-pack-en-textures.zip")
        val texChecksums = textureFiles.mapValues { sha256(it.value.toByteArray()) }
        val texChecksumsJson = texChecksums.entries.joinToString(",", "{", "}") { (k, v) -> "\"$k\":\"$v\"" }
        ZipOutputStream(texZip.outputStream()).use { zos ->
            textureFiles.forEach { (name, content) ->
                zos.putNextEntry(ZipEntry(name))
                zos.write(content.toByteArray())
                zos.closeEntry()
            }
            zos.putNextEntry(ZipEntry("pack-checksums.textures.json"))
            zos.write(texChecksumsJson.toByteArray())
            zos.closeEntry()
        }

        val outerManifest = """
            {
              "schema_version": 1,
              "id": "$packId",
              "name": "Test Pack",
              "language": "en",
              "version": "$version",
              "author": "Tester",
              "min_runtime_version": "0.1.0",
              "generated_at": "2026-12-25T00:00:00Z",
              "counts": {},
              "tiers": {
                "core": {
                  "archive": "${coreZip.name}",
                  "size_bytes": ${coreZip.length()},
                  "sha256": "${TierDownloader.sha256File(coreZip)}",
                  "required": true,
                  "file_count": ${coreFiles.size},
                  "checksums_file": "pack-checksums.core.json"
                },
                "textures": {
                  "archive": "${texZip.name}",
                  "size_bytes": ${texZip.length()},
                  "sha256": "${TierDownloader.sha256File(texZip)}",
                  "required": false,
                  "file_count": ${textureFiles.size},
                  "checksums_file": "pack-checksums.textures.json"
                }
              }
            }
        """.trimIndent()
        File(outDir, "eris-pack.json").writeText(outerManifest)
    }

    private fun sha256(bytes: ByteArray): String =
        MessageDigest.getInstance("SHA-256").digest(bytes).joinToString("") { "%02x".format(it) }
}
