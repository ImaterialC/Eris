package dev.imaterial.cornelia.eris.core.pack

import dev.imaterial.cornelia.eris.core.apk.ZipSafeExtractor
import kotlinx.serialization.encodeToString
import java.io.BufferedOutputStream
import java.io.File
import java.io.FileOutputStream
import java.io.IOException
import java.security.MessageDigest
import java.util.zip.ZipFile

/**
 * Atomic, ZIP-Slip-safe Eris Schema v1 Translation Pack Installer.
 *
 * Key invariants enforced:
 * 1. Validates `schema_version == 1` and `min_runtime_version <= activeRuntimeVersion`.
 * 2. Orphan texture cleanup: prunes `pack-checksums.textures.json` whenever `pack.id` changes,
 *    `includeTextures == false`, or the new pack omits `tiers.textures`.
 * 3. Embedded `eris-pack.json` inside `core.zip` is validated in memory and NEVER overwrites
 *    the authoritative outer `eris-pack.json` mid-install.
 * 4. Every extracted file is written to `<dest>.eris.tmp` and atomically renamed (safe against
 *    truncating open mmaps).
 * 5. Outer `eris-pack.json` and `installed-state.json` are committed atomically LAST.
 */
object PackInstaller {
    const val OUTER_MANIFEST_NAME = "eris-pack.json"
    const val INSTALLED_STATE_NAME = "installed-state.json"
    const val DEFAULT_TEXTURES_CHECKSUMS = "pack-checksums.textures.json"

    data class InstallResult(
        val packId: String,
        val version: String,
        val coreUpdated: Boolean,
        val texturesUpdated: Boolean,
        val filesExtracted: Int,
        val filesPruned: Int,
    )

    fun readInstalledState(translationsDir: File): InstalledPackState? {
        val file = File(translationsDir, INSTALLED_STATE_NAME)
        if (!file.isFile) return null
        return runCatching {
            PackManifestParser.json.decodeFromString<InstalledPackState>(file.readText(Charsets.UTF_8))
        }.getOrNull()
    }

    fun installFromRemote(
        repoOrManifestUrl: String,
        translationsDir: File,
        workDir: File,
        activeRuntimeVersion: String,
        includeTextures: Boolean = false,
        forceReinstall: Boolean = false,
        bearerToken: String? = null,
        releaseClient: GitHubReleaseClient = GitHubReleaseClient(),
        downloader: TierDownloader = TierDownloader(),
        logger: (String) -> Unit = {},
    ): InstallResult {
        val remote = releaseClient.fetchLatestManifest(repoOrManifestUrl, bearerToken)
        val manifest = remote.manifest
        val tiers = requireNotNull(manifest.tiers) { "Remote eris-pack.json missing 'tiers'" }

        val priorState = readInstalledState(translationsDir)
        val samePack = priorState?.packId == manifest.id

        val needCore = forceReinstall || !samePack || priorState?.coreSha256 != tiers.core.sha256
        val texTier = if (includeTextures) tiers.textures else null
        val needTextures = texTier != null &&
            (forceReinstall || !samePack || priorState?.texturesSha256 != texTier.sha256)

        workDir.mkdirs()
        val coreZip = if (needCore) {
            val dest = File(workDir, tiers.core.archive)
            logger("Downloading core tier ${tiers.core.archive} (${tiers.core.sizeBytes / 1024} KB)...")
            downloader.downloadVerified(remote.tierUrl(tiers.core.archive), tiers.core, dest, bearerToken)
        } else null

        val texZip = if (needTextures && texTier != null) {
            val dest = File(workDir, texTier.archive)
            logger("Downloading textures tier ${texTier.archive} (${texTier.sizeBytes / (1024 * 1024)} MB)...")
            downloader.downloadVerified(remote.tierUrl(texTier.archive), texTier, dest, bearerToken)
        } else null

        return try {
            applyVerifiedPack(
                manifest = manifest,
                rawOuterManifestJson = remote.rawManifestJson,
                repoUrl = repoOrManifestUrl,
                coreZip = coreZip,
                texturesZip = texZip,
                translationsDir = translationsDir,
                activeRuntimeVersion = activeRuntimeVersion,
                includeTextures = includeTextures,
                logger = logger,
            )
        } finally {
            coreZip?.delete()
            texZip?.delete()
        }
    }

