package dev.imaterial.cornelia.eris.core.pack

import dev.imaterial.cornelia.eris.bridge.TextureDownload
import java.io.File
import java.io.InputStream
import kotlinx.serialization.json.*

object TextureSync {
    const val INDEX = "textures-index.json"
    internal data class Asset(val path: String, val sha: String, val size: Int)
    internal data class Plan(val prefix: String, val assets: List<Asset>)

    internal fun plan(raw: String, repo: String, commit: String, all: Boolean): Plan {
        val root = Json.parseToJsonElement(raw).jsonObject
        fun JsonObject.string(key: String) = getValue(key).jsonPrimitive.also { require(it.isString) }.content
        require(root["schema_version"] == JsonPrimitive(1))
        require(root.string("raw_host") == "raw.githubusercontent.com")
        require(root.string("upstream_repo") == repo && root.string("upstream_commit") == commit)
        val prefix = root.string("raw_prefix")
        require(prefix == repo.removePrefix("https://github.com/").removeSuffix(".git") + "/$commit/")
        val images = linkedMapOf<String, Asset>()
        fun add(value: JsonElement) {
            val row = value.jsonObject
            val item = Asset(row.string("path"), row.string("sha256"), row.getValue("size_bytes").jsonPrimitive.int)
            TextureDownload.url(prefix, item.path, item.sha, item.size)
            val previous = images.putIfAbsent(item.sha, item)
            require(previous == null || previous.size == item.size)
        }
        root.getValue("atlases").jsonObject.values.forEach(::add)
        if (all) {
            for (key in listOf("textures", "alpha")) root.getValue(key).jsonObject.values.forEach(::add)
            for (rows in root.getValue("duplicates").jsonObject.values) rows.jsonArray.forEach(::add)
        }
        return Plan(prefix, images.values.toList())
    }

    internal fun verifiedPlan(manifest: PackManifest, raw: ByteArray, expected: String, all: Boolean): Plan {
        require(TextureDownload.valid(raw.inputStream(), expected, raw.size)) { "Texture index checksum mismatch" }
        return plan(raw.decodeToString(throwOnInvalidSequence = true),
            requireNotNull(manifest.upstreamRepo), requireNotNull(manifest.upstreamCommit), all)
    }

    /** For SAF, stage a single verified file and commit it before advancing. */
    fun sync(
        manifest: PackManifest, raw: ByteArray, expected: String, all: Boolean, cache: File,
        existing: (String) -> InputStream?, publish: ((File) -> Unit)?,
        progress: (PackProgress) -> Unit,
    ): Int {
        val plan = verifiedPlan(manifest, raw, expected, all)
        val title = if (all) "Download all textures offline" else "Sync UI Atlases"
        val total = plan.assets.sumOf { it.size.toLong() }
        var bytes = 0L
        var changed = 0
        plan.assets.forEachIndexed { i, asset ->
            fun report() = progress(PackProgress(title, i + 1, plan.assets.size,
                asset.path.substringAfterLast('/'), bytes, total, PackProgressUnit.BYTES))
            report()
            val valid = existing(asset.sha + ".png")?.use {
                TextureDownload.valid(it, asset.sha, asset.size)
            } == true
            if (!valid) {
                val file = TextureDownload.ensure(cache, plan.prefix, asset.path, asset.sha, asset.size)
                if (publish != null) {
                    publish(file)
                    file.delete()
                }
                changed++
            }
            bytes += asset.size
            report()
        }
        return changed
    }
}
