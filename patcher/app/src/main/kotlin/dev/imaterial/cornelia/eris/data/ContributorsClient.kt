package dev.imaterial.cornelia.eris.data

import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.util.AtomicFile
import dev.imaterial.cornelia.eris.core.pack.GitHubReleaseClient
import kotlinx.serialization.json.*
import okhttp3.HttpUrl.Companion.toHttpUrl
import okhttp3.Request
import java.io.File
import java.util.concurrent.TimeUnit

data class Contributor(val login: String, val avatar: String) {
    val profile get() = "https://github.com/$login"
}

/** All disk and network calls run on IO. No translation repository credentials are used. */
class ContributorsClient(context: Context) {
    private val cache = AtomicFile(File(context.filesDir, "contributors_cache.json"))
    private val avatars = File(context.cacheDir, "avatars")
    private val http by lazy {
        GitHubReleaseClient.defaultClient().newBuilder().followSslRedirects(false)
            .callTimeout(12, TimeUnit.SECONDS).build()
    }
    private val endpoint = "https://api.github.com/repos/ImaterialC/PriconneRe-TL/contributors?per_page=30"
    private val loginPattern = Regex("[a-zA-Z0-9-]{1,39}")

    private fun people(rows: JsonArray) = rows.mapNotNull {
        val row = it.jsonObject
        val login = row["login"]?.jsonPrimitive?.content ?: return@mapNotNull null
        if (row["type"]?.jsonPrimitive?.content == "Bot" || login.endsWith("[bot]", true) ||
            !loginPattern.matches(login)) return@mapNotNull null
        Contributor(login, row["avatar_url"]?.jsonPrimitive?.content.orEmpty())
    }

    private fun save(file: AtomicFile, bytes: ByteArray) {
        val stream = file.startWrite()
        try {
            stream.write(bytes)
            file.finishWrite(stream)
        } catch (e: Throwable) {
            file.failWrite(stream)
            throw e
        }
    }

    fun load(publish: (List<Contributor>) -> Unit) {
        val cached = runCatching {
            Json.parseToJsonElement(cache.readFully().decodeToString()).jsonObject.also {
                publish(people(it.getValue("rows").jsonArray))
            }
        }.getOrNull()
        val stamp = cached?.get("checked")?.jsonPrimitive?.longOrNull ?: 0L
        if (System.currentTimeMillis() - stamp in 0L until TimeUnit.HOURS.toMillis(24)) return
        val tag = cached?.get("etag")?.jsonPrimitive?.content
        val request = Request.Builder().url(endpoint).header("Accept", "application/vnd.github+json")
        if (!tag.isNullOrEmpty()) request.header("If-None-Match", tag)
        http.newCall(request.build()).execute().use { response ->
            val unchanged = response.code == 304
            val rows = if (unchanged) {
                requireNotNull(cached).getValue("rows").jsonArray
            } else {
                check(response.isSuccessful)
                Json.parseToJsonElement(requireNotNull(response.body).string()).jsonArray
            }
            val result = people(rows)
            publish(result)
            val record = buildJsonObject {
                put("checked", System.currentTimeMillis())
                put("etag", response.header("ETag") ?: if (unchanged) tag.orEmpty() else "")
                put("rows", rows)
            }
            save(cache, record.toString().encodeToByteArray())
        }
    }

    fun thumbnail(person: Contributor): Bitmap? {
        val url = person.avatar.toHttpUrl()
        require(url.isHttps && url.host == "avatars.githubusercontent.com")
        val target = url.newBuilder().setQueryParameter("s", "96").build()
        val file = AtomicFile(File(avatars, "${person.login}-${target.hashCode()}.img"))
        runCatching { file.openRead().use { BitmapFactory.decodeStream(it) } }.getOrNull()?.let { return it }
        http.newCall(Request.Builder().url(target).build()).execute().use { response ->
            if (!response.isSuccessful) return null
            val source = requireNotNull(response.body).source()
            if (source.request(512L * 1024)) return null
            val bytes = source.readByteArray()
            val bitmap = BitmapFactory.decodeByteArray(bytes, 0, bytes.size) ?: return null
            avatars.mkdirs()
            runCatching { save(file, bytes) }
            return bitmap
        }
    }
}
