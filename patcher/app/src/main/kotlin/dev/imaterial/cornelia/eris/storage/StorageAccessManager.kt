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
import androidx.documentfile.provider.DocumentFile
import dev.imaterial.cornelia.eris.BuildConfig
import dev.imaterial.cornelia.eris.core.apk.ZipSafeExtractor
import dev.imaterial.cornelia.eris.core.pack.*
import dev.imaterial.cornelia.eris.data.AppPreferences
import dev.imaterial.cornelia.eris.data.StorageMode
import dev.imaterial.cornelia.eris.installer.GAME
import java.io.File
import java.io.FileInputStream

internal const val CONFIG = "config.json"
internal const val CONFIG_CHANGED = "config.json changed on disk. Review the refreshed settings and try again."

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
        Build.VERSION.SDK_INT >= 30 -> Environment.isExternalStorageManager()
        else -> context.checkSelfPermission(Manifest.permission.WRITE_EXTERNAL_STORAGE) == PackageManager.PERMISSION_GRANTED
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

    fun installed(): InstalledPackState? {
        if (!hasAccess()) return null
        if (!internal) return PackInstaller.readInstalledState(File(media, "translations"))
        val folder = root().findFile("translations") ?: return null
        val uri = folder.findFile(PackInstaller.INSTALLED_STATE_NAME)?.uri ?: return null
        return resolver.openInputStream(uri)?.bufferedReader()?.use {
            PackManifestParser.json.decodeFromString<InstalledPackState>(it.readText())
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

    fun install(repo: String, token: String?, local: List<Uri>, log: (String) -> Unit): PackInstaller.InstallResult {
        check(hasAccess()) { "Grant storage access in Advanced" }
        val work = File(context.cacheDir, "pack_staging")
        check(work.deleteRecursively() && work.mkdirs())
        try {
            val mirror = if (internal) ProviderMirror(resolver, requireNotNull(prefs.tree)) else null
            val target = if (mirror == null) File(media, "translations") else File(work, "translations")
            val source = File(work, "download").apply { mkdirs() }
            if (local.isNotEmpty()) importLocal(source, local)
            if (mirror != null) {
                log("Reading the installed pack from Priconne")
                mirror.snapshot(target)
            }
            val version = BuildConfig.ERIS_RUNTIME_VERSION
            val result = if (local.isEmpty()) {
                PackInstaller.installFromRemote(repo, target, source, version, prefs.textures,
                    bearerToken = token, logger = log)
            } else {
                PackInstaller.installFromLocalDir(source, target, version, prefs.textures, logger = log)
            }
            if (mirror != null) {
                log("Updating changed files")
                mirror.commit(target)
            }
            return result
        } finally {
            work.deleteRecursively()
        }
    }

    private fun importLocal(source: File, uris: List<Uri>) {
        if (uris.size == 1) {
            val zip = File(source.parentFile, "bundle.zip")
            context.copyDocument(uris.first(), zip)
            ZipSafeExtractor.extractAllStreaming(zip, source) { name ->
                name == PackInstaller.OUTER_MANIFEST_NAME || ('/' !in name && name.endsWith(".zip", true))
            }
        } else {
            uris.forEach { uri ->
                val name = resolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)?.use {
                    if (it.moveToFirst()) it.getString(0) else null
                } ?: error("Missing pack file name")
                require(name == PackInstaller.OUTER_MANIFEST_NAME || Regex("[A-Za-z0-9._-]+[.]zip").matches(name))
                val file = ZipSafeExtractor.resolveSafeChild(source, name)
                require(!file.exists()) { "Duplicate pack file $name" }
                context.copyDocument(uri, file)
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
