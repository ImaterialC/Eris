package dev.imaterial.cornelia.eris.installer

import android.content.pm.ApplicationInfo
import android.content.pm.PackageManager
import android.graphics.Bitmap
import androidx.core.graphics.drawable.toBitmap
import dev.imaterial.cornelia.eris.core.manifest.PriconneManifestPatcher
import dev.imaterial.cornelia.eris.data.StorageMode
import dev.imaterial.cornelia.eris.storage.StorageAccessManager
import dev.imaterial.cornelia.eris.data.RuntimeConfigStore
import java.util.zip.ZipFile

internal data class InstalledGame(
    val icon: Bitmap?,
    val mode: StorageMode?,
    val storyModuleDetected: Boolean?,
    private val updatedAt: Long
) {
    companion object {
        @Suppress("DEPRECATION")
        fun inspect(pm: PackageManager, previous: InstalledGame?): InstalledGame? {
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
            val detected = when {
                mode == null -> false
                previous != null && previous.updatedAt == info.lastUpdateTime &&
                    previous.mode == mode && previous.storyModuleDetected != null ->
                    previous.storyModuleDetected
                else -> runCatching { detectStoryModule(app) }.getOrNull()
            }
            return InstalledGame(icon, mode, detected, info.lastUpdateTime)
        }

        // Both generations report 0.1.0. Look for the config key in the installed library,
        // including split APKs. This indicates module presence, not successful hook activation.
        private fun detectStoryModule(app: ApplicationInfo): Boolean? {
            val marker = RuntimeConfigStore.STORY.encodeToByteArray()
            for (path in listOf(app.sourceDir) + app.splitSourceDirs.orEmpty().toList()) {
                ZipFile(path).use { apk ->
                    val entry = apk.getEntry("lib/arm64-v8a/liberis.so") ?: return@use
                    if (entry.size !in 1L..(32L * 1024 * 1024)) return null
                    apk.getInputStream(entry).use { input ->
                        val buffer = ByteArray(32768)
                        var matched = 0
                        while (true) {
                            val size = input.read(buffer)
                            if (size < 0) return false
                            for (i in 0 until size) {
                                if (buffer[i] != marker[matched]) matched = 0
                                if (buffer[i] == marker[matched]) matched++
                                if (matched == marker.size) return true
                            }
                        }
                    }
                }
            }
            return null
        }
    }
}
