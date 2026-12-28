package dev.imaterial.cornelia.eris.installer

import android.content.pm.PackageManager
import android.graphics.Bitmap
import androidx.core.graphics.drawable.toBitmap
import dev.imaterial.cornelia.eris.core.manifest.PriconneManifestPatcher
import dev.imaterial.cornelia.eris.data.StorageMode
import dev.imaterial.cornelia.eris.storage.StorageAccessManager

internal data class InstalledGame(val icon: Bitmap?, val mode: StorageMode?) {
    companion object {
        @Suppress("DEPRECATION")
        fun inspect(pm: PackageManager): InstalledGame? {
            // Read the patched manifest, independent of the current signing key and SAF grants.
            val info = try {
                pm.getPackageInfo(GAME, PackageManager.GET_PROVIDERS or PackageManager.MATCH_DISABLED_COMPONENTS)
            } catch (_: PackageManager.NameNotFoundException) {
                return null
            } catch (_: SecurityException) {
                return null
            }
            val app = info.applicationInfo ?: return null
            val icon = runCatching { pm.getApplicationIcon(app).toBitmap(96, 96) }.getOrNull()
            val mode = when {
                app.className != PriconneManifestPatcher.ERIS_APPLICATION_CLASS -> null
                info.providers.orEmpty().any {
                    it.packageName == GAME && it.name == PriconneManifestPatcher.DOCUMENTS_PROVIDER &&
                        it.authority == StorageAccessManager.AUTHORITY
                } -> StorageMode.INTERNAL_PROVIDER
                else -> StorageMode.ANDROID_MEDIA
            }
            return InstalledGame(icon, mode)
        }
    }
}
