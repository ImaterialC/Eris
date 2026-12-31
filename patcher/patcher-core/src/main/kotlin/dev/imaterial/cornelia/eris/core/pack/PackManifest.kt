package dev.imaterial.cornelia.eris.core.pack

import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable
import kotlinx.serialization.json.Json

@Serializable
data class PackManifest(
    @SerialName("schema_version") val schemaVersion: Int,
    val id: String,
    val name: String,
    val language: String,
    @SerialName("language_name") val languageName: String? = null,
    val version: String,
    val author: String,
    val license: String? = null,
    val credits: List<String> = emptyList(),
    @SerialName("upstream_repo") val upstreamRepo: String? = null,
    @SerialName("upstream_commit") val upstreamCommit: String? = null,
    @SerialName("min_runtime_version") val minRuntimeVersion: String,
    @SerialName("target_game") val targetGame: TargetGame? = null,
    @SerialName("generated_at") val generatedAt: String,
    val counts: PackCounts,
    val tiers: PackTiers? = null,
    val capabilities: PackManifestCapabilities? = null,
    val embedded: Boolean = false,
    @SerialName("checksums_file") val checksumsFile: String? = null,
)

@Serializable
data class PackManifestCapabilities(
    @SerialName("android_story_bundles") val androidStoryBundles: Int? = null,
    @SerialName("full_stories") val fullStories: Boolean? = null,
    @SerialName("truth_version") val truthVersion: String? = null,
    @SerialName("compiler_sha") val compilerSha: String? = null,
    @SerialName("textures_index") val texturesIndex: Boolean = false,
    @SerialName("ui_regex") val uiRegex: Boolean = false,
    @SerialName("unit_aliases") val unitAliases: Boolean = false,
    @SerialName("scoped_textures") val scopedTextures: Boolean = false,
    @SerialName("scoped_texture_sha256") val scopedTextureSha: String? = null,
    @SerialName("scoped_texture_count") val scopedTextureCount: Int = 0,
    @SerialName("story_timelines_pack") val storyTimelinesPack: Boolean = false,
    @SerialName("story_timelines_sha256") val storyTimelinesSha: String? = null,
)

@Serializable
data class TargetGame(
    @SerialName("package") val packageName: String,
    @SerialName("unity_major") val unityMajor: Int,
)

@Serializable
data class PackCounts(
    @SerialName("master_tables") val masterTables: Int = 0,
    @SerialName("master_entries") val masterEntries: Int = 0,
    @SerialName("const_text") val constText: Int = 0,
    @SerialName("ui_paths") val uiPaths: Int = 0,
    @SerialName("ui_path_entries") val uiPathEntries: Int = 0,
    @SerialName("story_dict") val storyDict: Int = 0,
    val stories: Int = 0,
    @SerialName("text_settings") val textSettings: Int = 0,
    val fonts: Int = 0,
    val bundles: Int = 0,
    @SerialName("atlas_pngs") val atlasPngs: Int = 0,
    @SerialName("atlas_jsons") val atlasJsons: Int = 0,
    val texture2d: Int = 0,
    @SerialName("textures_index") val texturesIndex: Int = 0,
    @SerialName("duplicate_textures") val duplicateTextures: Int = 0,
    val alpha: Int = 0,
    @SerialName("ui_regex") val uiRegex: Int = 0,
    @SerialName("unit_aliases") val unitAliases: Int = 0,
)

@Serializable
data class PackTiers(
    val core: TierDescriptor,
    val textures: TierDescriptor? = null,
)

@Serializable
data class TierDescriptor(
    val archive: String,
    @SerialName("size_bytes") val sizeBytes: Long,
    val sha256: String,
    val required: Boolean,
    @SerialName("file_count") val fileCount: Int,
    @SerialName("checksums_file") val checksumsFile: String,
)

@Serializable
data class InstalledPackState(
    @SerialName("repo_url") val repoUrl: String? = null,
    @SerialName("pack_id") val packId: String,
    val version: String,
    @SerialName("core_sha256") val coreSha256: String,
    @SerialName("textures_sha256") val texturesSha256: String? = null,
    @SerialName("textures_enabled") val texturesEnabled: Boolean = false,
)

object PackManifestParser {
    val json: Json = Json {
        ignoreUnknownKeys = true
        prettyPrint = true
    }

    fun parseOuter(rawJson: String): PackManifest {
        val manifest = json.decodeFromString<PackManifest>(rawJson)
        require(manifest.schemaVersion == 1) {
            "Unsupported eris-pack.json schema_version=${manifest.schemaVersion} (expected 1)"
        }
        require(manifest.tiers != null) {
            "Outer eris-pack.json is missing required 'tiers' object"
        }
        // These names become both download URLs and local files before ZIP extraction.
        for (tier in listOfNotNull(manifest.tiers.core, manifest.tiers.textures)) {
            require(Regex("[A-Za-z0-9._-]+[.]zip").matches(tier.archive)) { "Invalid tier archive name" }
            require(Regex("[A-Za-z0-9._-]+[.]json").matches(tier.checksumsFile) &&
                tier.checksumsFile !in setOf("eris-pack.json", "installed-state.json")) {
                "Invalid tier checksums name"
            }
        }
        return manifest
    }

    fun parseEmbedded(rawJson: String): PackManifest {
        val manifest = json.decodeFromString<PackManifest>(rawJson)
        require(manifest.schemaVersion == 1) {
            "Unsupported embedded eris-pack.json schema_version=${manifest.schemaVersion} (expected 1)"
        }
        return manifest
    }

    fun isRuntimeVersionCompatible(currentVersion: String, minVersion: String): Boolean {
        if (minVersion.isBlank()) return true
        val cur = parseSemver(currentVersion)
        val req = parseSemver(minVersion)
        for (i in 0..2) {
            if (cur[i] != req[i]) return cur[i] > req[i]
        }
        return true
    }

    private fun parseSemver(raw: String): IntArray {
        val clean = raw.trim().removePrefix("v").removePrefix("V")
        val parts = clean.split('.')
        return IntArray(3) { idx ->
            parts.getOrNull(idx)
                ?.takeWhile { it.isDigit() }
                ?.toIntOrNull()
                ?: 0
        }
    }
}
