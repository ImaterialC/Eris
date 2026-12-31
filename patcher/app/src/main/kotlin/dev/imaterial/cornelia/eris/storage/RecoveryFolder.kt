package dev.imaterial.cornelia.eris.storage

import android.content.ContentResolver
import android.provider.DocumentsContract
import android.system.ErrnoException
import android.system.Os
import android.system.OsConstants
import androidx.documentfile.provider.DocumentFile
import java.io.ByteArrayOutputStream
import java.io.File
import java.io.InputStream

/** A sibling of translations. Only publish a staged copy if the inspected destination is unchanged. */
internal interface RecoveryFolder {
    fun read(name: String): ByteArray?
    fun publish(name: String, bytes: ByteArray, expected: ByteArray?)

    class Media(root: File) : RecoveryFolder {
        private val dir = File(root, ".recovery")
        override fun read(name: String): ByteArray? {
            val file = File(dir, name)
            try {
                check(OsConstants.S_ISREG(Os.lstat(file.path).st_mode))
            } catch (e: ErrnoException) {
                if (e.errno == OsConstants.ENOENT) return null
                throw e
            }
            return file.inputStream().use { it.bounded() }
        }

        override fun publish(name: String, bytes: ByteArray, expected: ByteArray?) {
            check(dir.isDirectory || dir.mkdirs())
            check(dir.canonicalFile == dir.absoluteFile)
            val temp = File.createTempFile("eris-", ".tmp", dir)
            try {
                temp.outputStream().use { it.write(bytes); it.fd.sync() }
                check(read(name).contentEquals(expected)) { "Recovery file changed" }
                Os.rename(temp.path, File(dir, name).path)
            } finally {
                temp.delete()
            }
        }
    }

    class Provider(private val resolver: ContentResolver, private val root: DocumentFile) : RecoveryFolder {
        override fun read(name: String): ByteArray? {
            val file = root.findFile(".recovery")?.findFile(name) ?: return null
            return checkNotNull(resolver.openInputStream(file.uri)).use { it.bounded() }
        }

        override fun publish(name: String, bytes: ByteArray, expected: ByteArray?) {
            val dir = root.findFile(".recovery") ?: checkNotNull(root.createDirectory(".recovery"))
            // The game provider only permits replacing an existing document from <name>.eris.tmp.
            // For a new file use a different suffix so a failed lookup cannot clobber an existing copy.
            val tempName = if (expected == null) "$name.new" else "$name.eris.tmp"
            dir.findFile(tempName)?.let { check(it.delete()) }
            val temp = checkNotNull(dir.createFile("application/octet-stream", tempName))
            try {
                checkNotNull(resolver.openOutputStream(temp.uri, "wt")).use { it.write(bytes) }
                check(read(name).contentEquals(expected)) { "Recovery file changed" }
                checkNotNull(DocumentsContract.renameDocument(resolver, temp.uri, name))
            } catch (e: Exception) {
                // A successful rename can preserve the URI. Never delete the published document.
                if (temp.name == tempName) temp.delete()
                throw e
            }
        }
    }
}

private fun InputStream.bounded(): ByteArray {
    val out = ByteArrayOutputStream()
    val buffer = ByteArray(8192)
    while (true) {
        val n = read(buffer)
        if (n < 0) return out.toByteArray()
        require(out.size() + n <= 4 * 1024 * 1024) { "Recovery file too large" }
        out.write(buffer, 0, n)
    }
}
