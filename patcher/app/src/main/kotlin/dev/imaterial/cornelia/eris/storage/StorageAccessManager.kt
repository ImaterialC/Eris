package dev.imaterial.cornelia.eris.storage

import android.Manifest
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.net.Uri
import android.os.Build
import android.os.Environment
import android.os.ParcelFileDescriptor
import android.provider.DocumentsContract
import android.provider.OpenableColumns
import android.system.ErrnoException
import android.system.Os
import android.system.OsConstants
import android.util.JsonReader
import androidx.documentfile.provider.DocumentFile
import dev.imaterial.cornelia.eris.BuildConfig
import dev.imaterial.cornelia.eris.core.apk.ZipSafeExtractor
import dev.imaterial.cornelia.eris.core.pack.*
import dev.imaterial.cornelia.eris.data.AppPreferences
import dev.imaterial.cornelia.eris.data.StorageMode
import dev.imaterial.cornelia.eris.installer.GAME
import java.io.File
import java.io.FileInputStream
import java.io.FileNotFoundException
import java.io.InputStream
import java.security.MessageDigest

internal const val CONFIG = "config.json"
internal const val CONFIG_CHANGED = "config.json changed on disk. Review the refreshed settings and try again."

internal data class PackCapabilities(
    val state: InstalledPackState,
    val counts: PackCounts?,
    val androidStoryBundles: Int?,
    val requiredRuntime: String?
)

class StorageAccessManager(private val context: Context, private val prefs: AppPreferences) {
    private val resolver = context.contentResolver
    private val media get() = File(Environment.getExternalStorageDirectory(), "Android/media/$GAME/Eris")
    private val internal get() = prefs.mode == StorageMode.INTERNAL_PROVIDER
    val initialUri: Uri get() = DocumentsContract.buildRootUri(AUTHORITY, ROOT)

    fun grant(tree: Uri) {
        require(tree.scheme == "content" && tree.authority == AUTHORITY &&
            DocumentsContract.getTreeDocumentId(tree) == ROOT) { "Select the Eris root in Priconne JP" }
        resolver.takePersistableUriPermission(tree,
            Intent.FLAG_GRANT_READ_URI_PERMISSION or Intent.FLAG_GRANT_WRITE_URI_PERMISSION)
        prefs.tree = tree
    }

    fun hasAccess(): Boolean = when {
        internal -> resolver.persistedUriPermissions.any {
            it.uri == prefs.tree && it.isReadPermission && it.isWritePermission
        } && root().canWrite()
        else -> hasFilePermission()
    }

    fun hasFilePermission() = if (Build.VERSION.SDK_INT >= 30) Environment.isExternalStorageManager()
        else context.checkSelfPermission(Manifest.permission.WRITE_EXTERNAL_STORAGE) == PackageManager.PERMISSION_GRANTED

    internal fun recovery(): RecoveryFolder? {
        if (!hasAccess()) return null
        return if (internal) RecoveryFolder.Provider(resolver, root()) else RecoveryFolder.Media(media)
    }

    private fun root() = requireNotNull(DocumentFile.fromTreeUri(context, requireNotNull(prefs.tree)))

    private fun configProvider(): ProviderMirror? {
        check(hasAccess()) { "Grant storage access in Advanced" }
        return if (internal) ProviderMirror(resolver, requireNotNull(prefs.tree)) else null
    }

    fun readRuntimeConfigText(): String? {
        configProvider()?.let { return it.readRuntimeConfigText() }
        val file = File(media, CONFIG)
        // File.exists() also returns false on permission errors. Only ENOENT means absent.
        try {
            check(OsConstants.S_ISREG(Os.lstat(file.path).st_mode)) { "Expected a regular config.json file" }
        } catch (e: ErrnoException) {
            if (e.errno == OsConstants.ENOENT) return null
            throw e
        }
        return file.readBytes().decodeToString(throwOnInvalidSequence = true)
    }

