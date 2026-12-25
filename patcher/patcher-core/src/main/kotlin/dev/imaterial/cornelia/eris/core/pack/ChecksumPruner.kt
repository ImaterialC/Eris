package dev.imaterial.cornelia.eris.core.pack

import dev.imaterial.cornelia.eris.core.apk.ZipSafeExtractor
import kotlinx.serialization.json.Json
import java.io.File

/**
 * Loads, diffs, and safely prunes stale files tracked by `pack-checksums.<tier>.json`.
 * Every path is validated through ZipSafeExtractor.resolveSafeChild to prevent path traversal.
 */
object ChecksumPruner {
    private val json = Json { ignoreUnknownKeys = true }

    fun parseChecksums(rawJson: String): Map<String, String> =
        json.decodeFromString<Map<String, String>>(rawJson)

    fun readChecksumsFile(file: File): Map<String, String> {
        if (!file.isFile) return emptyMap()
        return runCatching { parseChecksums(file.readText(Charsets.UTF_8)) }.getOrDefault(emptyMap())
    }

    /**
     * Deletes every file listed in [previousChecksums] that is absent from [newChecksums],
     * pruning emptied subdirectories without ever deleting [translationsRoot].
     */
    fun pruneStaleFiles(
        translationsRoot: File,
        previousChecksums: Map<String, String>,
        newChecksums: Map<String, String>,
    ): List<String> {
        if (previousChecksums.isEmpty()) return emptyList()
        val canonicalRoot = translationsRoot.canonicalFile
        val pruned = mutableListOf<String>()

        for (relPath in previousChecksums.keys) {
            if (relPath in newChecksums) continue
            val target = ZipSafeExtractor.resolveSafeChild(canonicalRoot, relPath)
            if (target.isFile && target.delete()) {
                pruned += ZipSafeExtractor.normalizeZipPath(relPath)
                pruneEmptyParents(target.parentFile, canonicalRoot)
            }
        }
        return pruned.sorted()
    }

    private fun pruneEmptyParents(startDir: File?, rootBoundary: File) {
        var cur = startDir?.canonicalFile
        while (cur != null && cur != rootBoundary && cur.path.startsWith(rootBoundary.path)) {
            val children = cur.list()
            if (children != null && children.isEmpty()) {
                cur.delete()
                cur = cur.parentFile?.canonicalFile
            } else {
                break
            }
        }
    }
}
