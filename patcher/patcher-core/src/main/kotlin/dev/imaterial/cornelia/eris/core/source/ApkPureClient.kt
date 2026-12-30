package dev.imaterial.cornelia.eris.core.source

import dev.imaterial.cornelia.eris.core.apk.InputSplitDetector.PRICONNE_JP_PACKAGE
import dev.imaterial.cornelia.eris.core.pack.GitHubReleaseClient
import kotlinx.serialization.json.*
import okhttp3.Dns
import okhttp3.HttpUrl.Companion.toHttpUrl
import okhttp3.HttpUrl.Companion.toHttpUrlOrNull
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.dnsoverhttps.DnsOverHttps
import java.io.File
import java.io.IOException
import java.security.cert.CertificateException
import javax.net.ssl.SSLHandshakeException
import javax.net.ssl.SSLPeerUnverifiedException

internal const val MAX_GAME_BYTES = 2_000_000_000L
internal val GAME_VERSION = Regex("""[0-9]+(?:[.][0-9]+){1,3}""")

internal fun OkHttpClient.gameMetadata(request: Request): String =
    newCall(request).execute().use { response ->
        check(response.isSuccessful) { "Game metadata unavailable (HTTP ${response.code})" }
        val bytes = response.peekBody(4_194_305).bytes()
        require(bytes.size <= 4_194_304) { "Game metadata too large" }
        bytes.decodeToString(throwOnInvalidSequence = true)
    }

class ApkPureClient(
    private val http: OkHttpClient = GitHubReleaseClient.defaultClient().newBuilder()
        .followSslRedirects(false).build(),
) {
    data class Asset(val code: Long, val version: String, val size: Long, val url: String)

    fun fetchLatestMetadata(): Asset {
        val request = Request.Builder()
            .url("https://tapi.pureapk.com/v3/get_app_his_version?package_name=$PRICONNE_JP_PACKAGE&hl=en")
            .header("User-Agent", AGENT)
            .header("Ual-Access-Businessid", "projecta")
            .header("Ual-Access-ProjectA", """{"device_info":{"abis":["arm64-v8a"],"language":"en-US","os_ver":"35"}}""")
            .build()
        val client = http.newBuilder().followRedirects(false).build()
        val raw = try {
            client.gameMetadata(request)
        } catch (first: IOException) {
            if (first !is SSLPeerUnverifiedException && !(first is SSLHandshakeException &&
                    generateSequence<Throwable>(first) { it.cause }.any { it is CertificateException })) throw first

            // The affected IPv4 resolver aliases tapi to an unrelated, expired host.
            // Retry only this hostname. Keep the original URL, SNI and all TLS checks.
            val dns = DnsOverHttps.Builder().client(client)
                .url("https://dns.google/dns-query".toHttpUrl()).build()
            val retry = client.newBuilder().dns(object : Dns {
                override fun lookup(hostname: String) =
                    if (hostname == request.url.host) dns.lookup(hostname) else client.dns.lookup(hostname)
            }).build()
            try {
                retry.gameMetadata(request)
            } catch (failure: IOException) {
                failure.addSuppressed(first)
                throw failure
            }
        }
        return parse(raw)
    }

    fun download(asset: Asset, dest: File, progress: (Long, Long) -> Unit) {
        require(validUrl(asset.url) && asset.size in 1..MAX_GAME_BYTES)
        val request = Request.Builder().url(asset.url).header("User-Agent", AGENT).build()
        http.newCall(request).execute().use { response ->
            check(response.isSuccessful) { "APKPure download failed (HTTP ${response.code})" }
            val input = requireNotNull(response.body).byteStream()
            dest.outputStream().use { out ->
                val buffer = ByteArray(256 * 1024)
                var done = 0L
                while (true) {
                    val n = input.read(buffer)
                    if (n < 0) break
                    done += n
                    require(done <= asset.size) { "APKPure download exceeded declared size" }
                    out.write(buffer, 0, n)
                    progress(done, asset.size)
                }
                require(done == asset.size) { "Incomplete APKPure download" }
            }
        }
    }

    companion object {
        private const val AGENT = "Dalvik/2.1.0 (Linux; U; Android 15; Pixel 4a (5G) Build/BP1A.250505.005); APKPure/3.20.53 (Aegon)"

        private fun validUrl(url: String) = url.toHttpUrlOrNull()?.run {
            isHttps && host == "data.winudf.com" && port == 443 && username.isEmpty() &&
                password.isEmpty() && fragment == null && encodedPath.startsWith("/")
        } == true

        fun parse(raw: String): Asset {
            val root = Json.parseToJsonElement(raw).jsonObject
            require(root["retcode"]?.jsonPrimitive?.content.let { it == null || it == "0" }) {
                "APKPure rejected the request"
            }
            // The live endpoint returns both version_code and size as decimal strings.
            fun JsonObject.field(key: String) = (get(key) as? JsonPrimitive)?.contentOrNull
            fun JsonObject.decimal(key: String, digits: Int) = field(key)
                ?.takeIf { it.length in 1..digits && it.all { c -> c in '0'..'9' } }?.toLongOrNull()
            return root["version_list"]?.jsonArray?.mapNotNull { item ->
                val entry = item as? JsonObject ?: return@mapNotNull null
                if ("package_name" in entry && entry.field("package_name") != PRICONNE_JP_PACKAGE) return@mapNotNull null
                val code = entry.decimal("version_code", 19) ?: return@mapNotNull null
                val version = (entry["version_name"] as? JsonPrimitive)?.takeIf { it.isString }?.content
                    ?: return@mapNotNull null
                val asset = entry["asset"] as? JsonObject ?: return@mapNotNull null
                val size = asset.decimal("size", 10) ?: return@mapNotNull null
                val url = asset.field("url") ?: return@mapNotNull null
                if (code <= 0 || size !in 1..MAX_GAME_BYTES || !GAME_VERSION.matches(version) ||
                    asset.field("type") !in setOf("XAPK", "APK") || !validUrl(url)) return@mapNotNull null
                Asset(code, version, size, url)
            }?.maxByOrNull { it.code } ?: error("No usable Priconne JP download on APKPure")
        }
    }
}