    fun writeRuntimeConfigAtomic(text: String, expected: String?) {
        configProvider()?.let { return it.writeRuntimeConfigAtomic(text, expected) }
        check(media.isDirectory || media.mkdirs()) { "Could not create Eris folder" }
        val temp = File(media, "$CONFIG.eris.tmp")
        if (temp.isFile) check(temp.delete())
        check(temp.createNewFile())
        try {
            temp.outputStream().use {
                it.write(text.encodeToByteArray(throwOnInvalidSequence = true))
                it.flush()
                it.fd.sync()
            }
            check(readRuntimeConfigText() == expected) { CONFIG_CHANGED }
            Os.rename(temp.path, File(media, CONFIG).path)
        } finally {
            temp.delete()
        }
    }

    // The provider exposes stable relative document IDs. Avoid enumerating thousands of bundles.
    private fun packFile(path: String): InputStream? {
        if (!internal) {
            val file = File(media, "translations/$path")
            return if (file.exists()) file.inputStream() else null
        }
        val uri = DocumentsContract.buildDocumentUriUsingTree(requireNotNull(prefs.tree), "$ROOT/translations/$path")
        return try {
            checkNotNull(resolver.openInputStream(uri))
        } catch (_: FileNotFoundException) {
            null
        }
    }

    private fun installedManifest(): PackManifest {
        val state = requireNotNull(installed()).state
        val manifest = requireNotNull(packFile(PackInstaller.OUTER_MANIFEST_NAME)).bufferedReader().use {
            PackManifestParser.parseOuter(it.readText())
        }
        require(state.packId == manifest.id && state.version == manifest.version &&
            state.coreSha256 == requireNotNull(manifest.tiers).core.sha256)
        return manifest
    }

    fun textureScopes(): TextureSync.ScopeInfo {
        val manifest = installedManifest()
        require(TextureSync.index(manifest) == TextureSync.SCOPED) { "Install a pack with texture scopes first." }
        val file = requireNotNull(manifest.tiers).core.checksumsFile
        val sha = requireNotNull(packFile(file)).bufferedReader().use {
            ChecksumPruner.parseChecksums(it.readText()).getValue(TextureSync.SCOPED)
        }
        val raw = requireNotNull(packFile(TextureSync.SCOPED)).use(TextureSync::readIndex)
        return TextureSync.verifiedScopes(manifest, raw, sha)
    }

    // Check the installed file even when the installer reused an unchanged core.
    internal fun validTextureIndex(checksumsFile: String): Boolean {
        val manifest = runCatching { installedManifest() }.getOrNull() ?: return false
        val file = TextureSync.index(manifest)
        if (file == TextureSync.SCOPED) return runCatching { textureScopes() }.isSuccess
        val expected = packFile(checksumsFile)?.bufferedReader()?.use {
            ChecksumPruner.parseChecksums(it.readText())[TextureSync.INDEX]
        } ?: return false
        val digest = MessageDigest.getInstance("SHA-256")
        val size = packFile(TextureSync.INDEX)?.use { input ->
            val buffer = ByteArray(8192)
            var total = 0
            while (true) {
                val n = input.read(buffer)
                if (n < 0) break
                total += n
                if (total > (32 shl 20)) return false
                digest.update(buffer, 0, n)
            }
            total
        } ?: return false
        return size > 0 && digest.digest().joinToString("") { "%02x".format(it) } == expected
    }

    internal fun verifyCore(manifest: PackManifest) {
        val core = requireNotNull(manifest.tiers).core
        require(ZipSafeExtractor.isSafeRelativePath(core.checksumsFile))
        val checksums = checkNotNull(packFile(core.checksumsFile)) { "Missing core checksums" }
            .bufferedReader().use { ChecksumPruner.parseChecksums(it.readText()) }
        // The embedded manifest and checksum list itself are excluded by the packager.
        check(checksums.isNotEmpty() && checksums.size + 2 == core.fileCount) { "Incomplete core checksums" }
        val digest = MessageDigest.getInstance("SHA-256")
        val buffer = ByteArray(65536)
        for ((path, sha) in checksums) {
            require(ZipSafeExtractor.isSafeRelativePath(path))
            checkNotNull(packFile(path)) { "Missing English file $path" }.use { input ->
                while (true) {
                    val n = input.read(buffer)
                    if (n < 0) break
                    digest.update(buffer, 0, n)
                }
            }
            check(digest.digest().joinToString("") { "%02x".format(it) }.equals(sha, true)) {
                "English file failed verification: $path"
            }
        }
    }

