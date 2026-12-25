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
 * Streaming tier archive downloader with strict byte-size and SHA-256 verification.
 * Writes to `<dest>.part` and deletes on any mismatch so corrupt archives never persist.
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
    ): File {
        destFile.parentFile?.mkdirs()
        val partFile = File(destFile.parentFile, "${destFile.name}.part")
        partFile.delete()

        val reqBuilder = Request.Builder()
            .url(url)
            .header("User-Agent", "ProjectEris-Patcher/0.1")
        if (!bearerToken.isNullOrBlank()) {
            reqBuilder.header("Authorization", "Bearer $bearerToken")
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

                body.byteStream().use { input ->
                    BufferedOutputStream(FileOutputStream(partFile), buffer.size).use { out ->
                        while (true) {
                            val read = input.read(buffer)
                            if (read <= 0) break
                            out.write(buffer, 0, read)
                            digest.update(buffer, 0, read)
                            totalRead += read
                            onProgress(totalRead, tier.sizeBytes)
                        }
                    }
                }

                if (totalRead != tier.sizeBytes) {
                    throw IOException(
                        "Tier '${tier.archive}' size mismatch: expected ${tier.sizeBytes} bytes, got $totalRead"
                    )
                }
                val actualSha = digest.digest().joinToString("") { "%02x".format(it) }
                if (!actualSha.equals(tier.sha256, ignoreCase = true)) {
                    throw IOException(
                        "Tier '${tier.archive}' SHA-256 mismatch: expected ${tier.sha256}, got $actualSha"
                    )
                }
            }

            if (destFile.exists() && !destFile.delete()) {
                throw IOException("Failed to replace existing file: ${destFile.absolutePath}")
            }
            if (!partFile.renameTo(destFile)) {
                throw IOException("Failed to move verified archive to ${destFile.absolutePath}")
            }
            return destFile
        } catch (t: Throwable) {
            partFile.delete()
            throw t
        }
    }

    companion object {
        fun verifyLocalFile(file: File, expectedSize: Long, expectedSha256: String) {
            if (!file.isFile) {
                throw IOException("Missing local archive: ${file.absolutePath}")
            }
            if (file.length() != expectedSize) {
                throw IOException(
                    "Local archive '${file.name}' size mismatch: expected $expectedSize, got ${file.length()}"
                )
            }
            val actualSha = sha256File(file)
            if (!actualSha.equals(expectedSha256, ignoreCase = true)) {
                throw IOException(
                    "Local archive '${file.name}' SHA-256 mismatch: expected $expectedSha256, got $actualSha"
                )
            }
        }

        fun sha256File(file: File): String {
            val digest = MessageDigest.getInstance("SHA-256")
            val buffer = ByteArray(128 * 1024)
            FileInputStream(file).use { fis ->
                while (true) {
                    val read = fis.read(buffer)
                    if (read <= 0) break
                    digest.update(buffer, 0, read)
                }
            }
            return digest.digest().joinToString("") { "%02x".format(it) }
        }
    }
}
