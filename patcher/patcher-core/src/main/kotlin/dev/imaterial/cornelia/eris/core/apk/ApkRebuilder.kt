package dev.imaterial.cornelia.eris.core.apk

import com.reandroid.apk.ApkModule
import com.reandroid.archive.Archive
import com.reandroid.archive.FileInputSource
import com.reandroid.archive.ZipEntryMap
import com.reandroid.archive.writer.ZipAligner
import java.io.File
import java.util.Locale
import java.util.regex.Pattern

/**
 * Rebuilds an extracted APK directory into an unsigned, properly aligned APK:
 * - Normalizes all entry paths to POSIX `/` (prevents Windows `\` ZIP corruption)
 * - Strips stale v1 signature files (`META-INF/<name>.{SF,RSA,DSA,EC}`, `META-INF/MANIFEST.MF`) and `stamp-cert-sha256`
 * - Preserves `STORED` method for all stock `STORED` entries and forces `STORED` on `resources.arsc`,
 *   injected `classesN.dex`, and modified `.so` entries
 * - Aligns `STORED` `.so` entries to 16 KB (16384 bytes) and `resources.arsc`/`.dex` to 4 bytes
 */
object ApkRebuilder {
    private val DEX_NAME_PATTERN = Regex("^classes(?:[0-9]+)?\\.dex$")

    fun shouldStripSignatureEntry(normalizedPath: String): Boolean {
        if (normalizedPath == "stamp-cert-sha256") return true
        if (!normalizedPath.startsWith("META-INF/")) return false
        val rel = normalizedPath.removePrefix("META-INF/")
        if (rel.contains('/')) return false
        val upper = rel.uppercase(Locale.ROOT)
        return upper == "MANIFEST.MF" ||
            upper.endsWith(".SF") ||
            upper.endsWith(".RSA") ||
            upper.endsWith(".DSA") ||
            upper.endsWith(".EC")
    }

    fun rebuild(
        extractDir: File,
        outputApk: File,
        originalStoredEntries: Set<String>,
        forceStoredPaths: Set<String> = emptySet(),
    ): Int {
        outputApk.parentFile?.mkdirs()
        if (outputApk.exists()) outputApk.delete()

        val canonicalRoot = extractDir.canonicalFile
        val rootPrefix = canonicalRoot.path.let { if (it.endsWith(File.separator)) it else it + File.separator }
        val normalizedOriginalStored = originalStoredEntries.map { ZipSafeExtractor.normalizeZipPath(it) }.toSet()
        val normalizedForcedStored = forceStoredPaths.map { ZipSafeExtractor.normalizeZipPath(it) }.toSet()

        val zipEntryMap = ZipEntryMap()
        var entryCount = 0

        canonicalRoot.walkTopDown()
            .filter { it.isFile }
            .sortedBy { it.path }
            .forEach { file ->
                val relNative = file.canonicalPath.removePrefix(rootPrefix)
                val entryName = ZipSafeExtractor.normalizeZipPath(relNative)
                if (entryName.isEmpty() || shouldStripSignatureEntry(entryName)) {
                    return@forEach
                }

                val mustStore = entryName == "resources.arsc" ||
                    DEX_NAME_PATTERN.matches(entryName) ||
                    entryName in normalizedOriginalStored ||
                    entryName in normalizedForcedStored

                val source = FileInputSource(file, entryName).apply {
                    if (mustStore) {
                        method = Archive.STORED
                    }
                }
                zipEntryMap.add(source)
                entryCount++
            }

        val apkModule = ApkModule(zipEntryMap)
        val writer = apkModule.createApkFileWriter(outputApk)
        try {
            val aligner = ZipAligner.apkAligner()
            aligner.setFileAlignment(Pattern.compile(".*\\.so$"), 16_384)
            writer.zipAligner = aligner
            writer.write()
        } finally {
            runCatching { writer.close() }
        }
        return entryCount
    }
}
