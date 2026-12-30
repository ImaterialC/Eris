package dev.imaterial.cornelia.eris.core.pack

import okhttp3.OkHttpClient
import okhttp3.Request
import java.io.BufferedOutputStream
import java.io.File
import java.io.FileInputStream
import java.io.FileOutputStream
import java.io.IOException
import java.security.MessageDigest

/**
 * Streaming archive/asset downloader with strict byte-size and SHA-256 verification.
 * Writes to `<dest>.part` and deletes on any mismatch so corrupt downloads never persist.
 */
class TierDownloader(
    private val httpClient: OkHttpClient = GitHubReleaseClient.defaultClient(),
) {
    fun downloadVerified(
        url: String,
        tier: TierDescriptor,
        destFile: File,
        bearerToken: String? = null,
        onProgress: (downloadedBytes: Long, totalBytes: Long) -> Unit = { _, _ -> },
    ): File = downloadVerifiedFile(
        url = url,
        label = tier.archive,
        expectedSizeBytes = tier.sizeBytes,
        expectedSha256 = tier.sha256,
        destFile = destFile,
        bearerToken = bearerToken,
        onProgress = onProgress,
    )

    fun downloadVerifiedFile(
        url: String,
        label: String,
        expectedSizeBytes: Long,
        expectedSha256: String,
        destFile: File,
        bearerToken: String? = null,
        onProgress: (downloadedBytes: Long, totalBytes: Long) -> Unit = { _, _ -> },
    ): File {
        destFile.parentFile?.mkdirs()
        val partFile = File(destFile.parentFile, "${destFile.name}.part")
        partFile.delete()

        val reqBuilder = Request.Builder()
            .url(url)
            .header("User-Agent", "ProjectEris-Patcher/0.1")
        if (!bearerToken.isNullOrBlank()) {
            val parsed = reqBuilder.build().url
            reqBuilder
                .header("Authorization", "Bearer $bearerToken")
                .tag(TokenOrigin::class.java, TokenOrigin.of(parsed))
        }

        try {
            httpClient.newCall(reqBuilder.build()).execute().use { response ->
                if (!response.isSuccessful) {
                    throw IOException("Failed to download $url: HTTP ${response.code} ${response.message}")
                }
                val body = response.body ?: throw IOException("Empty download body for $url")
                val digest = MessageDigest.getInstance("SHA-256")
                val buffer = ByteArray(128 * 1024)
                var totalRead = 0L
                val report = byteReporter(expectedSizeBytes, onProgress)

                body.byteStream().use { input ->
                    BufferedOutputStream(FileOutputStream(partFile), buffer.size).use { out ->
                        while (true) {
                            val read = input.read(buffer)
                            if (read <= 0) break
                            if (totalRead + read > expectedSizeBytes) throw IOException("Oversized download for $label")
                            out.write(buffer, 0, read)
                            digest.update(buffer, 0, read)
                            totalRead += read
                            report(totalRead)
                        }
                    }
                }

                if (totalRead != expectedSizeBytes) {
                    throw IOException(
                        "Download '$label' size mismatch: expected $expectedSizeBytes bytes, got $totalRead"
                    )
                }
                val actualSha = digest.digest().joinToString("") { "%02x".format(it) }
                if (!actualSha.equals(expectedSha256, ignoreCase = true)) {
                    throw IOException(
                        "Download '$label' SHA-256 mismatch: expected $expectedSha256, got $actualSha"
                    )
                }
            }

            if (destFile.exists() && !destFile.delete()) {
                throw IOException("Failed to replace existing file: ${destFile.absolutePath}")
            }
            if (!partFile.renameTo(destFile)) {
                throw IOException("Failed to move verified download to ${destFile.absolutePath}")
            }
            return destFile
        } catch (t: Throwable) {
            partFile.delete()
            throw t
        }
    }

    companion object {
        private fun byteReporter(total: Long, emit: (Long, Long) -> Unit): (Long) -> Unit {
            var lastBytes = 0L
            var lastTime = System.nanoTime()
            return { done ->
                val now = System.nanoTime()
                if (done == total || done - lastBytes >= 256 * 1024 || now - lastTime >= 75_000_000L) {
                    emit(done, total)
                    lastBytes = done
                    lastTime = now
                }
            }
        }

        fun verifyLocalFile(
            file: File, expectedSize: Long, expectedSha256: String,
            onProgress: (Long, Long) -> Unit = { _, _ -> },
        ) {
            if (!file.isFile) {
                throw IOException("Missing local archive: ${file.absolutePath}")
            }
            if (file.length() != expectedSize) {
                throw IOException(
                    "Local archive '${file.name}' size mismatch: expected $expectedSize, got ${file.length()}"
                )
            }
            val actualSha = sha256File(file, byteReporter(expectedSize, onProgress))
            if (!actualSha.equals(expectedSha256, ignoreCase = true)) {
                throw IOException(
                    "Local archive '${file.name}' SHA-256 mismatch: expected $expectedSha256, got $actualSha"
                )
            }
        }

        fun sha256File(file: File): String = sha256File(file, null)

        private fun sha256File(file: File, report: ((Long) -> Unit)?): String {
            var done = 0L
            val digest = MessageDigest.getInstance("SHA-256")
            val buffer = ByteArray(128 * 1024)
            FileInputStream(file).use { fis ->
                while (true) {
                    val read = fis.read(buffer)
                    if (read <= 0) break
                    digest.update(buffer, 0, read)
                    done += read
                    report?.invoke(done)
                }
            }
            return digest.digest().joinToString("") { "%02x".format(it) }
        }
    }
}
