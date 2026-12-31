package dev.imaterial.cornelia.eris.installer

import android.content.Context
import android.content.pm.PackageManager
import android.os.Build
import dev.imaterial.cornelia.eris.BuildConfig
import dev.imaterial.cornelia.eris.core.apk.ApkSigningService
import dev.imaterial.cornelia.eris.core.apk.InputSplitDetector
import dev.imaterial.cornelia.eris.core.pack.PackProgress
import dev.imaterial.cornelia.eris.core.pack.PackProgressUnit
import dev.imaterial.cornelia.eris.core.release.ErisReleaseClient
import java.io.File
import java.security.MessageDigest
import java.util.zip.ZipFile

internal object AppSelfUpdater {
    private const val UPDATES_DIR = "updates"
    private const val SENBEI_ENTRY = "lib/arm64-v8a/libsenbei_jni.so"

    sealed interface Result {
        data object Installed : Result
        data class SignatureMismatch(
            val currentSha256: String,
            val incomingSha256: String,
            val apkFile: File,
            val versionName: String,
        ) : Result
    }

    fun cleanupStaleUpdates(context: Context) {
        val dir = File(context.cacheDir, UPDATES_DIR)
        if (dir.isDirectory) {
            dir.listFiles().orEmpty().forEach { runCatching { it.deleteRecursively() } }
        }
    }

    @Suppress("DEPRECATION")
    fun currentAppSignerSha256(context: Context): String? = runCatching {
        val pm = context.packageManager
        val signatures = if (Build.VERSION.SDK_INT >= 28) {
            pm.getPackageInfo(context.packageName, PackageManager.GET_SIGNING_CERTIFICATES)
                .signingInfo?.apkContentsSigners
        } else {
            pm.getPackageInfo(context.packageName, PackageManager.GET_SIGNATURES).signatures
        }
        val cert = signatures?.singleOrNull() ?: return null
        MessageDigest.getInstance("SHA-256")
            .digest(cert.toByteArray())
            .joinToString("") { "%02x".format(it) }
    }.getOrNull()

    suspend fun downloadAndInstall(
        context: Context,
        release: ErisReleaseClient.RemoteReleaseDescriptor,
        client: ErisReleaseClient = ErisReleaseClient(),
        beforeCommit: (Int) -> Unit = {},
        onProgress: (PackProgress) -> Unit,
    ): Result {
        if (Build.VERSION.SDK_INT >= 26) {
            check(context.packageManager.canRequestPackageInstalls()) {
                "Allow installs from Eris in Android settings first."
            }
        }
        val flavor = release.manifest.app.flavors.forSenbei(BuildConfig.INCLUDE_SENBEI)
        val updatesDir = File(context.cacheDir, UPDATES_DIR).apply { mkdirs() }
        val apkFile = File(updatesDir, flavor.asset)

        val title = "Updating Eris"
        val download = PackProgress(title, 1, 3, "Downloading APK", detailTotal = flavor.sizeBytes,
            detailUnit = PackProgressUnit.BYTES, detailText = flavor.asset)
        onProgress(download)
        client.downloadVerifiedAsset(
            release = release,
            assetName = flavor.asset,
            expectedSizeBytes = flavor.sizeBytes,
            expectedSha256 = flavor.sha256,
            destFile = apkFile,
        ) { done, total ->
            onProgress(download.copy(detailCurrent = done, detailTotal = total))
        }

        onProgress(PackProgress(title, 2, 3, "Verifying signature, version & flavor"))
        val verified = ApkSigningService.verifyApk(apkFile)
        check(verified.verified && verified.signerCertSha256s.size == 1) {
            apkFile.delete()
            "Downloaded APK failed signature verification: ${verified.errors.joinToString()}"
        }
        val incomingSigner = verified.signerCertSha256s.single().lowercase()
        check(incomingSigner == release.manifest.app.signerSha256.lowercase()) {
            apkFile.delete()
            "Downloaded APK signing certificate does not match eris-release.json"
        }

        val inspected = InputSplitDetector.inspectApk(apkFile)
        check(inspected.packageName == context.packageName) {
            apkFile.delete()
            "Downloaded APK has unexpected package '${inspected.packageName}'"
        }
        val incomingVersionCode = checkNotNull(inspected.versionCode) {
            apkFile.delete()
            "Downloaded APK versionCode is missing or unreadable"
        }
        val expectedVersionCode = release.manifest.app.versionCode.toLong()
        check(incomingVersionCode == expectedVersionCode) {
            apkFile.delete()
            "Downloaded APK versionCode ($incomingVersionCode) does not match eris-release.json ($expectedVersionCode)"
        }
        check(incomingVersionCode >= BuildConfig.VERSION_CODE.toLong()) {
            apkFile.delete()
            "Downloaded APK versionCode ($incomingVersionCode) is older than installed (${BuildConfig.VERSION_CODE})"
        }

        val hasSenbei = ZipFile(apkFile).use { it.getEntry(SENBEI_ENTRY) != null }
        check(hasSenbei == BuildConfig.INCLUDE_SENBEI) {
            apkFile.delete()
            val expected = if (BuildConfig.INCLUDE_SENBEI) "Senbei · On-device" else "AGPL-free"
            "Downloaded APK flavor does not match installed $expected build"
        }

        val currentSigner = currentAppSignerSha256(context)
        checkNotNull(currentSigner) { "Could not verify the installed Eris certificate" }
        if (!currentSigner.equals(incomingSigner, ignoreCase = true)) {
            return Result.SignatureMismatch(
                currentSha256 = currentSigner,
                incomingSha256 = incomingSigner,
                apkFile = apkFile,
                versionName = release.manifest.app.versionName,
            )
        }

        onProgress(PackProgress(title, 3, 3, "Starting Android installer"))
        // Android terminates the Eris process once in-place self-update commits; stale APKs
        // are pruned on next startup via cleanupStaleUpdates().
        SessionPackageInstaller.install(context, listOf(apkFile), targetPackage = context.packageName,
            beforeCommit = beforeCommit)
        return Result.Installed
    }
}
