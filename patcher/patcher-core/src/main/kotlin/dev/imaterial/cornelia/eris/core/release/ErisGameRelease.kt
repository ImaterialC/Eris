package dev.imaterial.cornelia.eris.core.release

import dev.imaterial.cornelia.eris.core.apk.InputSplitDetector
import dev.imaterial.cornelia.eris.core.pack.GitHubReleaseClient
import dev.imaterial.cornelia.eris.core.pack.TierDownloader
import dev.imaterial.cornelia.eris.core.source.*
import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable
import kotlinx.serialization.json.Json
import okhttp3.Request
import java.io.File

@Serializable
data class ErisGameRelease(
    @SerialName("schema_version") val schema: Int,
    @SerialName("package_name") val packageName: String,
    @SerialName("game_version_name") val version: String,
    @SerialName("game_version_code") val code: Long,
    @SerialName("build_revision") val revision: Long,
    @SerialName("runtime_version") val runtimeVersion: String,
    @SerialName("runtime_sha256") val runtimeSha256: String,
    @SerialName("bridge_dex_sha256") val bridgeSha256: String,
    @SerialName("signer_sha256") val signerSha256: String,
    @SerialName("storage_mode") val storage: String,
    val xapk: Xapk,
) {
    @Serializable
    data class Xapk(val asset: String, @SerialName("size_bytes") val size: Long, val sha256: String)

    private fun validate(pin: String) {
        require(validPin(pin) && signerSha256 == pin) { "Track B is disabled or its signing key changed" }
        require(schema == 1 && packageName == InputSplitDetector.PRICONNE_JP_PACKAGE &&
            code > 0 && revision > 0 && storage == "android_media" &&
            GAME_VERSION.matches(version) && GAME_VERSION.matches(runtimeVersion) &&
            listOf(runtimeSha256, bridgeSha256, xapk.sha256).all { sha.matches(it) } &&
            xapk.size in 1..MAX_GAME_BYTES && xapk.asset == "eris-priconne-jp-$version-r$revision.xapk") {
            "Invalid Eris game release manifest"
        }
    }

    fun download(pin: String, dest: File, progress: (Long, Long) -> Unit) {
        validate(pin)
        TierDownloader(http).downloadVerifiedFile(ROOT + xapk.asset, "Priconne JP", xapk.size,
            xapk.sha256, dest, onProgress = progress)
    }

    companion object {
        private const val ROOT = "https://github.com/ImaterialC/Eris-Release/releases/download/game-jp-latest/"
        private val sha = Regex("[0-9a-f]{64}")
        private val http by lazy { GitHubReleaseClient.defaultClient().newBuilder().followSslRedirects(false).build() }

        fun validPin(pin: String) = sha.matches(pin) && pin != GameApks.CYGAMES_JP_SHA256

        fun parse(raw: String, pin: String) = Json.decodeFromString<ErisGameRelease>(raw).also { it.validate(pin) }

        fun fetch(pin: String): ErisGameRelease {
            require(validPin(pin)) { "Track B is disabled in this build" }
            return parse(http.gameMetadata(Request.Builder().url(ROOT + "eris-game.json").build()), pin)
        }
    }
}
