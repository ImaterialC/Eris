package dev.imaterial.cornelia.eris.core.pack

import dev.imaterial.cornelia.eris.bridge.TextureDownload
import java.io.File
import java.io.InputStream
import kotlinx.serialization.json.*

object TextureSync {
    const val INDEX = "textures-index.json"
    const val SCOPED = "textures-index.scoped.json"
    fun index(manifest: PackManifest) =
        if (manifest.capabilities?.scopedTextures == true) SCOPED else INDEX

    fun readIndex(input: InputStream): ByteArray {
        val out = java.io.ByteArrayOutputStream()
        val buffer = ByteArray(65536)
        while (true) {
            val n = input.read(buffer)
            if (n < 0) break
            require(n > 0 && out.size() + n <= (32 shl 20)) { "Invalid texture index length" }
            out.write(buffer, 0, n)
        }
        return out.toByteArray()
    }

    data class ScopeInfo(
        val pack: String, val revision: String, val count: Int, val defaults: Set<String>,
        val blocked: Set<String>, val hints: Set<String>, val available: Set<String>
    )

    private fun scopeInfo(root: JsonObject, identity: String): ScopeInfo {
        val rules = root.getValue("scope_rules").jsonObject
        fun names(key: String): Set<String> {
            val values = rules.getValue(key).jsonArray.map {
                it.jsonPrimitive.also { v -> require(v.isString && v.content.isNotEmpty()) }.content
            }
            return values.toSet().also { require(it.size == values.size) }
        }
        val revision = rules.getValue("revision").jsonPrimitive.content
        require(revision.matches(Regex("[a-f0-9]{64}")))
        val defaults = names("defaults")
        val blocked = names("blocked")
        val flat = root.getValue("textures").jsonObject
        val scoped = root.getValue("duplicates").jsonObject
        require(defaults == blocked + scoped.keys && blocked.intersect(scoped.keys).isEmpty())
        require(defaults.intersect(flat.keys).isEmpty() && root.getValue("alpha").jsonObject.isEmpty())
        require(root.getValue("alpha_prefixes").jsonArray.isEmpty())
        val hints = mutableSetOf<String>()
        fun checkRow(row: JsonObject, required: Boolean, used: MutableSet<String>) {
            val slots = row.getValue("slots").jsonArray.map { it.jsonPrimitive.content }
            require(slots == listOf("main") || slots == listOf("main", "alpha"))
            val scopes = row["bundle_scopes"]?.jsonArray?.map { it.jsonPrimitive.content }
            if (scopes == null) {
                require(!required && "bundle_scope" !in row && "scope_mutable" !in row)
                return
            }
            require(scopes.isNotEmpty() && scopes == scopes.distinct().sorted())
            require(scopes.first() == row.getValue("bundle_scope").jsonPrimitive.content)
            require(row.getValue("scope_source").jsonPrimitive.content.isNotBlank())
            val seasonal = row.getValue("scope_mutable").jsonPrimitive.also { require(!it.isString) }.boolean
            if (!seasonal) require("jp_sig8" !in row)
            val sig = Regex("[a-f0-9]{512}")
            if (required) require(row.getValue("sig8").jsonPrimitive.content.matches(sig))
            if (seasonal) require(required && scopes.size == 1 && row.getValue("jp_sig8").jsonPrimitive.content.matches(sig))
            for (scope in scopes) {
                require(scope.split('/').none { it in setOf("", ".", "..") })
                require(!scope.startsWith("a/") && !scope.startsWith("b/") && !scope.endsWith(".unity3d"))
                require(scope.none { it in 'A'..'Z' || it.code < 32 || it in "\\:?#%" })
                if (seasonal) {
                    require(scope !in used && used.add(scope + "\u0000" + row.getValue("jp_sig8").jsonPrimitive.content))
                    used.add(scope + "\u0000")
                } else require(scope + "\u0000" !in used && used.add(scope))
            }
        }
        for ((name, value) in flat) {
            checkRow(value.jsonObject, false, mutableSetOf())
            if ("bundle_scopes" in value.jsonObject) hints.add(name)
        }
        for (value in scoped.values) {
            require(value.jsonArray.isNotEmpty())
            val used = mutableSetOf<String>()
            value.jsonArray.forEach { checkRow(it.jsonObject, true, used) }
        }
        val count = root.getValue("atlases").jsonObject.size + flat.size + scoped.values.sumOf { it.jsonArray.size }
        return ScopeInfo(identity, revision, count, defaults, blocked, hints, flat.keys + scoped.keys)
    }

    fun verifiedScopes(manifest: PackManifest, raw: ByteArray, expected: String): ScopeInfo {
        require(index(manifest) == SCOPED)
        return requireNotNull(verifiedPlan(manifest, raw, expected, true).scopes)
    }

    internal data class Asset(val path: String, val sha: String, val size: Int)
    internal data class Plan(val prefix: String, val assets: List<Asset>, val scopes: ScopeInfo? = null)

    internal fun plan(raw: String, repo: String, commit: String, all: Boolean, identity: String? = null): Plan {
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
        return Plan(prefix, images.values.toList(), identity?.let { scopeInfo(root, it) })
    }

    internal fun verifiedPlan(manifest: PackManifest, raw: ByteArray, expected: String, all: Boolean,
                              file: String = index(manifest)): Plan {
        require(raw.size in 1..(32 shl 20))
        val identity = if (file == SCOPED) {
            require(expected == manifest.capabilities?.scopedTextureSha)
            requireNotNull(manifest.tiers).core.sha256 + "/" + expected
        } else null
        require(TextureDownload.valid(raw.inputStream(), expected, raw.size)) { "Texture index checksum mismatch" }
        val text = raw.decodeToString(throwOnInvalidSequence = true)
        val result = plan(text, requireNotNull(manifest.upstreamRepo), requireNotNull(manifest.upstreamCommit), all, identity)
        if (identity != null) require(result.scopes?.count == manifest.capabilities?.scopedTextureCount)
        return result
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
