package dev.imaterial.cornelia.eris.storage

import android.content.ContentResolver
import android.net.Uri
import android.provider.DocumentsContract as Docs
import android.provider.DocumentsContract.Document
import dev.imaterial.cornelia.eris.core.apk.ZipSafeExtractor
import dev.imaterial.cornelia.eris.core.pack.PackInstaller
import dev.imaterial.cornelia.eris.core.pack.TierDownloader
import java.io.File
import java.security.DigestInputStream
import java.security.MessageDigest

/** Uses the bridge's stable relative IDs. One child query per directory, no per-file directory scans. */
internal class ProviderMirror(private val resolver: ContentResolver, private val tree: Uri) {
    private val root = StorageAccessManager.ROOT
    private val directories = mutableSetOf("")
    private val interrupted = mutableSetOf<String>()
    private val original = mutableMapOf<String, String>()
    private val metadata = listOf(PackInstaller.OUTER_MANIFEST_NAME, PackInstaller.INSTALLED_STATE_NAME)

    private fun doc(id: String) = Docs.buildDocumentUriUsingTree(tree, id)

    private fun children(id: String, visit: (String, Boolean) -> Unit) {
        val uri = Docs.buildChildDocumentsUriUsingTree(tree, id)
        val columns = arrayOf(Document.COLUMN_DISPLAY_NAME, Document.COLUMN_MIME_TYPE)
        requireNotNull(resolver.query(uri, columns, null, null, null)).use { rows ->
            while (rows.moveToNext()) {
                val name = rows.getString(0)
                require('/' !in name && '\\' !in name && ZipSafeExtractor.isSafeRelativePath(name))
                visit(name, rows.getString(1) == Document.MIME_TYPE_DIR)
            }
        }
    }

    private fun rootFile(name: String): Uri? {
        var found: Uri? = null
        children(root) { child, directory ->
            if (child == name) {
                check(!directory) { "Expected a file at $name" }
                found = doc("$root/$name")
            }
        }
        return found
    }

    fun readRuntimeConfigText(): String? {
        val uri = rootFile(CONFIG) ?: return null
        return requireNotNull(resolver.openInputStream(uri)).use { it.readBytes().decodeToString(throwOnInvalidSequence = true) }
    }

    fun writeRuntimeConfigAtomic(text: String, expected: String?) {
        val temp = "$CONFIG.eris.tmp"
        rootFile(temp)?.let { check(Docs.deleteDocument(resolver, it)) }
        val created = requireNotNull(Docs.createDocument(resolver, doc(root), "application/octet-stream", temp))
        try {
            requireNotNull(resolver.openOutputStream(created, "wt")).use {
                it.write(text.encodeToByteArray(throwOnInvalidSequence = true))
                it.flush()
            }
            check(readRuntimeConfigText() == expected) { CONFIG_CHANGED }
            checkNotNull(Docs.renameDocument(resolver, created, CONFIG))
        } catch (e: Throwable) {
            runCatching { Docs.deleteDocument(resolver, created) }
            throw e
        }
    }

    fun snapshot(target: File, onProgress: (Long, Long, String) -> Unit = { _, _, _ -> }) {
        check(target.mkdirs())
        children(root) { name, dir ->
            if (name == "translations") {
                require(dir)
                readDirectory(target, name, onProgress)
            }
        }
    }

    private fun readDirectory(target: File, path: String, onProgress: (Long, Long, String) -> Unit) {
        directories += path
        children("$root/$path") { name, dir ->
            val child = "$path/$name"
            val relative = child.removePrefix("translations/")
            val file = ZipSafeExtractor.resolveSafeChild(target, relative)
            if (dir && relative == "textures/Cache") {
                // SHA-addressed downloads survive core upgrades and are never mirrored into staging.
                directories += child
                children("$root/$child") { entry, _ ->
                    if (entry.endsWith(".eris.tmp")) interrupted += "$relative/$entry"
                }
            } else if (dir) {
                check(file.mkdirs())
                readDirectory(target, child, onProgress)
            } else if (name.endsWith(".eris.tmp")) {
                interrupted += relative
            } else {
                val hash = MessageDigest.getInstance("SHA-256")
                DigestInputStream(requireNotNull(resolver.openInputStream(doc("$root/$child"))), hash).use { input ->
                    file.outputStream().use { input.copyTo(it, 128 * 1024) }
                }
                original[relative] = hash.digest().joinToString("") { "%02x".format(it) }
                onProgress(original.size.toLong(), 0, relative)
            }
        }
    }

    private fun directory(path: String): Uri {
        if (path.isEmpty()) return doc(root)
        if (directories.add(path)) {
            val parent = directory(path.substringBeforeLast('/', ""))
            checkNotNull(Docs.createDocument(resolver, parent, Document.MIME_TYPE_DIR, path.substringAfterLast('/')))
        }
        return doc("$root/$path")
    }

    fun prepareTextureCache() {
        var parent = ""
        for (segment in listOf("translations", "textures", "Cache")) {
            val path = if (parent.isEmpty()) segment else "$parent/$segment"
            children(if (parent.isEmpty()) root else "$root/$parent") { name, dir ->
                if (name == segment) {
                    check(dir)
                    directories += path
                }
            }
            directory(path)
            parent = path
        }
        children("$root/$parent") { name, _ ->
            if (name.endsWith(".eris.tmp")) interrupted += "textures/Cache/$name"
        }
    }

    fun publishTexture(file: File) = replace("textures/Cache/${file.name}", file)

    private fun replace(path: String, file: File) {
        val parent = directory("translations/$path".substringBeforeLast('/'))
        val name = file.name + ".eris.tmp"
        if ("$path.eris.tmp" in interrupted) {
            check(Docs.deleteDocument(resolver, doc("$root/translations/$path.eris.tmp")))
        }
        val created = requireNotNull(Docs.createDocument(resolver, parent, "application/octet-stream", name))
        try {
            requireNotNull(resolver.openOutputStream(created, "wt")).use { out ->
                file.inputStream().use { check(it.copyTo(out, 128 * 1024) == file.length()) }
            }
            checkNotNull(Docs.renameDocument(resolver, created, file.name))
        } catch (e: Throwable) {
            runCatching { Docs.deleteDocument(resolver, created) }
            throw e
        }
    }

    fun commit(target: File, onProgress: (Long, Long, String) -> Unit = { _, _, _ -> }) {
        val files = target.walkTopDown().filter { it.isFile }.associateBy { it.relativeTo(target).invariantSeparatorsPath }
        require(metadata.all { it in files })
        val changed = files.filter { (path, file) ->
            require(!path.endsWith(".eris.tmp"))
            original[path] != TierDownloader.sha256File(file)
        }
        val removed = original.keys - files.keys
        val total = changed.size.toLong() + removed.size
        var done = 0L
        onProgress(0, total, "")
        fun update(path: String) {
            replace(path, changed.getValue(path))
            onProgress(++done, total, path)
        }
        (changed.keys - metadata.toSet()).forEach(::update)
        removed.forEach {
            check(Docs.deleteDocument(resolver, doc("$root/translations/$it"))) { "Could not remove $it" }
            onProgress(++done, total, it)
        }
        // Do not advertise a new installed state until payload changes and deletions succeed.
        metadata.filter { it in changed }.forEach(::update)
    }
}
