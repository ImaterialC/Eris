package dev.imaterial.cornelia.eris.core.apk

import java.io.BufferedInputStream
import java.io.BufferedOutputStream
import java.io.File
import java.io.FileInputStream
import java.io.FileOutputStream
import java.io.IOException
import java.io.InputStream
import java.util.zip.ZipEntry
import java.util.zip.ZipFile
import java.util.zip.ZipInputStream

/**
 * Streaming ZIP extraction utilities with strict ZIP Slip canonical-path validation
 * and cross-platform POSIX path normalization (critical for Windows Path 1 CLI).
 */
object ZipSafeExtractor {
    private const val BUFFER_BYTES = 256 * 1024

    fun normalizeZipPath(path: String): String =
        path.replace('\\', '/').trimStart('/')

    fun isSafeRelativePath(relativePath: String): Boolean {
        val norm = normalizeZipPath(relativePath)
        if (norm.isEmpty()) return false
        if (norm.startsWith("/") || norm.contains(':')) return false
        val segments = norm.split('/')
        return segments.none { it.isEmpty() || it == "." || it == ".." }
    }

    fun resolveSafeChild(destRoot: File, relativePath: String): File {
        val norm = normalizeZipPath(relativePath)
        if (!isSafeRelativePath(norm)) {
            throw SecurityException("Unsafe archive entry path: '$relativePath'")
        }
        val canonicalRoot = destRoot.canonicalFile
        val candidate = File(canonicalRoot, norm).canonicalFile
        val rootPrefix = canonicalRoot.path.let { if (it.endsWith(File.separator)) it else it + File.separator }
        if (!candidate.path.startsWith(rootPrefix)) {
            throw SecurityException("ZIP Slip path traversal blocked: '$relativePath'")
        }
        return candidate
    }

    /**
     * Streams all entries of [zipFile] into [destDir], returning the set of normalized entry names
     * that were stored uncompressed (`ZipEntry.STORED`) in the source archive.
     */
    fun extractAllStreaming(
        zipFile: File,
        destDir: File,
        entryFilter: (String) -> Boolean = { true },
    ): Set<String> {
        if (!destDir.exists() && !destDir.mkdirs()) {
            throw IOException("Failed to create extraction directory: ${destDir.absolutePath}")
        }
        val storedEntries = linkedSetOf<String>()
        val buffer = ByteArray(BUFFER_BYTES)

        ZipFile(zipFile).use { zf ->
            val entries = zf.entries()
            while (entries.hasMoreElements()) {
                val entry = entries.nextElement()
                val normName = normalizeZipPath(entry.name)
                if (normName.isEmpty() || entry.isDirectory || !entryFilter(normName)) continue

                if (entry.method == ZipEntry.STORED) {
                    storedEntries += normName
                }

                val target = resolveSafeChild(destDir, normName)
                target.parentFile?.let { parent ->
                    if (!parent.exists() && !parent.mkdirs()) {
                        throw IOException("Failed to create parent dir: ${parent.absolutePath}")
                    }
                }
                zf.getInputStream(entry).use { input ->
                    BufferedOutputStream(FileOutputStream(target), BUFFER_BYTES).use { out ->
                        copyStreaming(input, out, buffer)
                    }
                }
            }
        }
        return storedEntries
    }

    /**
     * Extracts a single entry by exact normalized name into [destFile] via streaming I/O.
     */
    fun extractSingleEntry(zipFile: File, entryName: String, destFile: File): Boolean {
        val want = normalizeZipPath(entryName)
        ZipFile(zipFile).use { zf ->
            val entry = zf.getEntry(want) ?: return false
            destFile.parentFile?.mkdirs()
            val buffer = ByteArray(BUFFER_BYTES)
            zf.getInputStream(entry).use { input ->
                BufferedOutputStream(FileOutputStream(destFile), BUFFER_BYTES).use { out ->
                    copyStreaming(input, out, buffer)
                }
            }
            return true
        }
    }

    /**
     * Streams nested `.apk` files from an XAPK/APKS/APKM container directly into [destDir]
     * without requiring any `manifest.json`.
     */
    fun extractNestedApks(containerZip: File, destDir: File, maxSplits: Int = 16): List<File> {
        if (!destDir.exists() && !destDir.mkdirs()) {
            throw IOException("Failed to create XAPK work dir: ${destDir.absolutePath}")
        }
        val extracted = mutableListOf<File>()
        val buffer = ByteArray(BUFFER_BYTES)

        ZipInputStream(BufferedInputStream(FileInputStream(containerZip), BUFFER_BYTES)).use { zis ->
            while (true) {
                val entry = zis.nextEntry ?: break
                val norm = normalizeZipPath(entry.name)
                if (!entry.isDirectory && norm.endsWith(".apk", ignoreCase = true)) {
                    if (extracted.size >= maxSplits) {
                        throw IOException("Archive contains more than $maxSplits nested APKs")
                    }
                    val safeName = norm.substringAfterLast('/')
                    if (!isSafeRelativePath(safeName)) {
                        throw SecurityException("Unsafe nested APK name: '$norm'")
                    }
                    val outFile = resolveSafeChild(destDir, safeName)
                    BufferedOutputStream(FileOutputStream(outFile), BUFFER_BYTES).use { out ->
                        copyStreaming(zis, out, buffer)
                    }
                    extracted += outFile
                }
                zis.closeEntry()
            }
        }
        return extracted
    }

    fun copyStreaming(input: InputStream, output: BufferedOutputStream, buffer: ByteArray = ByteArray(BUFFER_BYTES)): Long {
        var total = 0L
        while (true) {
            val read = input.read(buffer)
            if (read <= 0) break
            output.write(buffer, 0, read)
            total += read
        }
        return total
    }
}
