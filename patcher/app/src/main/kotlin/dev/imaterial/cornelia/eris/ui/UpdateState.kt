package dev.imaterial.cornelia.eris.ui

import dev.imaterial.cornelia.eris.core.pack.PackManifest
import dev.imaterial.cornelia.eris.core.pack.PackManifestParser
import dev.imaterial.cornelia.eris.core.release.AppFlavorArtifact
import dev.imaterial.cornelia.eris.core.release.ErisReleaseClient
import dev.imaterial.cornelia.eris.core.release.NoReleasePublishedException
import dev.imaterial.cornelia.eris.core.release.UpdateChannel
import dev.imaterial.cornelia.eris.data.StorageMode
import dev.imaterial.cornelia.eris.installer.InstalledGame
import dev.imaterial.cornelia.eris.installer.SignaturePreflightCheck
import dev.imaterial.cornelia.eris.storage.PackCapabilities

internal sealed interface AppUpdateStatus {
    data object Unknown : AppUpdateStatus
    data object UpToDate : AppUpdateStatus
    data class ChannelEmpty(val channel: UpdateChannel) : AppUpdateStatus
    data class InstalledNewerThanChannel(
        val channel: UpdateChannel,
        val localVersionCode: Int,
        val remoteVersionName: String,
        val remoteVersionCode: Int,
    ) : AppUpdateStatus
    data class UpdateAvailable(
        val release: ErisReleaseClient.RemoteReleaseDescriptor,
        val flavor: AppFlavorArtifact,
        val sameVersionRebuild: Boolean,
    ) : AppUpdateStatus
    data class Error(val message: String) : AppUpdateStatus
}

internal sealed interface RuntimeUpdateStatus {
    data object Unknown : RuntimeUpdateStatus
    data class UpToDate(val sha256: String, val version: String) : RuntimeUpdateStatus
    data class NeedsInitialPatch(val reason: String) : RuntimeUpdateStatus
    data class RepatchWithBundled(
        val installedSha: String?,
        val bundledSha: String,
        val gameMode: StorageMode,
    ) : RuntimeUpdateStatus
    data class UpdateAppFirst(
        val installedSha: String?,
        val remoteSha: String,
        val remoteVersion: String,
    ) : RuntimeUpdateStatus
    data class DownloadAndRepatch(
        val release: ErisReleaseClient.RemoteReleaseDescriptor,
        val installedSha: String?,
        val remoteSha: String,
        val remoteVersion: String,
        val gameMode: StorageMode,
    ) : RuntimeUpdateStatus
}

internal sealed interface PackUpdateStatus {
    data object Unknown : PackUpdateStatus
    data object UpToDate : PackUpdateStatus
    data object NoRepository : PackUpdateStatus
    data class UpdateAvailable(
        val manifest: PackManifest,
        val downgradeToLeanWarning: Boolean,
        val requiresNewerRuntime: Boolean,
        val coreBytes: Long,
        val texturesBytes: Long?,
    ) : PackUpdateStatus
    data class Error(val message: String) : PackUpdateStatus
}

internal data class UnifiedUpdateSummary(
    val channel: UpdateChannel,
    val app: AppUpdateStatus,
    val runtime: RuntimeUpdateStatus,
    val pack: PackUpdateStatus,
    val checkedAtMs: Long,
) {
    val actionableCount: Int
        get() = listOf(
            app is AppUpdateStatus.UpdateAvailable,
            runtime is RuntimeUpdateStatus.RepatchWithBundled || runtime is RuntimeUpdateStatus.DownloadAndRepatch,
            pack is PackUpdateStatus.UpdateAvailable,
        ).count { it }

    val badgeLabel: String?
        get() = when {
            actionableCount == 0 -> null
            actionableCount == 1 && runtime is RuntimeUpdateStatus.RepatchWithBundled -> "Repatch ready"
            actionableCount == 1 -> "1 update"
            else -> "$actionableCount updates"
        }
}

internal object UpdateEvaluator {
    fun evaluateApp(
        channel: UpdateChannel,
        release: ErisReleaseClient.RemoteReleaseDescriptor?,
        error: Throwable?,
        localVersionCode: Int,
        localGitSha: String,
        includeSenbei: Boolean,
        bundledRuntimeSha: String?,
    ): AppUpdateStatus {
        if (error is NoReleasePublishedException) return AppUpdateStatus.ChannelEmpty(channel)
        if (error != null) return AppUpdateStatus.Error(error.message ?: error.javaClass.simpleName)
        if (release == null) return AppUpdateStatus.Unknown

        val manifest = release.manifest
        val remoteCode = manifest.app.versionCode
        val flavor = manifest.app.flavors.forSenbei(includeSenbei)

        return when {
            remoteCode > localVersionCode -> AppUpdateStatus.UpdateAvailable(
                release = release,
                flavor = flavor,
                sameVersionRebuild = false,
            )
            remoteCode < localVersionCode -> AppUpdateStatus.InstalledNewerThanChannel(
                channel = channel,
                localVersionCode = localVersionCode,
                remoteVersionName = manifest.app.versionName,
                remoteVersionCode = remoteCode,
            )
            else -> {
                val commitDiffers = localGitSha.isNotBlank() &&
                    !localGitSha.equals("local", ignoreCase = true) &&
                    !localGitSha.equals(manifest.commitSha, ignoreCase = true)
                val runtimeDiffers = bundledRuntimeSha != null &&
                    !bundledRuntimeSha.equals(manifest.runtime.arm64V8a.sha256, ignoreCase = true)
                if (commitDiffers || runtimeDiffers) {
                    AppUpdateStatus.UpdateAvailable(
                        release = release,
                        flavor = flavor,
                        sameVersionRebuild = true,
                    )
                } else {
                    AppUpdateStatus.UpToDate
                }
            }
        }
    }

