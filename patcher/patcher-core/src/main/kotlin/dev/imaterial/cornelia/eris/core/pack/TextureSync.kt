package dev.imaterial.cornelia.eris.core.pack

import dev.imaterial.cornelia.eris.bridge.TextureDownload
import java.io.File
import java.io.InputStream
import java.io.IOException
import java.security.MessageDigest
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicInteger
import java.util.zip.ZipFile
import kotlinx.coroutines.*
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import okhttp3.OkHttpClient
import okhttp3.Request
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
            require(!item.path.contains("/foramd/", ignoreCase = true)) { "Unsupported ForAMD texture" }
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

    const val BULK_THRESHOLD = 1_000
    private const val WORKERS = 5
    private const val FAILURE_LIMIT = 15
    private const val HEADROOM = 150L shl 20

    enum class Choice { BUNDLE, PARALLEL, CANCEL }

    data class BulkOffer(
        val missingCount: Int, val missingBytes: Long,
        val filename: String?, val archiveBytes: Long, val availableBytes: Long,
    ) {
        val requiredBytes get() = archiveBytes + missingBytes + HEADROOM
        val canDownload get() = filename != null && availableBytes >= requiredBytes
    }

    internal data class MissingSummary(val totalAssets: Int, val missingAssets: List<Asset>) {
        val missingBytes = missingAssets.sumOf { it.size.toLong() }
        fun needsChoice(all: Boolean) = all && missingAssets.size > BULK_THRESHOLD
    }

    internal suspend fun inspectMissing(
        plan: Plan, existing: (String) -> InputStream?, progress: (PackProgress) -> Unit,
    ): MissingSummary {
        val missing = mutableListOf<Asset>()
        plan.assets.forEachIndexed { i, asset ->
            currentCoroutineContext().ensureActive()
            val valid = existing(asset.sha + ".png")?.use {
                TextureDownload.valid(it, asset.sha, asset.size)
            } == true
            if (!valid) missing.add(asset)
            progress(PackProgress("Checking offline textures", 1, 1, "Verifying cache",
                i + 1L, plan.assets.size.toLong(), PackProgressUnit.FILES))
        }
        return MissingSummary(plan.assets.size, missing)
    }

    fun cleanupStaleUpdates(cacheDir: File) = PriconneReleaseArchive.cleanupStaleUpdates(cacheDir)

    suspend fun sync(
        manifest: PackManifest, raw: ByteArray, expected: String, all: Boolean, cache: File,
        cacheDir: File, existing: (String) -> InputStream?, publish: ((File) -> Unit)?,
        choose: suspend (BulkOffer) -> Choice, progress: (PackProgress) -> Unit,
    ): Int? = withContext(Dispatchers.IO) {
        val plan = verifiedPlan(manifest, raw, expected, all)
        val missing = inspectMissing(plan, existing, progress)
        if (missing.missingAssets.isEmpty()) return@withContext 0
        val scratch = File(cacheDir, "texture_sync")
        check(scratch.mkdirs() || scratch.isDirectory) { "Cannot create texture staging directory" }
        check(cache.mkdirs() || cache.isDirectory) { "Cannot create texture cache" }
        val client = PriconneReleaseArchive.sharedClient
        val archive = PriconneReleaseArchive(client)
        val release = if (missing.needsChoice(all)) {
            progress(PackProgress("Checking release bundle", 1, 1, "Looking up the original ZIP"))
            val asset = archive.resolve(requireNotNull(manifest.upstreamRepo))
            fun offer() = BulkOffer(missing.missingAssets.size, missing.missingBytes,
                asset?.filename, asset?.size ?: 0L, minOf(scratch.usableSpace, cache.usableSpace))
            when (choose(offer())) {
                Choice.CANCEL -> return@withContext null
                Choice.BUNDLE -> asset?.takeIf { offer().canDownload }
                Choice.PARALLEL -> null
            }
        } else null
        val destination = Destination(cache, publish)
        val remaining = missing.missingAssets.associateByTo(linkedMapOf()) { it.sha }
        if (release != null) seed(archive, release, scratch, remaining, destination, progress)
        val seeded = missing.missingAssets.size - remaining.size
        if (remaining.isNotEmpty()) {
            delta(client, plan.prefix, remaining.values.toList(), scratch, destination, seeded, progress,
                afterBundle = release != null)
        }
        missing.missingAssets.size
    }

    // Local storage errors must not trigger network retries or a second provider write.
    private inline fun <T> localWrite(block: () -> T): T = try {
        block()
    } catch (e: IOException) {
        throw IllegalStateException("Cannot save offline textures. Check storage space and access.", e)
    }

    internal class Destination(private val cache: File, private val publish: ((File) -> Unit)?) {
        private val writer = Mutex()

        suspend fun commit(staged: File, asset: Asset) {
            currentCoroutineContext().ensureActive()
            val target = File(cache, asset.sha + ".png")
            check(target.canonicalFile == File(cache.canonicalFile, target.name)) { "Unsafe texture cache entry" }
            if (publish != null) {
                writer.withLock {
                    check(staged.renameTo(target)) { "Cannot stage provider texture" }
                    try {
                        publish.invoke(target)
                    } finally {
                        target.delete()
                    }
                }
            } else if (!staged.renameTo(target)) {
                // App cache and Android/media may be different mounts even on shared userdata.
                val local = File.createTempFile("eris-", ".part", cache)
                try {
                    staged.inputStream().use { input ->
                        local.outputStream().use { output ->
                            check(input.copyTo(output) == asset.size.toLong())
                            output.fd.sync()
                        }
                    }
                    check(local.renameTo(target)) { "Cannot publish offline texture" }
                } finally {
                    local.delete()
                }
            }
        }
    }

    internal suspend fun seed(
        archive: PriconneReleaseArchive, release: PriconneReleaseArchive.Asset,
        scratch: File, remaining: MutableMap<String, Asset>, destination: Destination,
        progress: (PackProgress) -> Unit,
    ) {
        val file = File(scratch, "priconne-release-${release.tag}.zip")
        val part = File(scratch, "${file.name}.part")
        val staged = File(scratch, "${file.name}.entry")
        val title = "Download all textures offline"
        try {
            archive.download(release, part) { bytes ->
                progress(PackProgress(title, 1, 3, release.filename, bytes, release.size, PackProgressUnit.BYTES))
            }
            if (!part.renameTo(file)) throw IOException("Cannot finalize release ZIP")
            ZipFile(file).use { zip ->
                seedEntries(zip, staged, remaining, destination) { scanned ->
                    progress(PackProgress(title, 2, 3, "Checking images", scanned, zip.size().toLong(),
                        PackProgressUnit.FILES, "${remaining.size} remaining"))
                }
            }
        } catch (_: IOException) {
            // A failed accelerator never invalidates already verified cache hits.
            currentCoroutineContext().ensureActive()
            progress(PackProgress(title, 3, 3, "Release unavailable. Continuing per file."))
        } finally {
            staged.delete()
            part.delete()
            file.delete()
        }
    }

    internal suspend fun seedEntries(
        zip: ZipFile, staged: File, remaining: MutableMap<String, Asset>, destination: Destination,
        progress: (Long) -> Unit,
    ) {
        val neededBySize = mutableMapOf<Long, MutableMap<String, Asset>>()
        remaining.values.forEach { neededBySize.getOrPut(it.size.toLong()) { mutableMapOf() }[it.sha] = it }
        val digest = MessageDigest.getInstance("SHA-256")
        val buffer = ByteArray(65536)
        val entries = zip.entries()
        var scanned = 0L
        while (remaining.isNotEmpty() && entries.hasMoreElements()) {
            currentCoroutineContext().ensureActive()
            val entry = entries.nextElement()
            progress(++scanned)
            if (entry.isDirectory) continue
            val bucket = neededBySize[entry.size] ?: continue
            val name = "/" + entry.name.replace('\\', '/').lowercase()
            if ("/foramd/" in name || !(name.endsWith(".png") || name.endsWith(".jpg") || name.endsWith(".jpeg"))) continue
            digest.reset()
            zip.getInputStream(entry).use { input ->
                staged.outputStream().use { out ->
                    var bytes = 0L
                    while (true) {
                        currentCoroutineContext().ensureActive()
                        val n = input.read(buffer)
                        if (n < 0) break
                        bytes += n
                        if (bytes > entry.size) throw IOException("Oversized ZIP entry")
                        digest.update(buffer, 0, n)
                        out.write(buffer, 0, n)
                    }
                    if (bytes != entry.size) throw IOException("Truncated ZIP entry")
                }
            }
            val asset = bucket[digest.digest().toHexString()] ?: continue
            localWrite { destination.commit(staged, asset) }
            remaining.remove(asset.sha)
            bucket.remove(asset.sha)
            if (bucket.isEmpty()) neededBySize.remove(entry.size)
        }
    }

    private suspend fun downloadOne(client: OkHttpClient, prefix: String, asset: Asset, staged: File): Boolean {
        val url = TextureDownload.url(prefix, asset.path, asset.sha, asset.size)
        val request = Request.Builder().url(url).header("Accept-Encoding", "identity").build()
        val context = currentCoroutineContext()
        return client.textureRequest(request) { response ->
            if (response.code == 429 || response.code in 500..599) throw IOException("Texture HTTP ${response.code}")
            val body = response.body
            if (response.code != 200 || body == null ||
                (body.contentLength() >= 0 && body.contentLength() != asset.size.toLong())) return@textureRequest false
            val input = body.byteStream()
            localWrite { staged.outputStream() }.use { out ->
                val buffer = ByteArray(65536)
                var total = 0
                while (true) {
                    context.ensureActive()
                    val n = input.read(buffer)
                    if (n < 0) break
                    total += n
                    if (total > asset.size) return@textureRequest false
                    localWrite { out.write(buffer, 0, n) }
                }
                if (total != asset.size) throw IOException("Truncated texture")
            }
            localWrite { staged.inputStream().use { TextureDownload.valid(it, asset.sha, asset.size) } }
        }
    }

    internal suspend fun delta(
        client: OkHttpClient, prefix: String, assets: List<Asset>, scratch: File,
        destination: Destination, seeded: Int, progress: (PackProgress) -> Unit,
        afterBundle: Boolean = false,
        backoff: suspend (Long) -> Unit = { delay(it) },
    ) {
        val cursor = AtomicInteger()
        val failures = AtomicInteger()
        val stopped = AtomicBoolean()
        val updates = Mutex()
        var done = 0
        var bytes = 0L
        val total = assets.sumOf { it.size.toLong() }
        val stage = if (afterBundle) 3 else 1
        fun report() = progress(PackProgress("Parallel texture download", stage, stage,
            "$done / ${assets.size} files", bytes, total, PackProgressUnit.BYTES))
        report()
        suspend fun fetch(asset: Asset, staged: File): Boolean {
            for (attempt in 0..2) {
                currentCoroutineContext().ensureActive()
                if (stopped.get()) return false
                try {
                    val valid = downloadOne(client, prefix, asset, staged)
                    failures.set(0)
                    return valid
                } catch (_: IOException) {
                    currentCoroutineContext().ensureActive()
                    if (failures.incrementAndGet() >= FAILURE_LIMIT) stopped.set(true)
                    if (stopped.get() || attempt == 2) return false
                    backoff(if (attempt == 0) 500L else 1500L)
                }
            }
            return false
        }
        coroutineScope {
            repeat(minOf(WORKERS, assets.size)) {
                launch(Dispatchers.IO) {
                    val staged = File.createTempFile("texture-", ".part", scratch)
                    try {
                        while (!stopped.get()) {
                            ensureActive()
                            val asset = assets.getOrNull(cursor.getAndIncrement()) ?: break
                            if (!fetch(asset, staged)) continue
                            destination.commit(staged, asset)
                            updates.withLock {
                                done++
                                bytes += asset.size
                                report()
                            }
                        }
                    } finally {
                        staged.delete()
                    }
                }
            }
        }
        if (done != assets.size) {
            val reason = if (stopped.get()) "Stopped after 15 consecutive network failures." else "Some textures failed verification or download."
            throw IOException("$reason ${seeded + done} downloaded, ${assets.size - done} remaining. Tap again to resume.")
        }
    }
}
