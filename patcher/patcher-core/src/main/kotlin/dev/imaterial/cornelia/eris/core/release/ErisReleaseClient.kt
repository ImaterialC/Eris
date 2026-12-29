package dev.imaterial.cornelia.eris.core.release

import dev.imaterial.cornelia.eris.core.pack.GitHubReleaseClient
import dev.imaterial.cornelia.eris.core.pack.TierDownloader
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.Response
import java.io.File
import java.io.IOException

class NoReleasePublishedException(
    val channel: UpdateChannel,
    message: String = "No ${channel.label} release published yet",
) : IOException(message)

/**
 * Zero-API-quota GitHub Release client pinned to `ImaterialC/Eris-Release` for app & runtime updates.
 *
 * - Stable: `https://github.com/ImaterialC/Eris-Release/releases/latest/download/eris-release.json`
 * - Nightly: `https://github.com/ImaterialC/Eris-Release/releases/download/nightly/eris-release.json`
 */
class ErisReleaseClient(
    private val httpClient: OkHttpClient = GitHubReleaseClient.defaultClient(),
    private val downloader: TierDownloader = TierDownloader(httpClient),
) {
    data class RemoteReleaseDescriptor(
        val manifest: ErisReleaseManifest,
        val rawJson: String,
        val manifestUrl: String,
        val releaseBaseUrl: String,
    ) {
        fun assetUrl(assetName: String): String {
            require(Regex("^[A-Za-z0-9._-]+$").matches(assetName)) { "Invalid asset name: $assetName" }
            val base = if (releaseBaseUrl.endsWith("/")) releaseBaseUrl else "$releaseBaseUrl/"
            return base + assetName
        }
    }

    fun fetchLatest(channel: UpdateChannel): RemoteReleaseDescriptor =
        fetchFromUrl(manifestUrlFor(channel), channel)

    internal fun fetchFromUrl(manifestUrl: String, channel: UpdateChannel): RemoteReleaseDescriptor {
        val request = Request.Builder()
            .url(manifestUrl)
            .header("User-Agent", "ProjectEris-Patcher/0.1")
            .header("Accept", "application/json")
            .build()

        httpClient.newCall(request).execute().use { response ->
            if (response.code == 404) {
                throw NoReleasePublishedException(channel)
            }
            if (!response.isSuccessful) {
                throw IOException("Failed to fetch $manifestUrl: HTTP ${response.code} ${response.message}")
            }
            val rawJson = response.body?.string()
                ?: throw IOException("Empty response body from $manifestUrl")
            val manifest = ErisReleaseManifestParser.parse(rawJson)
            val baseUrl = extractReleaseBaseUrl(response, manifestUrl)
            return RemoteReleaseDescriptor(
                manifest = manifest,
                rawJson = rawJson,
                manifestUrl = manifestUrl,
                releaseBaseUrl = baseUrl,
            )
        }
    }

    fun downloadVerifiedAsset(
        release: RemoteReleaseDescriptor,
        assetName: String,
        expectedSizeBytes: Long,
        expectedSha256: String,
        destFile: File,
        onProgress: (downloadedBytes: Long, totalBytes: Long) -> Unit = { _, _ -> },
    ): File = downloader.downloadVerifiedFile(
        url = release.assetUrl(assetName),
        label = assetName,
        expectedSizeBytes = expectedSizeBytes,
        expectedSha256 = expectedSha256,
        destFile = destFile,
        bearerToken = null,
        onProgress = onProgress,
    )

    companion object {
        const val OFFICIAL_REPO = "ImaterialC/Eris-Release"
        const val MANIFEST_FILENAME = "eris-release.json"

        fun manifestUrlFor(channel: UpdateChannel): String = when (channel) {
            UpdateChannel.STABLE -> "https://github.com/$OFFICIAL_REPO/releases/latest/download/$MANIFEST_FILENAME"
            UpdateChannel.NIGHTLY -> "https://github.com/$OFFICIAL_REPO/releases/download/nightly/$MANIFEST_FILENAME"
        }

        internal fun extractReleaseBaseUrl(finalResponse: Response, originalManifestUrl: String): String {
            var cur: Response? = finalResponse
            while (cur != null) {
                val url = cur.request.url.toString()
                if (url.contains("/releases/download/") && url.endsWith("/$MANIFEST_FILENAME")) {
                    return url.substringBeforeLast('/') + "/"
                }
                val location = cur.header("Location")
                if (location != null && location.contains("/releases/download/") && location.endsWith("/$MANIFEST_FILENAME")) {
                    return location.substringBeforeLast('/') + "/"
                }
                cur = cur.priorResponse
            }
            return originalManifestUrl.substringBeforeLast('/') + "/"
        }
    }
}
