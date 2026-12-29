package dev.imaterial.cornelia.eris.core.pack

import okhttp3.HttpUrl
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.Response
import java.io.IOException
import java.util.concurrent.TimeUnit

internal data class TokenOrigin(val scheme: String, val host: String, val port: Int) {
    fun matches(url: HttpUrl): Boolean =
        scheme.equals(url.scheme, ignoreCase = true) &&
            host.equals(url.host, ignoreCase = true) &&
            port == url.port

    companion object {
        fun of(url: HttpUrl): TokenOrigin = TokenOrigin(url.scheme, url.host, url.port)
    }
}

/**
 * Zero-API-quota GitHub Release client.
 *
 * Fetches `https://github.com/<owner>/<repo>/releases/latest/download/eris-pack.json`
 * (or `owner/repo@tag` -> `/releases/download/<tag>/eris-pack.json`) directly
 * instead of hitting `api.github.com` (which suffers 60 req/hr unauthenticated HTTP 403 failures
 * on mobile carrier CGNAT). Captures the resolved tag base URL from the redirect chain so tier
 * ZIP downloads stay pinned to the exact release tag.
 */
class GitHubReleaseClient(
    private val httpClient: OkHttpClient = defaultClient(),
) {
    data class RemotePackDescriptor(
        val manifest: PackManifest,
        val rawManifestJson: String,
        val manifestUrl: String,
        val releaseBaseUrl: String,
    ) {
        fun tierUrl(archiveName: String): String {
            val base = if (releaseBaseUrl.endsWith("/")) releaseBaseUrl else "$releaseBaseUrl/"
            return base + archiveName
        }
    }

    fun fetchLatestManifest(
        repoOrManifestUrl: String,
        bearerToken: String? = null,
    ): RemotePackDescriptor {
        val manifestUrl = resolveManifestUrl(repoOrManifestUrl)
        val requestBuilder = Request.Builder()
            .url(manifestUrl)
            .header("User-Agent", "ProjectEris-Patcher/0.1")
            .header("Accept", "application/json")
        if (!bearerToken.isNullOrBlank()) {
            val parsed = requestBuilder.build().url
            requestBuilder
                .header("Authorization", "Bearer $bearerToken")
                .tag(TokenOrigin::class.java, TokenOrigin.of(parsed))
        }

        val builtRequest = requestBuilder.build()
        httpClient.newCall(builtRequest).execute().use { response ->
            if (!response.isSuccessful) {
                throw IOException("Failed to fetch $manifestUrl: HTTP ${response.code} ${response.message}")
            }
            val rawJson = response.body?.string()
                ?: throw IOException("Empty response body from $manifestUrl")
            val manifest = PackManifestParser.parseOuter(rawJson)
            val baseUrl = extractReleaseBaseUrl(response, manifestUrl)
            if (!bearerToken.isNullOrBlank()) {
                val original = builtRequest.url
                val tier = Request.Builder().url(baseUrl).build().url
                require(tier.scheme == original.scheme && tier.host == original.host && tier.port == original.port) {
                    "Refusing to send a pack token to a different origin"
                }
            }
            return RemotePackDescriptor(
                manifest = manifest,
                rawManifestJson = rawJson,
                manifestUrl = manifestUrl,
                releaseBaseUrl = baseUrl,
            )
        }
    }

    companion object {
        private val OWNER_REPO_REGEX = Regex("^[A-Za-z0-9._-]+/[A-Za-z0-9._-]+$")
        private val OWNER_REPO_TAG_REGEX = Regex("^([A-Za-z0-9._-]+/[A-Za-z0-9._-]+)@([A-Za-z0-9._-]+)$")

        fun defaultClient(): OkHttpClient = OkHttpClient.Builder()
            .followRedirects(true)
            .followSslRedirects(true)
            .addNetworkInterceptor { chain ->
                val req = chain.request()
                val origin = req.tag(TokenOrigin::class.java)
                val sanitized = if (origin != null && !origin.matches(req.url) && req.header("Authorization") != null) {
                    req.newBuilder().removeHeader("Authorization").build()
                } else {
                    req
                }
                chain.proceed(sanitized)
            }
            .connectTimeout(20, TimeUnit.SECONDS)
            .readTimeout(60, TimeUnit.SECONDS)
            .build()

        fun resolveManifestUrl(input: String): String {
            val trimmed = input.trim().removeSuffix("/")
            require(trimmed.isNotEmpty()) { "Repository or manifest URL must not be blank" }

            if (trimmed.endsWith("/eris-pack.json", ignoreCase = true) &&
                (trimmed.startsWith("https://") || trimmed.startsWith("http://"))
            ) {
                return trimmed
            }
            val tagMatch = OWNER_REPO_TAG_REGEX.matchEntire(trimmed)
            if (tagMatch != null) {
                val slug = tagMatch.groupValues[1]
                val tag = tagMatch.groupValues[2]
                return "https://github.com/$slug/releases/download/$tag/eris-pack.json"
            }
            if (OWNER_REPO_REGEX.matches(trimmed)) {
                return "https://github.com/$trimmed/releases/latest/download/eris-pack.json"
            }
            val ghPrefix = Regex("^https?://github\\.com/([A-Za-z0-9._-]+/[A-Za-z0-9._-]+?)(?:\\.git)?(?:/.*)?$")
            val match = ghPrefix.matchEntire(trimmed)
            if (match != null) {
                val slug = match.groupValues[1]
                return "https://github.com/$slug/releases/latest/download/eris-pack.json"
            }
            return "$trimmed/eris-pack.json"
        }

        internal fun extractReleaseBaseUrl(finalResponse: Response, originalManifestUrl: String): String {
            // Walk redirect chain looking for `.../releases/download/<tag>/eris-pack.json`
            var cur: Response? = finalResponse
            while (cur != null) {
                val url = cur.request.url.toString()
                if (url.contains("/releases/download/") && url.endsWith("/eris-pack.json")) {
                    return url.substringBeforeLast('/') + "/"
                }
                val location = cur.header("Location")
                if (location != null && location.contains("/releases/download/") && location.endsWith("/eris-pack.json")) {
                    return location.substringBeforeLast('/') + "/"
                }
                cur = cur.priorResponse
            }
            return originalManifestUrl.substringBeforeLast('/') + "/"
        }
    }
}
