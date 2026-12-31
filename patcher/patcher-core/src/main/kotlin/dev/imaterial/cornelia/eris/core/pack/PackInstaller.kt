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

    // Preserve the original positional logger signatures as well as trailing-lambda callers.
    fun installFromRemote(
        repoOrManifestUrl: String, translationsDir: File, workDir: File, activeRuntimeVersion: String,
        includeTextures: Boolean, forceReinstall: Boolean, bearerToken: String?,
        releaseClient: GitHubReleaseClient, downloader: TierDownloader, logger: (String) -> Unit,
    ) = installFromRemote(repoOrManifestUrl, translationsDir, workDir, activeRuntimeVersion, includeTextures,
        forceReinstall, bearerToken, releaseClient, downloader, onProgress = {}, logger = logger)

    fun installFromLocalDir(
        localPackDir: File, translationsDir: File, activeRuntimeVersion: String,
        includeTextures: Boolean, forceReinstall: Boolean, logger: (String) -> Unit,
    ) = installFromLocalDir(localPackDir, translationsDir, activeRuntimeVersion, includeTextures,
        forceReinstall, onProgress = {}, logger = logger)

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
        onProgress: (PackProgress) -> Unit = {},
        validateManifest: (PackManifest) -> Unit = {},
        logger: (String) -> Unit = {},
    ): InstallResult {
        onProgress(PackProgress(PackProgress.INSTALL, 1, 0, "Fetching manifest"))
        val remote = releaseClient.fetchLatestManifest(repoOrManifestUrl, bearerToken)
        validateManifest(remote.manifest)
        workDir.mkdirs()
        val downloads = mutableListOf<File>()
        try {
            return install(
                remote.manifest, remote.rawManifestJson, repoOrManifestUrl, translationsDir,
                activeRuntimeVersion, includeTextures, forceReinstall, "Downloading", onProgress, logger,
            ) { tier, report ->
                logger("Downloading ${tier.archive} (${tier.sizeBytes / 1024} KB)...")
                downloader.downloadVerified(remote.tierUrl(tier.archive), tier, File(workDir, tier.archive),
                    bearerToken, report).also { downloads += it }
            }
        } finally {
            downloads.forEach { it.delete() }
        }
    }

    /** Installs a pack from a directory containing eris-pack.json and the selected tier ZIPs. */
    fun installFromLocalDir(
        localPackDir: File,
        translationsDir: File,
        activeRuntimeVersion: String,
        includeTextures: Boolean = false,
        forceReinstall: Boolean = false,
        onProgress: (PackProgress) -> Unit = {},
        logger: (String) -> Unit = {},
    ): InstallResult {
        onProgress(PackProgress(PackProgress.INSTALL, 1, 0, "Reading manifest"))
        val manifestFile = File(localPackDir, OUTER_MANIFEST_NAME)
        require(manifestFile.isFile) { "Missing $OUTER_MANIFEST_NAME in ${localPackDir.absolutePath}" }
        val raw = manifestFile.readText(Charsets.UTF_8)
        return install(
            PackManifestParser.parseOuter(raw), raw, "local://${localPackDir.canonicalPath}", translationsDir,
            activeRuntimeVersion, includeTextures, forceReinstall, "Verifying", onProgress, logger,
        ) { tier, report ->
            File(localPackDir, tier.archive).also {
                TierDownloader.verifyLocalFile(it, tier.sizeBytes, tier.sha256, report)
            }
        }
    }

    private fun install(
        manifest: PackManifest,
        rawOuterManifestJson: String,
        repoUrl: String,
        translationsDir: File,
        activeRuntimeVersion: String,
        includeTextures: Boolean,
        forceReinstall: Boolean,
        action: String,
        onProgress: (PackProgress) -> Unit,
        logger: (String) -> Unit,
        obtain: (TierDescriptor, (Long, Long) -> Unit) -> File,
    ): InstallResult {
        require(PackManifestParser.isRuntimeVersionCompatible(activeRuntimeVersion, manifest.minRuntimeVersion)) {
            "Pack '${manifest.name}' requires liberis.so >= ${manifest.minRuntimeVersion} (installed: $activeRuntimeVersion)"
        }
        val tiers = requireNotNull(manifest.tiers)
        val priorState = readInstalledState(translationsDir)
        val switchingPack = priorState != null && priorState.packId != manifest.id
        val refresh = forceReinstall || switchingPack || priorState == null
        val core = tiers.core.takeIf { refresh || priorState?.coreSha256 != it.sha256 }
        val selectedTextures = tiers.textures?.takeIf { includeTextures }
        val textures = selectedTextures?.takeIf { refresh || priorState?.texturesSha256 != it.sha256 }

        // Manifest, two stages per changed tier, and the final metadata commit.
        val total = 2 + 2 * listOfNotNull(core, textures).size
        var index = 1
        fun stage(label: String, unit: PackProgressUnit, count: Long, detail: String = "") =
            PackProgress(PackProgress.INSTALL, ++index, total, label, detailTotal = count,
                detailUnit = unit, detailText = detail).also(onProgress)

        fun prepare(tier: TierDescriptor, label: String): File {
            val step = stage("$action $label", PackProgressUnit.BYTES, tier.sizeBytes, tier.archive)
            return obtain(tier) { done, _ -> onProgress(step.copy(detailCurrent = done)) }
        }
        // Verify both archives before changing any installed files.
        val coreZip = core?.let { prepare(it, "core") }
        if (coreZip != null) ZipFile(coreZip).use { zip ->
            val caps = manifest.capabilities
            val path = "stories/timelines.pack"
            val entry = zip.getEntry(path)
            require((entry != null) == (caps?.storyTimelinesPack == true) &&
                (entry != null) == (caps?.storyTimelinesSha != null)) { "Story pack capability mismatch" }
            val hashes by lazy {
                val checksums = requireNotNull(zip.getEntry(tiers.core.checksumsFile))
                zip.getInputStream(checksums).bufferedReader().use { ChecksumPruner.parseChecksums(it.readText()) }
            }
            if (entry != null) {
                require(entry.size in 24L..(256L shl 20)) { "Invalid story pack size" }
                require(hashes.getValue(path) == caps?.storyTimelinesSha) { "Story pack checksum mismatch" }
            }
            if (caps?.texturesIndex == true || caps?.scopedTextures == true || manifest.counts.texturesIndex > 0) {
                for (file in setOf(TextureSync.INDEX, TextureSync.index(manifest))) {
                    val indexEntry = requireNotNull(zip.getEntry(file)) { "Missing $file" }
                    require(indexEntry.size in 1L..(32L shl 20)) { "Invalid texture index size" }
                    val raw = zip.getInputStream(indexEntry).use(TextureSync::readIndex)
                    TextureSync.verifiedPlan(manifest, raw, hashes.getValue(file), all = true, file = file)
                }
            }
        }
        val texturesZip = textures?.let { prepare(it, "textures") }
        if (!translationsDir.exists() && !translationsDir.mkdirs()) {
            throw IOException("Failed to create translations directory: ${translationsDir.absolutePath}")
        }

        var totalExtracted = 0
        var totalPruned = 0

        // 1. Orphan texture cleanup when switching pack IDs, disabling textures, or new pack has no textures tier.
        val existingTexChecksumsFile = File(translationsDir, tiers.textures?.checksumsFile ?: DEFAULT_TEXTURES_CHECKSUMS)
        if ((selectedTextures == null || switchingPack) && existingTexChecksumsFile.isFile) {
            val oldTex = ChecksumPruner.readChecksumsFile(existingTexChecksumsFile)
            val pruned = ChecksumPruner.pruneStaleFiles(translationsDir, oldTex, emptyMap())
            existingTexChecksumsFile.delete()
            totalPruned += pruned.size
            logger("Cleaned up ${pruned.size} orphaned texture file(s)")
        }

        fun extract(file: File, tier: TierDescriptor, isCore: Boolean, label: String) {
            val step = stage("Extracting & verifying $label", PackProgressUnit.FILES, 0)
            val (extracted, pruned) = extractAndPruneTier(file, tier, isCore, translationsDir, logger) { done, count, name ->
                onProgress(step.copy(detailCurrent = done.toLong(), detailTotal = count.toLong(), detailText = name))
            }
            totalExtracted += extracted
            totalPruned += pruned
        }
        if (coreZip != null) extract(coreZip, tiers.core, true, "core")
        if (texturesZip != null) extract(texturesZip, requireNotNull(textures), false, "textures")

        // Commit the outer manifest and installed state last.
        val commit = stage("Saving pack metadata", PackProgressUnit.FILES, 2)
        writeTextAtomically(File(translationsDir, OUTER_MANIFEST_NAME), rawOuterManifestJson)
        onProgress(commit.copy(detailCurrent = 1, detailText = OUTER_MANIFEST_NAME))
        val newState = InstalledPackState(
            repoUrl = repoUrl,
            packId = manifest.id,
            version = manifest.version,
            coreSha256 = tiers.core.sha256,
            texturesSha256 = selectedTextures?.sha256,
            texturesEnabled = selectedTextures != null,
        )
        writeTextAtomically(
            File(translationsDir, INSTALLED_STATE_NAME),
            PackManifestParser.json.encodeToString(newState),
        )

        onProgress(commit.copy(detailCurrent = 2, detailText = INSTALLED_STATE_NAME))
        return InstallResult(
            packId = manifest.id,
            version = manifest.version,
            coreUpdated = coreZip != null,
            texturesUpdated = texturesZip != null,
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
        report: (Int, Int, String) -> Unit,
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
            val total = newChecksums.size.takeIf { it > 0 } ?: tier.fileCount
            report(0, total, tier.archive)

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
                    report(extractedCount, total, norm)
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