    /**
     * Installs a pack from a local directory containing `eris-pack.json` and the tier ZIPs
     * (e.g., Phase 2 `eris-compile` / `contract_fixture` output or user-imported local pack).
     */
    fun installFromLocalDir(
        localPackDir: File,
        translationsDir: File,
        activeRuntimeVersion: String,
        includeTextures: Boolean = false,
        forceReinstall: Boolean = false,
        logger: (String) -> Unit = {},
    ): InstallResult {
        val manifestFile = File(localPackDir, OUTER_MANIFEST_NAME)
        require(manifestFile.isFile) { "Missing $OUTER_MANIFEST_NAME in ${localPackDir.absolutePath}" }

        val rawOuter = manifestFile.readText(Charsets.UTF_8)
        val manifest = PackManifestParser.parseOuter(rawOuter)
        val tiers = requireNotNull(manifest.tiers)

        val priorState = readInstalledState(translationsDir)
        val samePack = priorState?.packId == manifest.id

        val needCore = forceReinstall || !samePack || priorState?.coreSha256 != tiers.core.sha256
        val coreZip = if (needCore) {
            File(localPackDir, tiers.core.archive).also {
                TierDownloader.verifyLocalFile(it, tiers.core.sizeBytes, tiers.core.sha256)
            }
        } else null

        val texTier = if (includeTextures) tiers.textures else null
        val needTextures = texTier != null &&
            (forceReinstall || !samePack || priorState?.texturesSha256 != texTier.sha256)
        val texZip = if (needTextures && texTier != null) {
            File(localPackDir, texTier.archive).also {
                TierDownloader.verifyLocalFile(it, texTier.sizeBytes, texTier.sha256)
            }
        } else null

        return applyVerifiedPack(
            manifest = manifest,
            rawOuterManifestJson = rawOuter,
            repoUrl = "local://${localPackDir.canonicalPath}",
            coreZip = coreZip,
            texturesZip = texZip,
            translationsDir = translationsDir,
            activeRuntimeVersion = activeRuntimeVersion,
            includeTextures = includeTextures,
            logger = logger,
        )
    }

    private fun applyVerifiedPack(
        manifest: PackManifest,
        rawOuterManifestJson: String,
        repoUrl: String?,
        coreZip: File?,
        texturesZip: File?,
        translationsDir: File,
        activeRuntimeVersion: String,
        includeTextures: Boolean,
        logger: (String) -> Unit,
    ): InstallResult {
        require(PackManifestParser.isRuntimeVersionCompatible(activeRuntimeVersion, manifest.minRuntimeVersion)) {
            "Pack '${manifest.name}' requires liberis.so >= ${manifest.minRuntimeVersion} (installed: $activeRuntimeVersion)"
        }
        val tiers = requireNotNull(manifest.tiers) { "Outer manifest missing 'tiers'" }
        if (!translationsDir.exists() && !translationsDir.mkdirs()) {
            throw IOException("Failed to create translations directory: ${translationsDir.absolutePath}")
        }

        val priorState = readInstalledState(translationsDir)
        val switchingPack = priorState != null && priorState.packId != manifest.id
        var totalExtracted = 0
        var totalPruned = 0

        // 1. Orphan texture cleanup when switching pack IDs, disabling textures, or new pack has no textures tier.
        val wantTextures = includeTextures && tiers.textures != null
        val existingTexChecksumsFile = File(translationsDir, tiers.textures?.checksumsFile ?: DEFAULT_TEXTURES_CHECKSUMS)
        if ((!wantTextures || switchingPack) && existingTexChecksumsFile.isFile) {
            val oldTex = ChecksumPruner.readChecksumsFile(existingTexChecksumsFile)
            val pruned = ChecksumPruner.pruneStaleFiles(translationsDir, oldTex, emptyMap())
            existingTexChecksumsFile.delete()
            totalPruned += pruned.size
            logger("Cleaned up ${pruned.size} orphaned texture file(s)")
        }

        // 2. Apply core tier if changed.
        if (coreZip != null) {
            val stats = extractAndPruneTier(
                tierZip = coreZip,
                tier = tiers.core,
                isCoreTier = true,
                translationsDir = translationsDir,
                logger = logger,
            )
            totalExtracted += stats.first
            totalPruned += stats.second
        }

        // 3. Apply textures tier if opted in & changed.
        if (wantTextures && texturesZip != null && tiers.textures != null) {
            val stats = extractAndPruneTier(
                tierZip = texturesZip,
                tier = tiers.textures,
                isCoreTier = false,
                translationsDir = translationsDir,
                logger = logger,
            )
            totalExtracted += stats.first
            totalPruned += stats.second
        }

        // 4. Atomic commit: write outer eris-pack.json LAST, then installed-state.json.
        writeTextAtomically(File(translationsDir, OUTER_MANIFEST_NAME), rawOuterManifestJson)
        val newState = InstalledPackState(
            repoUrl = repoUrl,
            packId = manifest.id,
            version = manifest.version,
            coreSha256 = tiers.core.sha256,
            texturesSha256 = if (wantTextures) tiers.textures?.sha256 else null,
            texturesEnabled = wantTextures,
        )
        writeTextAtomically(
            File(translationsDir, INSTALLED_STATE_NAME),
            PackManifestParser.json.encodeToString(newState),
        )

        return InstallResult(
            packId = manifest.id,
            version = manifest.version,
            coreUpdated = coreZip != null,
            texturesUpdated = wantTextures && texturesZip != null,
            filesExtracted = totalExtracted,
            filesPruned = totalPruned,
        )
    }

