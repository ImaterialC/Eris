package dev.imaterial.cornelia.eris.installer

import android.content.ClipData
import android.content.Context
import android.content.Intent
import android.net.Uri
import androidx.core.content.FileProvider
import java.io.File

object XapkExporter {
    fun save(context: Context, file: File, destination: Uri) {
        requireNotNull(context.contentResolver.openOutputStream(destination, "wt")).use { out ->
            file.inputStream().use { check(it.copyTo(out, 256 * 1024) == file.length()) }
        }
    }

    fun share(context: Context, file: File): Intent {
        val uri = FileProvider.getUriForFile(context, "${context.packageName}.fileprovider", file)
        val send = Intent(Intent.ACTION_SEND).apply {
            type = if (file.extension == "apk") "application/vnd.android.package-archive" else "application/zip"
            putExtra(Intent.EXTRA_STREAM, uri)
            clipData = ClipData.newRawUri(file.name, uri)
            addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
        }
        return Intent.createChooser(send, "Share ${file.name}")
    }
}
