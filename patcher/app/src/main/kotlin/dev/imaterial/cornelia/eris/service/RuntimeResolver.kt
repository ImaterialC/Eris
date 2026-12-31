package dev.imaterial.cornelia.eris.service

import android.content.Context
import dev.imaterial.cornelia.eris.BuildConfig
import dev.imaterial.cornelia.eris.core.apk.Elf16KbValidator
import dev.imaterial.cornelia.eris.core.pack.TierDownloader
import dev.imaterial.cornelia.eris.core.release.ErisReleaseClient
import dev.imaterial.cornelia.eris.core.release.ErisReleaseClient.RemoteReleaseDescriptor
import dev.imaterial.cornelia.eris.core.release.UpdateChannel
import dev.imaterial.cornelia.eris.installer.InstalledGame
import java.io.File

internal fun officialRelease(channel: UpdateChannel) = ErisReleaseClient().fetchLatest(channel).also {
    require(it.manifest.channel.equals(channel.id, true)) { "Release channel mismatch" }
}

internal data class RuntimeTarget(val sha: String, val version: String, val download: RemoteReleaseDescriptor?) {
    companion object {
        fun select(bundled: String?, version: String, release: RemoteReleaseDescriptor?, newerApp: Boolean): RuntimeTarget? {
            val remote = release?.manifest?.runtime
            if (remote != null && (bundled == null || !newerApp)) {
                val sha = remote.arm64V8a.sha256
                return RuntimeTarget(sha, remote.version, release.takeUnless { sha.equals(bundled, true) })
            }
            return bundled?.let { RuntimeTarget(it, version, null) }
        }

        fun forApp(context: Context, release: RemoteReleaseDescriptor?): RuntimeTarget =
            checkNotNull(select(InstalledGame.computeBundledRuntimeSha256(context), BuildConfig.ERIS_RUNTIME_VERSION,
                release, (release?.manifest?.app?.versionCode ?: 0) < BuildConfig.VERSION_CODE)) {
                "Priconne JP runtime unavailable. Retry online or choose liberis.so in Patcher."
            }
    }

    fun prepare(context: Context, dir: File, progress: (Long, Long) -> Unit = { _, _ -> }): File {
        val file = if (download == null) {
            File(dir, "liberis.so").also { dest ->
                context.assets.open(PatchingService.RUNTIME).use { input -> dest.outputStream().use { input.copyTo(it) } }
                check(TierDownloader.sha256File(dest).equals(sha, true))
            }
        } else {
            val asset = download.manifest.runtime.arm64V8a
            val cache = File(context.cacheDir, "runtime").apply { mkdirs() }
            val dest = File(cache, "$sha.so")
            if (runCatching { TierDownloader.verifyLocalFile(dest, asset.sizeBytes, sha) }.isFailure) {
                ErisReleaseClient().downloadVerifiedAsset(download, asset.asset, asset.sizeBytes, sha, dest, progress)
            }
            dest
        }
        Elf16KbValidator.requireAarch6416Kb(file, "liberis.so")
        return file
    }
}
