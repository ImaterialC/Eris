package dev.imaterial.cornelia.eris.core

import dev.imaterial.cornelia.eris.core.pack.GitHubReleaseClient
import dev.imaterial.cornelia.eris.core.pack.PackInstaller
import dev.imaterial.cornelia.eris.core.pack.PackManifestParser
import dev.imaterial.cornelia.eris.core.pack.TierDownloader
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

        val r1 = PackInstaller.installFromLocalDir(
            localPackDir = packV1,
            translationsDir = translationsDir,
            activeRuntimeVersion = "0.1.0",
            includeTextures = true,
        )
        assertTrue(r1.coreUpdated)
        assertTrue(r1.texturesUpdated)
        assertTrue(File(translationsDir, "master.json").isFile)
        assertTrue(File(translationsDir, "stale.json").isFile)
        assertTrue(File(translationsDir, "textures/Texture2D/logo.png").isFile)
        // Outer eris-pack.json must retain 'tiers' (not overwritten by embedded manifest)
        val installedOuter = PackManifestParser.parseOuter(File(translationsDir, "eris-pack.json").readText())
        assertEquals("1.0.0", installedOuter.version)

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
