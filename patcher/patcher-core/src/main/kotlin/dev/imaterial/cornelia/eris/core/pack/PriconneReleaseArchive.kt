package dev.imaterial.cornelia.eris.core.pack

import java.io.File
import java.io.IOException
import java.util.concurrent.TimeUnit
import kotlin.coroutines.resumeWithException
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.suspendCancellableCoroutine
import okhttp3.HttpUrl
import okhttp3.HttpUrl.Companion.toHttpUrl
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.Response

// Called on Dispatchers.IO. Keep cancellation attached until the response body is closed.
internal suspend fun <T> OkHttpClient.textureRequest(request: Request, read: (Response) -> T): T =
    suspendCancellableCoroutine { continuation ->
        val call = newCall(request)
        continuation.invokeOnCancellation { call.cancel() }
        try {
            continuation.context.ensureActive()
            continuation.resumeWith(Result.success(call.execute().use(read)))
        } catch (e: Exception) {
            continuation.resumeWithException(e)
        }
    }

internal class PriconneReleaseArchive(client: OkHttpClient = sharedClient) {
    data class Asset(val tag: String, val url: HttpUrl, val size: Long) {
        val filename get() = "PriconneTL_$tag.zip"

        init {
            require(tagPattern.matches(tag) && tag !in setOf(".", "..") && !tag.endsWith("_compressed", true))
            val repo = url.pathSegments.take(2).joinToString("/")
            require(repoPattern.matches(repo) &&
                url.toString() == "https://github.com/$repo/releases/download/$tag/$filename")
            require(size in 1L..MAX_BYTES)
        }
    }

    companion object {
        const val MAX_BYTES = 2L shl 30
        private val hosts = setOf("github.com", "objects.githubusercontent.com", "release-assets.githubusercontent.com")
        private val repoPattern = Regex("[A-Za-z0-9_-]+/[A-Za-z0-9._-]+")
        private val tagPattern = Regex("[A-Za-z0-9._-]+")
        val sharedClient = OkHttpClient.Builder()
            .followRedirects(false).followSslRedirects(false).retryOnConnectionFailure(false)
            .connectTimeout(7, TimeUnit.SECONDS).readTimeout(20, TimeUnit.SECONDS).build()

        fun cleanupStaleUpdates(cacheDir: File) {
            File(cacheDir, "texture_sync").listFiles()?.forEach {
                if (it.isFile && it.name.startsWith("priconne-release-") && ".zip" in it.name) it.delete()
            }
        }
    }

    private val http = client.newBuilder().followRedirects(false).followSslRedirects(false).build()

    private fun redirect(response: Response): HttpUrl {
        val next = response.header("Location")?.let { response.request.url.resolve(it) }
            ?: throw IOException("Missing release redirect")
        if (!next.isHttps || next.host !in hosts || next.port != 443 ||
            next.username.isNotEmpty() || next.password.isNotEmpty() ||
            next.pathSegments.last().endsWith("_compressed.zip", ignoreCase = true) ||
            next.queryParameter("response-content-disposition")?.contains("_compressed.zip", true) == true
        ) throw IOException("Rejected release redirect")
        return next
    }

    private enum class Method { HEAD, RANGE, GET }

    private suspend fun <T> request(url: HttpUrl, method: Method, read: (Response) -> T): T {
        // Construct each hop from scratch, without credentials or cookies.
        val builder = Request.Builder().url(url).header("Accept-Encoding", "identity")
        when (method) {
            Method.HEAD -> builder.head()
            Method.RANGE -> builder.header("Range", "bytes=0-0")
            Method.GET -> builder.get()
        }
        return http.textureRequest(builder.build(), read)
    }

    private suspend fun <T : Any> follow(start: HttpUrl, method: Method, read: (Response) -> T): T {
        var url = start
        repeat(6) {
            var next: HttpUrl? = null
            val result = request(url, method) { response ->
                if (response.isRedirect) {
                    next = redirect(response)
                    null
                } else {
                    if (response.header("Content-Disposition")?.contains("_compressed.zip", true) == true) {
                        throw IOException("Compressed release asset rejected")
                    }
                    read(response)
                }
            }
            url = next ?: return requireNotNull(result)
        }
        throw IOException("Too many release redirects")
    }

    suspend fun resolve(upstream: String): Asset? {
        val repo = upstream.removePrefix("https://github.com/").removeSuffix(".git")
        if (!repoPattern.matches(repo) || repo.substringAfter('/') in setOf(".", "..")) return null
        val base = "https://github.com/$repo/releases"
        return try {
            val latest = "$base/latest".toHttpUrl()
            suspend fun location(method: Method) = request(latest, method) {
                when {
                    it.isRedirect -> redirect(it)
                    it.code == 404 -> throw IOException("No release")
                    else -> null
                }
            }
            val target = location(Method.HEAD) ?: location(Method.RANGE) ?: return null
            val tag = target.encodedPath.substringAfterLast('/')
            if (!tagPattern.matches(tag) || tag in setOf(".", "..") || tag.endsWith("_compressed", true) ||
                target.toString() != "$base/tag/$tag") return null
            val url = "$base/download/$tag/PriconneTL_$tag.zip".toHttpUrl()
            val head = follow(url, Method.HEAD) {
                if (it.code == 404) throw IOException("No original release asset")
                if (it.code == 200) it.header("Content-Length")?.toLongOrNull() ?: -1L else -1L
            }
            val size = if (head != -1L) head else follow(url, Method.RANGE) {
                when (it.code) {
                    206 -> it.header("Content-Range")?.takeIf { value -> value.startsWith("bytes 0-0/") }
                        ?.substringAfter('/')?.toLongOrNull()
                    200 -> it.header("Content-Length")?.toLongOrNull()
                    else -> null
                } ?: -1L
            }
            if (size in 1L..MAX_BYTES) Asset(tag, url, size) else null
        } catch (_: IOException) {
            null
        }
    }

    suspend fun download(asset: Asset, part: File, progress: (Long) -> Unit) {
        follow(asset.url, Method.GET) { response ->
            val body = response.body ?: throw IOException("Empty release response")
            if (response.code != 200 || body.contentLength() !in listOf(-1L, asset.size)) {
                throw IOException("Release size changed or download unavailable")
            }
            val input = body.byteStream()
            part.outputStream().use { out ->
                val buffer = ByteArray(128 * 1024)
                var total = 0L
                while (true) {
                    val n = input.read(buffer)
                    if (n < 0) break
                    total += n
                    if (total > asset.size) throw IOException("Oversized release archive")
                    out.write(buffer, 0, n)
                    progress(total)
                }
                if (total != asset.size) throw IOException("Truncated release archive")
            }
        }
    }
}