    internal fun installed(): PackCapabilities? {
        if (!hasAccess()) return null
        val state = packFile(PackInstaller.INSTALLED_STATE_NAME)?.bufferedReader()?.use {
            PackManifestParser.json.decodeFromString<InstalledPackState>(it.readText())
        } ?: return null
        val manifest = runCatching {
            val raw = packFile(PackInstaller.OUTER_MANIFEST_NAME)?.bufferedReader()?.use { it.readText() }
            PackManifestParser.parseOuter(requireNotNull(raw)).also {
                require(it.id == state.packId && it.version == state.version && it.tiers?.core?.sha256 == state.coreSha256)
            }
        }.getOrNull()
        val stories = manifest?.let { runCatching { storyCount() }.getOrNull() }
        val counts = manifest?.let {
            if (it.capabilities?.scopedTextures == true) it.counts.copy(texturesIndex = it.capabilities?.scopedTextureCount ?: 0)
            else it.counts
        }
        return PackCapabilities(state, counts, stories, manifest?.minRuntimeVersion)
    }

    // Lean packs omit the index. An unreadable or invalid index is unknown, never Full.
    private fun storyCount(): Int {
        val stream = packFile("story_bundles/android/scripts.json") ?: return 0
        val name = Regex("""storydata_[0-9]+[.]unity3d""")
        val digest = Regex("""[0-9a-fA-F]{64}""")
        return JsonReader(stream.bufferedReader()).use { reader ->
            val ids = mutableSetOf<Int>()
            reader.beginObject()
            while (reader.hasNext()) {
                val file = reader.nextName()
                require(name.matches(file) && digest.matches(reader.nextString()))
                val id = file.substringAfter('_').substringBefore('.').toInt()
                require(id > 0 && ids.add(id))
            }
            reader.endObject()
            require(reader.peek() == android.util.JsonToken.END_DOCUMENT)
            ids.size
        }
    }

    fun logTail(): String {
        if (!hasAccess()) return ""
        val stream = if (internal) {
            val log = root().findFile("eris.log") ?: return ""
            ParcelFileDescriptor.AutoCloseInputStream(requireNotNull(resolver.openFileDescriptor(log.uri, "r")))
        } else {
            val file = File(media, "eris.log")
            if (!file.isFile) return ""
            FileInputStream(file)
        }
        return stream.use {
            it.channel.position((it.channel.size() - 8192).coerceAtLeast(0))
            val buffer = ByteArray(8192)
            String(buffer, 0, it.read(buffer).coerceAtLeast(0), Charsets.UTF_8)
        }
    }

    suspend fun syncTextures(
        all: Boolean, choose: suspend (TextureSync.BulkOffer) -> TextureSync.Choice,
        progress: (PackProgress) -> Unit,
    ): Int? {
        check(hasAccess())
        fun bytes(name: String) = requireNotNull(packFile(name)) { "Missing $name" }.use { it.readBytes() }
        val state = requireNotNull(installed()).state
        val manifest = PackManifestParser.parseOuter(bytes(PackInstaller.OUTER_MANIFEST_NAME).decodeToString())
        val core = requireNotNull(manifest.tiers).core
        require(state.packId == manifest.id && state.version == manifest.version && state.coreSha256 == core.sha256)
        require(core.checksumsFile == "pack-checksums.core.json")
        val checksums = ChecksumPruner.parseChecksums(bytes(core.checksumsFile).decodeToString())
        val sha = requireNotNull(checksums[TextureSync.index(manifest)]) { "This pack has no indexed textures" }
        val mirror = configProvider()
        mirror?.prepareTextureCache()
        val cache = if (mirror == null) ZipSafeExtractor.resolveSafeChild(media, "translations/textures/Cache")
            else File(context.cacheDir, "texture_sync")
        val index = requireNotNull(packFile(TextureSync.index(manifest))).use(TextureSync::readIndex)
        return TextureSync.sync(manifest, index, sha, all, cache, context.cacheDir, choose = choose,
            existing = { packFile("textures/Cache/$it") },
            publish = mirror?.let { it::publishTexture }, progress = progress)
    }

