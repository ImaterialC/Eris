package dev.imaterial.cornelia.eris.core.pack

import kotlinx.coroutines.runBlocking
import okhttp3.OkHttpClient
import okhttp3.Protocol
import okhttp3.Request
import okhttp3.Response
import okhttp3.ResponseBody.Companion.toResponseBody
import org.junit.jupiter.api.Assertions.*
import org.junit.jupiter.api.Test

internal fun textureClient(reply: (Request) -> Response): OkHttpClient =
    OkHttpClient.Builder().addInterceptor { reply(it.request()) }.build()

internal fun Request.reply(code: Int, content: ByteArray = byteArrayOf(), location: String? = null) =
    Response.Builder().request(this).protocol(Protocol.HTTP_2).code(code).message("fixture")
        .body(content.toResponseBody()).apply { if (location != null) header("Location", location) }.build()

class PriconneReleaseArchiveTest {
    private val base = "https://github.com/o/r/releases"

    @Test fun originalOnlyAndStrictRedirects() = runBlocking {
        val requests = mutableListOf<String>()
        val archive = PriconneReleaseArchive(textureClient { req ->
            assertEquals("HEAD", req.method)
            assertNull(req.header("Authorization"))
            requests += req.url.toString()
            when (requests.size) {
                1 -> req.reply(302, location = "/o/r/releases/tag/v1.2-3")
                2 -> req.reply(302, location = "https://release-assets.githubusercontent.com/blob")
                else -> req.reply(200).newBuilder().header("Content-Length", "123").build()
            }
        })
        val asset = requireNotNull(archive.resolve("https://github.com/o/r.git"))
        assertEquals(123L, asset.size)
        assertEquals(listOf("$base/latest", "$base/download/v1.2-3/PriconneTL_v1.2-3.zip",
            "https://release-assets.githubusercontent.com/blob"), requests)
    }

    @Test fun rejectsUntrustedOrCompressedRedirectBeforeFollowingIt() = runBlocking {
        for (target in listOf("http://github.com/f", "https://github.com.evil.invalid/f",
            "https://github.com:444/f", "https://objects.githubusercontent.com/PriconneTL_1_compressed.zip")) {
            var calls = 0
            val archive = PriconneReleaseArchive(textureClient { req ->
                calls++
                req.reply(302, location = if (calls == 1) "$base/tag/1" else target)
            })
            assertNull(archive.resolve("o/r"))
            assertEquals(2, calls)
        }
    }

    @Test fun badRepoTagSizeOrAbsentAssetIsUnavailable() = runBlocking {
        val invalid = PriconneReleaseArchive(textureClient { error("unexpected request") })
        assertNull(invalid.resolve("o/r/other"))
        for (tag in listOf("x%2Fy", "v+1", "1_compressed", "1?x", "../other")) {
            val archive = PriconneReleaseArchive(textureClient { req ->
                assertEquals("$base/latest", req.url.toString())
                req.reply(302, location = "$base/tag/$tag")
            })
            assertNull(archive.resolve("o/r"))
        }
        for (size in listOf(null, "0", "2147483649")) {
            val archive = PriconneReleaseArchive(textureClient { req ->
                when {
                    req.url.toString() == "$base/latest" -> req.reply(302, location = "$base/tag/1")
                    size == null -> req.reply(404)
                    else -> req.reply(200).newBuilder().header("Content-Length", size).build()
                }
            })
            assertNull(archive.resolve("o/r"))
        }
    }

    @Test fun rangeFallbackUsesFullLength() = runBlocking {
        val archive = PriconneReleaseArchive(textureClient { req ->
            if (req.method == "HEAD") req.reply(405) else {
                assertEquals("bytes=0-0", req.header("Range"))
                if (req.url.toString() == "$base/latest") req.reply(302, location = "$base/tag/v2")
                else req.reply(206).newBuilder().header("Content-Range", "bytes 0-0/987").build()
            }
        })
        assertEquals(987L, archive.resolve("o/r")?.size)
    }
}
