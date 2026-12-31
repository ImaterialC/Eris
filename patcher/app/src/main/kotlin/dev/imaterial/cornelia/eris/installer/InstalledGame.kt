package dev.imaterial.cornelia.eris.installer

import android.content.Context
import android.content.pm.PackageManager
import android.graphics.Bitmap
import androidx.core.content.pm.PackageInfoCompat
import androidx.core.graphics.drawable.toBitmap
import dev.imaterial.cornelia.eris.core.dex.DexInjector
import dev.imaterial.cornelia.eris.core.manifest.PriconneManifestPatcher
import dev.imaterial.cornelia.eris.data.RuntimeConfigStore
import dev.imaterial.cornelia.eris.data.StorageMode
import dev.imaterial.cornelia.eris.service.PatchingService
import dev.imaterial.cornelia.eris.storage.StorageAccessManager
import java.security.MessageDigest
import java.util.zip.ZipFile

internal data class InstalledGame(
    val icon: Bitmap?,
    val mode: StorageMode?,
    val storyModuleDetected: Boolean?,
    val runtimeSha256: String?,
    val sourceApkPaths: List<String>,
    val versionName: String?,
    val versionCode: Long,
    private val updatedAt: Long,
    val bridgeCurrent: Boolean = false,
) {
    private data class RuntimeScan(val storyModuleDetected: Boolean, val sha256: String)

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
            val sourcePaths = buildList {
                if (!app.sourceDir.isNullOrBlank()) add(app.sourceDir)
                app.splitSourceDirs.orEmpty().filterTo(this) { it.isNotBlank() }
            }
            val versionCode = PackageInfoCompat.getLongVersionCode(info)
            val cacheHit = previous != null &&
                previous.updatedAt == info.lastUpdateTime &&
                previous.mode == mode &&
                previous.storyModuleDetected != null &&
                (mode == null || previous.runtimeSha256 != null)

            val (storyDetected, runtimeSha) = when {
                mode == null -> false to null
                cacheHit -> previous.storyModuleDetected to previous.runtimeSha256
                else -> {
                    val scan = runCatching { scanRuntime(sourcePaths) }.getOrNull()
                    scan?.storyModuleDetected to scan?.sha256
                }
            }
            return InstalledGame(
                icon = icon,
                mode = mode,
                storyModuleDetected = storyDetected,
                runtimeSha256 = runtimeSha,
                sourceApkPaths = sourcePaths,
                versionName = info.versionName,
                versionCode = versionCode,
                updatedAt = info.lastUpdateTime,
                bridgeCurrent = if (cacheHit) previous.bridgeCurrent else mode != null &&
                    runCatching { hasBridge(sourcePaths, bundledBridge) }.getOrDefault(false),
            )
        }

        fun computeBundledRuntimeSha256(context: Context): String? = runCatching {
            val digest = MessageDigest.getInstance("SHA-256")
            val buffer = ByteArray(65536)
            context.assets.open(PatchingService.RUNTIME).use { input ->
                while (true) {
                    val read = input.read(buffer)
                    if (read <= 0) break
                    digest.update(buffer, 0, read)
                }
            }
            digest.digest().joinToString("") { "%02x".format(it) }
        }.getOrNull()

        private fun sha(bytes: ByteArray) = MessageDigest.getInstance("SHA-256").digest(bytes)
            .joinToString("") { "%02x".format(it) }

        val bundledBridge by lazy { sha(DexInjector.loadEmbeddedBridgeDex()) }

        fun hasBridge(paths: List<String>, expected: String) = paths.any { path ->
            ZipFile(path).use { apk ->
                apk.entries().asSequence().any { entry ->
                    entry.size in 1..262144L && entry.name.matches(Regex("classes[0-9]+[.]dex")) &&
                        apk.getInputStream(entry).use { sha(it.readBytes()).equals(expected, true) }
                }
            }
        }

        fun runtimeDigest(paths: List<String>): String? = scanRuntime(paths)?.sha256

        // Single-pass scan over the installed APK/splits: computes exact SHA-256 of lib/arm64-v8a/liberis.so
        // while checking for the Phase 4A-2 story module config key.
        private fun scanRuntime(paths: List<String>): RuntimeScan? {
            val marker = RuntimeConfigStore.STORY.encodeToByteArray()
            for (path in paths) {
                ZipFile(path).use { apk ->
                    val entry = apk.getEntry("lib/arm64-v8a/liberis.so") ?: return@use
                    if (entry.size !in 1L..(32L * 1024 * 1024)) return null
                    val digest = MessageDigest.getInstance("SHA-256")
                    var foundMarker = false
                    var matched = 0
                    apk.getInputStream(entry).use { input ->
                        val buffer = ByteArray(65536)
                        while (true) {
                            val size = input.read(buffer)
                            if (size <= 0) break
                            digest.update(buffer, 0, size)
                            if (!foundMarker) {
                                for (i in 0 until size) {
                                    if (buffer[i] != marker[matched]) matched = 0
                                    if (buffer[i] == marker[matched]) matched++
                                    if (matched == marker.size) {
                                        foundMarker = true
                                        break
                                    }
                                }
                            }
                        }
                    }
                    val sha = digest.digest().joinToString("") { "%02x".format(it) }
                    return RuntimeScan(foundMarker, sha)
                }
            }
            return null
        }
    }
}