    private fun extractAndPruneTier(
        tierZip: File,
        tier: TierDescriptor,
        isCoreTier: Boolean,
        translationsDir: File,
        logger: (String) -> Unit,
    ): Pair<Int, Int> {
        val checksumsName = ZipSafeExtractor.normalizeZipPath(tier.checksumsFile)
        val checksumsDest = ZipSafeExtractor.resolveSafeChild(translationsDir, checksumsName)
        val previousChecksums = ChecksumPruner.readChecksumsFile(checksumsDest)

        var extractedCount = 0
        val newChecksumsRaw: String
        val newChecksums: Map<String, String>

        ZipFile(tierZip).use { zf ->
            // Validate embedded eris-pack.json in memory for core tier without touching disk outer manifest.
            if (isCoreTier) {
                val embeddedEntry = zf.getEntry(OUTER_MANIFEST_NAME)
                    ?: throw IOException("Core tier ZIP is missing embedded $OUTER_MANIFEST_NAME")
                val embeddedJson = zf.getInputStream(embeddedEntry).bufferedReader(Charsets.UTF_8).readText()
                PackManifestParser.parseEmbedded(embeddedJson)
            }

            val checksumsEntry = zf.getEntry(checksumsName)
                ?: throw IOException("Tier ZIP '${tierZip.name}' is missing '$checksumsName'")
            newChecksumsRaw = zf.getInputStream(checksumsEntry).bufferedReader(Charsets.UTF_8).readText()
            newChecksums = ChecksumPruner.parseChecksums(newChecksumsRaw)

            val buffer = ByteArray(128 * 1024)
            val entries = zf.entries()
            while (entries.hasMoreElements()) {
                val entry = entries.nextElement()
                if (entry.isDirectory) continue
                val norm = ZipSafeExtractor.normalizeZipPath(entry.name)

                // Never overwrite outer eris-pack.json or commit checksums file prematurely.
                if (norm == OUTER_MANIFEST_NAME || norm == checksumsName) continue

                val expectedSha = newChecksums[norm]
                    ?: throw IOException("Tier ZIP contains unlisted file '$norm' (not in $checksumsName)")

                val target = ZipSafeExtractor.resolveSafeChild(translationsDir, norm)
                target.parentFile?.mkdirs()
                val tmp = File(target.parentFile, "${target.name}.eris.tmp")
                tmp.delete()

                val digest = MessageDigest.getInstance("SHA-256")
                try {
                    zf.getInputStream(entry).use { input ->
                        BufferedOutputStream(FileOutputStream(tmp), buffer.size).use { out ->
                            while (true) {
                                val read = input.read(buffer)
                                if (read <= 0) break
                                out.write(buffer, 0, read)
                                digest.update(buffer, 0, read)
                            }
                        }
                    }
                    val actualSha = digest.digest().joinToString("") { "%02x".format(it) }
                    if (!actualSha.equals(expectedSha, ignoreCase = true)) {
                        throw IOException("Checksum mismatch for '$norm': expected $expectedSha, got $actualSha")
                    }
                    atomicReplace(tmp, target)
                    extractedCount++
                } catch (t: Throwable) {
                    tmp.delete()
                    throw t
                }
            }
        }

        val pruned = ChecksumPruner.pruneStaleFiles(translationsDir, previousChecksums, newChecksums)
        writeTextAtomically(checksumsDest, newChecksumsRaw)
        logger("Tier '${tier.archive}': extracted $extractedCount file(s), pruned ${pruned.size} stale file(s)")
        return extractedCount to pruned.size
    }

    private fun writeTextAtomically(target: File, content: String) {
        target.parentFile?.mkdirs()
        val tmp = File(target.parentFile, "${target.name}.eris.tmp")
        tmp.writeText(content, Charsets.UTF_8)
        atomicReplace(tmp, target)
    }

    private fun atomicReplace(tmp: File, target: File) {
        if (target.exists() && !target.delete()) {
            // On POSIX renameTo overwrites atomically; on Windows delete-then-rename is needed.
            if (!tmp.renameTo(target)) {
                throw IOException("Failed to replace ${target.absolutePath}")
            }
            return
        }
        if (!tmp.renameTo(target)) {
            throw IOException("Failed to rename ${tmp.name} -> ${target.absolutePath}")
        }
    }
}
