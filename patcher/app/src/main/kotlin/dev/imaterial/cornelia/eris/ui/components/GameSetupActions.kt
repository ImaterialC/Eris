package dev.imaterial.cornelia.eris.ui.components

import android.Manifest
import android.content.Intent
import android.net.Uri
import android.os.Build
import android.provider.Settings
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts.*
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import dev.imaterial.cornelia.eris.BuildConfig
import dev.imaterial.cornelia.eris.core.release.ErisGameRelease
import dev.imaterial.cornelia.eris.data.StorageMode
import dev.imaterial.cornelia.eris.installer.SignaturePreflightCheck.*
import dev.imaterial.cornelia.eris.service.PatchJobState
import dev.imaterial.cornelia.eris.service.Stage
import dev.imaterial.cornelia.eris.ui.ErisAppViewModel

private enum class SetupAction { Automatic, Original, Prepatched, English }

@Composable
internal fun GameSetupActions(vm: ErisAppViewModel, enabled: Boolean, job: PatchJobState) {
    val context = LocalContext.current
    val appUri = Uri.parse("package:${context.packageName}")
    var action by rememberSaveable { mutableStateOf(SetupAction.Automatic) }
    val picker = rememberLauncherForActivityResult(OpenDocument()) { uri ->
        if (uri != null) vm.setup(false, uri, false)
    }
    fun start() = vm.attempt {
        check(vm.storage.hasAccess()) { "Storage access is required to install English." }
        if (action == SetupAction.Original) picker.launch(arrayOf("*/*"))
        else vm.setup(action == SetupAction.Prepatched, null, action == SetupAction.English)
    }
    val folder = rememberLauncherForActivityResult(OpenDocumentTree()) { tree ->
        if (tree != null) vm.attempt { vm.storage.grant(tree); start() }
    }
    val media = rememberLauncherForActivityResult(StartActivityForResult()) { start() }
    val legacy = rememberLauncherForActivityResult(RequestPermission()) { start() }
    fun storage() = vm.attempt {
        val mode = vm.game?.mode ?: StorageMode.ANDROID_MEDIA
        if (mode != vm.mode) vm.setInternal(mode == StorageMode.INTERNAL_PROVIDER)
        when {
            vm.storage.hasAccess() -> start()
            mode == StorageMode.INTERNAL_PROVIDER -> folder.launch(vm.storage.initialUri)
            Build.VERSION.SDK_INT >= 30 -> media.launch(Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION, appUri))
            else -> legacy.launch(Manifest.permission.WRITE_EXTERNAL_STORAGE)
        }
    }
    fun canInstall() = Build.VERSION.SDK_INT < 26 || context.packageManager.canRequestPackageInstalls()
    val install = rememberLauncherForActivityResult(StartActivityForResult()) {
        if (canInstall()) storage() else vm.message = "Allow installs from Eris to continue."
    }
    fun begin(next: SetupAction) = vm.attempt {
        action = next
        if (next == SetupAction.English || canInstall()) storage()
        else install.launch(Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES, appUri))
    }

    val route = vm.signature
    val ready = enabled && vm.initialRefreshDone && route != null
    val available = route?.localInstallAllowed == true || route == TrackBMatch
    val failed = job.guided && (job.stage == Stage.Failed || job.stage == Stage.TimedOut)
    val local = vm.senbei && vm.runtime
    val fallback = route == NotInstalled && ErisGameRelease.validPin(BuildConfig.TRACK_B_SIGNER_SHA256)
    Text(route?.guidance ?: "Checking game signature…", style = MaterialTheme.typography.bodySmall)
    if (failed) {
        Text(listOfNotNull(job.progress?.stageLabel, job.log.lastOrNull()).joinToString(" · "),
            color = MaterialTheme.colorScheme.error)
    } else if (job.guided && job.stage == Stage.Finished && vm.health.patched) {
        Text(job.log.lastOrNull().orEmpty())
    }
    if (!available) return
    Text("Includes English core, full stories and textures.", style = MaterialTheme.typography.bodySmall)
    GradientPillButton("Install / Update All", Modifier.fillMaxWidth(),
        ready && (route == TrackBMatch || local || route == TrackAMatch)) { begin(SetupAction.Automatic) }
    if (!local && route != TrackBMatch) {
        Text("Local game patching requires the Senbei edition with a bundled runtime.")
    }
    if (fallback && (!local || failed)) {
        OutlinedButton(enabled = ready, onClick = { begin(SetupAction.Prepatched) }) {
            Text("Use pre-patched game")
        }
    }
    if (failed && !job.englishPending && local && route != TrackBMatch) {
        OutlinedButton(enabled = ready, onClick = { begin(SetupAction.Original) }) { Text("Choose original XAPK") }
    }
    if (vm.health.patched && (job.englishPending || !vm.health.packReady || vm.health.missingTextures)) {
        OutlinedButton(enabled = ready, onClick = { begin(SetupAction.English) }) { Text("Resume English setup") }
    }
}