    fun evaluateRuntime(
        game: InstalledGame?,
        signature: SignaturePreflightCheck?,
        bundledRuntimeSha: String?,
        bundledRuntimeVersion: String,
        appStatus: AppUpdateStatus,
        release: ErisReleaseClient.RemoteReleaseDescriptor?,
    ): RuntimeUpdateStatus {
        if (game == null) return RuntimeUpdateStatus.NeedsInitialPatch("Priconne JP is not installed.")
        val gameMode = game.mode
            ?: return RuntimeUpdateStatus.NeedsInitialPatch("Installed Priconne JP is not patched with Eris.")
        if (signature == SignaturePreflightCheck.IncompatibleSignature) {
            return RuntimeUpdateStatus.NeedsInitialPatch("Installed Priconne JP uses a different signing key.")
        }

        val installedSha = game.runtimeSha256
        // An older channel cannot supply a runtime upgrade or describe the bundled version.
        val remoteRuntime = release?.takeUnless { appStatus is AppUpdateStatus.InstalledNewerThanChannel }
            ?.manifest?.runtime
        val remoteSha = remoteRuntime?.arm64V8a?.sha256

        // Prioritize updating the signed Eris app first when remote has a newer runtime AND newer app.
        if (release != null &&
            remoteRuntime != null &&
            remoteSha != null &&
            bundledRuntimeSha != null &&
            !remoteSha.equals(bundledRuntimeSha, ignoreCase = true) &&
            (installedSha == null || !remoteSha.equals(installedSha, ignoreCase = true))
        ) {
            if (appStatus is AppUpdateStatus.UpdateAvailable) {
                return RuntimeUpdateStatus.UpdateAppFirst(
                    installedSha = installedSha,
                    remoteSha = remoteSha,
                    remoteVersion = remoteRuntime.version,
                )
            }
            return RuntimeUpdateStatus.DownloadAndRepatch(
                release = release,
                installedSha = installedSha,
                remoteSha = remoteSha,
                remoteVersion = remoteRuntime.version,
                gameMode = gameMode,
            )
        }

        // Bundled runtime inside Eris is newer than the runtime embedded in installed Priconne JP.
        if (bundledRuntimeSha != null &&
            (installedSha == null || !bundledRuntimeSha.equals(installedSha, ignoreCase = true))
        ) {
            return RuntimeUpdateStatus.RepatchWithBundled(
                installedSha = installedSha,
                bundledSha = bundledRuntimeSha,
                gameMode = gameMode,
            )
        }

        if (installedSha != null) {
            return RuntimeUpdateStatus.UpToDate(
                sha256 = installedSha,
                version = remoteRuntime?.version ?: bundledRuntimeVersion,
            )
        }
        return RuntimeUpdateStatus.Unknown
    }

    fun evaluatePack(
        selectedRepo: String,
        installed: PackCapabilities?,
        remoteManifest: PackManifest?,
        error: Throwable?,
        texturesWanted: Boolean,
        activeRuntimeVersion: String,
    ): PackUpdateStatus {
        if (selectedRepo.isBlank()) return PackUpdateStatus.NoRepository
        if (error != null) return PackUpdateStatus.Error(error.message ?: error.javaClass.simpleName)
        if (remoteManifest == null) return PackUpdateStatus.Unknown

        val tiers = remoteManifest.tiers ?: return PackUpdateStatus.Error("Remote pack manifest missing tiers")
        val state = installed?.state
        val texTier = tiers.textures
        val samePack = state != null && state.packId == remoteManifest.id
        val coreUpToDate = samePack && state != null && state.coreSha256.equals(tiers.core.sha256, ignoreCase = true)
        val texturesUpToDate = when {
            !samePack || state == null -> false
            texturesWanted && texTier != null -> state.texturesEnabled &&
                state.texturesSha256?.equals(texTier.sha256, ignoreCase = true) == true
            else -> !state.texturesEnabled
        }

        if (coreUpToDate && texturesUpToDate) return PackUpdateStatus.UpToDate

        val downgradeToLean = (installed?.androidStoryBundles ?: 0) > 0 &&
            remoteManifest.capabilities?.fullStories == false
        val requiresNewerRuntime = !PackManifestParser.isRuntimeVersionCompatible(
            activeRuntimeVersion,
            remoteManifest.minRuntimeVersion,
        )
        return PackUpdateStatus.UpdateAvailable(
            manifest = remoteManifest,
            downgradeToLeanWarning = downgradeToLean,
            requiresNewerRuntime = requiresNewerRuntime,
            coreBytes = tiers.core.sizeBytes,
            texturesBytes = tiers.textures?.sizeBytes,
        )
    }
}
