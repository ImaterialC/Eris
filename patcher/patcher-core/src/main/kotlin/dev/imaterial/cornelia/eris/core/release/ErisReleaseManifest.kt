package dev.imaterial.cornelia.eris.core.release

import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable
import kotlinx.serialization.json.Json

enum class UpdateChannel(val id: String, val label: String) {
    STABLE("stable", "Stable"),
    NIGHTLY("nightly", "Nightly"),
    ;

    companion object {
        fun fromIdOrNull(raw: String?): UpdateChannel? =
            entries.firstOrNull { it.id.equals(raw?.trim(), ignoreCase = true) }
    }
}

@Serializable
data class ErisReleaseManifest(
    @SerialName("schema_version") val schemaVersion: Int,
    val channel: String,
    val tag: String,
    @SerialName("commit_sha") val commitSha: String,
    @SerialName("published_at") val publishedAt: String,
    @SerialName("release_url") val releaseUrl: String? = null,
    val notes: String = "",
    val app: AppReleaseInfo,
    val runtime: RuntimeReleaseInfo,
    val cli: ReleaseAsset? = null,
)

@Serializable
data class AppReleaseInfo(
    @SerialName("version_name") val versionName: String,
    @SerialName("version_code") val versionCode: Int,
    @SerialName("signer_sha256") val signerSha256: String,
    val flavors: AppFlavorArtifacts,
)

@Serializable
data class AppFlavorArtifacts(
    val senbei: AppFlavorArtifact,
    @SerialName("agpl_free") val agplFree: AppFlavorArtifact,
) {
    fun forSenbei(includeSenbei: Boolean): AppFlavorArtifact = if (includeSenbei) senbei else agplFree
}

@Serializable
data class AppFlavorArtifact(
    val asset: String,
    @SerialName("size_bytes") val sizeBytes: Long,
    val sha256: String,
    @SerialName("senbei_jni_sha256") val senbeiJniSha256: String? = null,
)

@Serializable
data class RuntimeReleaseInfo(
    val version: String,
    @SerialName("commit_sha") val commitSha: String,
    @SerialName("arm64_v8a") val arm64V8a: ReleaseAsset,
)

@Serializable
data class ReleaseAsset(
    val asset: String,
    @SerialName("size_bytes") val sizeBytes: Long,
    val sha256: String,
)

object ErisReleaseManifestParser {
    private val ASSET_REGEX = Regex("^[A-Za-z0-9._-]+$")
    private val SHA256_REGEX = Regex("^[0-9a-f]{64}$")
    private val COMMIT_REGEX = Regex("^[0-9a-f]{40}$")
    private val RELEASE_URL_REGEX = Regex("^https://github\\.com/ImaterialC/Eris-Release/releases/tag/[A-Za-z0-9._-]+$")

    val json: Json = Json {
        ignoreUnknownKeys = true
        prettyPrint = true
    }

    fun parse(rawJson: String): ErisReleaseManifest {
        val manifest = json.decodeFromString<ErisReleaseManifest>(rawJson)
        require(manifest.schemaVersion == 1) {
            "Unsupported eris-release.json schema_version=${manifest.schemaVersion} (expected 1)"
        }
        require(UpdateChannel.fromIdOrNull(manifest.channel) != null) {
            "Unsupported release channel '${manifest.channel}'"
        }
        require(ASSET_REGEX.matches(manifest.tag)) { "Invalid release tag '${manifest.tag}'" }
        require(COMMIT_REGEX.matches(manifest.commitSha)) { "Invalid commit_sha '${manifest.commitSha}'" }
        manifest.releaseUrl?.let { url ->
            require(RELEASE_URL_REGEX.matches(url)) { "Invalid release_url '$url'" }
        }
        require(manifest.app.versionName.isNotBlank()) { "Blank app.version_name" }
        require(manifest.app.versionCode >= 1) { "Invalid app.version_code=${manifest.app.versionCode}" }
        require(SHA256_REGEX.matches(manifest.app.signerSha256)) { "Invalid app.signer_sha256" }

        validateFlavor(manifest.app.flavors.senbei, requireSenbeiJni = true)
        validateFlavor(manifest.app.flavors.agplFree, requireSenbeiJni = false)

        require(manifest.runtime.version.isNotBlank()) { "Blank runtime.version" }
        require(COMMIT_REGEX.matches(manifest.runtime.commitSha)) { "Invalid runtime.commit_sha" }
        validateAsset(manifest.runtime.arm64V8a)
        manifest.cli?.let(::validateAsset)

        return manifest
    }

    private fun validateFlavor(flavor: AppFlavorArtifact, requireSenbeiJni: Boolean) {
        require(ASSET_REGEX.matches(flavor.asset) && flavor.asset.endsWith(".apk", ignoreCase = true)) {
            "Invalid APK asset name '${flavor.asset}'"
        }
        require(flavor.sizeBytes > 0L) { "Invalid APK size_bytes=${flavor.sizeBytes}" }
        require(SHA256_REGEX.matches(flavor.sha256)) { "Invalid APK sha256 for '${flavor.asset}'" }
        if (requireSenbeiJni) {
            require(flavor.senbeiJniSha256 != null && SHA256_REGEX.matches(flavor.senbeiJniSha256)) {
                "Missing or invalid senbei_jni_sha256"
            }
        }
    }

    private fun validateAsset(asset: ReleaseAsset) {
        require(ASSET_REGEX.matches(asset.asset)) { "Invalid release asset name '${asset.asset}'" }
        require(asset.sizeBytes > 0L) { "Invalid release asset size_bytes=${asset.sizeBytes}" }
        require(SHA256_REGEX.matches(asset.sha256)) { "Invalid sha256 for '${asset.asset}'" }
    }
}