    fun install(
        repo: String, token: String?, local: List<Uri>,
        onProgress: (PackProgress) -> Unit = {},
        validateManifest: (PackManifest) -> Unit = {},
        includeTextures: Boolean = prefs.textures,
        runtimeVersion: String = BuildConfig.ERIS_RUNTIME_VERSION,
        forceReinstall: Boolean = false,
        log: (String) -> Unit,
    ): PackInstaller.InstallResult {
        check(hasAccess()) { "Grant storage access in Advanced" }
        val work = File(context.cacheDir, "pack_staging")
        check(work.deleteRecursively() && work.mkdirs())
        try {
            val mirror = if (internal) ProviderMirror(resolver, requireNotNull(prefs.tree)) else null
            val target = if (mirror == null) File(media, "translations") else File(work, "translations")
            val source = File(work, "download").apply { mkdirs() }
            var prefix = 0
            var total = 0
            fun files(index: Int, label: String, count: Long = 0): (Long, Long, String) -> Unit {
                val step = PackProgress(PackProgress.INSTALL, index, total, label,
                    detailUnit = PackProgressUnit.FILES, detailTotal = count)
                onProgress(step)
                return { done, size, name ->
                    onProgress(step.copy(detailCurrent = done, detailTotal = size, detailText = name))
                }
            }
            if (local.isNotEmpty()) {
                importLocal(source, local, files(++prefix, "Importing local pack", local.size.toLong()))
            }
            if (mirror != null) {
                log("Reading the installed pack from Priconne")
                mirror.snapshot(target, files(++prefix, "Reading installed files"))
            }
            fun report(step: PackProgress) {
                if (step.stageTotal > 0) total = prefix + step.stageTotal + (if (mirror != null) 1 else 0)
                onProgress(step.copy(stageIndex = prefix + step.stageIndex, stageTotal = total))
            }
            val result = if (local.isEmpty()) {
                PackInstaller.installFromRemote(repo, target, source, runtimeVersion, includeTextures,
                    forceReinstall = forceReinstall, bearerToken = token, onProgress = ::report, validateManifest = validateManifest, logger = log)
            } else {
                PackInstaller.installFromLocalDir(source, target, runtimeVersion, includeTextures,
                    onProgress = ::report, logger = log)
            }
            if (mirror != null) {
                log("Updating changed files")
                mirror.commit(target, files(total, "Syncing to Priconne"))
            }
            return result
        } finally {
            work.deleteRecursively()
        }
    }

    private fun importLocal(source: File, uris: List<Uri>, report: (Long, Long, String) -> Unit) {
        if (uris.size == 1) {
            val zip = File(source.parentFile, "bundle.zip")
            context.copyDocument(uris.first(), zip)
            ZipSafeExtractor.extractAllStreaming(zip, source) { name ->
                name == PackInstaller.OUTER_MANIFEST_NAME || ('/' !in name && name.endsWith(".zip", true))
            }
            report(1, 1, zip.name)
        } else {
            uris.forEachIndexed { index, uri ->
                val name = resolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)?.use {
                    if (it.moveToFirst()) it.getString(0) else null
                } ?: error("Missing pack file name")
                require(name == PackInstaller.OUTER_MANIFEST_NAME || Regex("[A-Za-z0-9._-]+[.]zip").matches(name))
                val file = ZipSafeExtractor.resolveSafeChild(source, name)
                require(!file.exists()) { "Duplicate pack file $name" }
                context.copyDocument(uri, file)
                report(index + 1L, uris.size.toLong(), name)
            }
        }
    }

    companion object {
        const val AUTHORITY = "$GAME.eris.documents"
        const val ROOT = "eris_root"
    }
}

fun Context.copyDocument(uri: Uri, file: File, checkActive: () -> Unit = {}) {
    require(uri.scheme == "content")
    file.parentFile?.mkdirs()
    requireNotNull(contentResolver.openInputStream(uri)).use { input ->
        file.outputStream().use { out ->
            val buffer = ByteArray(256 * 1024)
            while (true) {
                checkActive()
                val n = input.read(buffer)
                if (n < 0) break
                out.write(buffer, 0, n)
            }
        }
    }
}
