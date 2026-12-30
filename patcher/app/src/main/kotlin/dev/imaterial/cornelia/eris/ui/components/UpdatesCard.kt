package dev.imaterial.cornelia.eris.ui.components

import android.content.Intent
import android.net.Uri
import android.os.Build
import android.provider.Settings
import android.text.format.Formatter
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts.CreateDocument
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.input.PasswordVisualTransformation
import androidx.compose.ui.unit.dp
import dev.imaterial.cornelia.eris.BuildConfig
import dev.imaterial.cornelia.eris.core.release.ErisReleaseClient
import dev.imaterial.cornelia.eris.core.release.UpdateChannel
import dev.imaterial.cornelia.eris.data.Delivery
import dev.imaterial.cornelia.eris.installer.AppSelfUpdater
import dev.imaterial.cornelia.eris.installer.ShizukuInstaller
import dev.imaterial.cornelia.eris.installer.XapkExporter
import dev.imaterial.cornelia.eris.service.PatchingService
import dev.imaterial.cornelia.eris.ui.*
import dev.imaterial.cornelia.eris.ui.screens.Choices
import java.text.DateFormat
import java.util.Date

@Composable
internal fun UpdatesCard(vm: ErisAppViewModel, enabled: Boolean, links: SectionLinks) {
    val context = LocalContext.current
    var pendingSaveRuntime by remember { mutableStateOf<ErisReleaseClient.RemoteReleaseDescriptor?>(null) }
    val saveRepatch = rememberLauncherForActivityResult(
        CreateDocument(if ((vm.game?.sourceApkPaths?.size ?: 0) == 1) "application/vnd.android.package-archive" else "application/zip")
    ) { uri ->
        val rel = pendingSaveRuntime
        pendingSaveRuntime = null
        if (uri != null) {
            vm.repatchInstalledGame(rel, uri)
            links.open(Section.GAME)
        }
    }

    val summary = vm.updates
    val appStatus = summary?.app ?: AppUpdateStatus.Unknown
    val runtimeStatus = vm.localRuntimeStatus
    val packStatus = summary?.pack ?: PackUpdateStatus.Unknown

    CollapsibleGradientCard("Updates", reveal = links.reveal(Section.UPDATES)) {
        Text("Release channel", style = MaterialTheme.typography.labelMedium)
        Choices(UpdateChannel.entries, vm.updateChannel, enabled && !vm.checkingUpdates) { ch ->
            vm.chooseUpdateChannel(ch)
        }
        Toggle("Check updates on app open", vm.autoCheck, enabled, vm::toggleAutoCheck)
        GradientPillButton(
            label = if (vm.checkingUpdates) "Checking updates…" else "Check all updates",
            modifier = Modifier.fillMaxWidth(),
            enabled = enabled && !vm.checkingUpdates,
        ) {
            vm.checkAllUpdates(automatic = false)
        }
        summary?.let {
            val stamp = remember(it.checkedAtMs) {
                DateFormat.getTimeInstance(DateFormat.SHORT).format(Date(it.checkedAtMs))
            }
            Text("Last checked · $stamp · ${it.channel.label}",
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant)
        }

        HorizontalDivider()

        // 1. Eris App + Flavor
        val flavorLabel = if (BuildConfig.INCLUDE_SENBEI) "Senbei · On-device" else "AGPL-free"
        UpdateRowHeader("Eris App · $flavorLabel", "v${BuildConfig.VERSION_NAME} (${BuildConfig.VERSION_CODE})")
        when (appStatus) {
            AppUpdateStatus.Unknown -> Text(
                "Tap Check all updates to check ${vm.updateChannel.label} releases.",
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
            AppUpdateStatus.UpToDate -> Text(
                "✓ Up to date",
                style = MaterialTheme.typography.labelMedium,
                color = MaterialTheme.colorScheme.primary,
            )
            is AppUpdateStatus.ChannelEmpty -> {
                Text("No ${appStatus.channel.label} release published yet.", style = MaterialTheme.typography.bodySmall)
                if (appStatus.channel == UpdateChannel.STABLE) {
                    OutlinedButton(enabled = enabled && !vm.checkingUpdates, onClick = {
                        vm.chooseUpdateChannel(UpdateChannel.NIGHTLY)
                        vm.checkAllUpdates(automatic = false)
                    }) { Text("Switch to Nightly") }
                }
            }
            is AppUpdateStatus.InstalledNewerThanChannel -> Text(
                "Installed build (${appStatus.localVersionCode}) is newer than ${appStatus.channel.label} " +
                    "${appStatus.remoteVersionName} (${appStatus.remoteVersionCode}). Android blocks downgrades.",
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
            is AppUpdateStatus.UpdateAvailable -> {
                val manifest = appStatus.release.manifest
                val sizeText = Formatter.formatFileSize(context, appStatus.flavor.sizeBytes)
                Text(
                    "Available: v${manifest.app.versionName} (${manifest.app.versionCode}) · $sizeText",
                    style = MaterialTheme.typography.bodySmall,
                    color = MaterialTheme.colorScheme.primary,
                )
                if (manifest.notes.isNotBlank()) {
                    Text(
                        manifest.notes.lines().take(3).joinToString("\n"),
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                    )
                }
                if (Build.VERSION.SDK_INT >= 26 && !vm.canInstall) {
                    OutlinedButton(enabled = enabled, onClick = {
                        vm.attempt {
                            context.startActivity(
                                Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES, Uri.parse("package:${context.packageName}"))
                            )
                        }
                    }) { Text("Allow installs from Eris") }
                } else {
                    FilledTonalButton(enabled = enabled, onClick = { vm.startAppSelfUpdate(appStatus.release) }) {
                        Text(if (appStatus.sameVersionRebuild) "Reinstall Eris" else "Update Eris · $sizeText")
                    }
                }
            }
            is AppUpdateStatus.Error -> Text(
                "App check failed: ${appStatus.message}",
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.error,
            )
        }

        HorizontalDivider()

        // 2. Priconne JP Runtime (liberis.so)
        val installedSha = vm.game?.runtimeSha256?.take(8)
        val bundledSha = vm.bundledRuntimeSha?.take(8)
        UpdateRowHeader(
            "Priconne Runtime · liberis.so",
            installedSha?.let { "Game $it" } ?: "Not detected",
        )
        if (vm.signature == dev.imaterial.cornelia.eris.installer.SignaturePreflightCheck.TrackBMatch) {
            Text("Install / Update All updates the game and runtime together.")
        } else when (runtimeStatus) {
            RuntimeUpdateStatus.Unknown -> Text(
                bundledSha?.let { "Bundled runtime $it · Check game status in Patcher." }
                    ?: "Bundled runtime unavailable.",
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
            is RuntimeUpdateStatus.UpToDate -> Text(
                "✓ Up to date · v${runtimeStatus.version} (${runtimeStatus.sha256.take(8)})",
                style = MaterialTheme.typography.labelMedium,
                color = MaterialTheme.colorScheme.primary,
            )
            is RuntimeUpdateStatus.NeedsInitialPatch -> {
                Text(runtimeStatus.reason, style = MaterialTheme.typography.bodySmall)
                OutlinedButton(enabled = enabled, onClick = { links.open(Section.GAME) }) {
                    Text("Open Patcher")
                }
            }
            is RuntimeUpdateStatus.UpdateAppFirst -> Text(
                "Newer runtime v${runtimeStatus.remoteVersion} (${runtimeStatus.remoteSha.take(8)}) is included in the Eris update above. Update Eris first, then repatch Priconne JP.",
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.primary,
            )
            is RuntimeUpdateStatus.RepatchWithBundled -> {
                Text(
                    "Bundled liberis.so (${runtimeStatus.bundledSha.take(8)}) differs from installed Priconne JP (${runtimeStatus.installedSha?.take(8) ?: "unknown"}).",
                    style = MaterialTheme.typography.bodySmall,
                    color = MaterialTheme.colorScheme.primary,
                )
                if (vm.mismatchedMode != null) {
                    Text(
                        "Repatch preserves the game’s ${runtimeStatus.gameMode.label} storage mode.",
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                    )
                }
                RepatchActionButton(
                    vm = vm,
                    enabled = enabled,
                    label = "Repatch Priconne JP",
                    links = links,
                    onRunDirect = {
                        vm.repatchInstalledGame(null, null)
                        links.open(Section.GAME)
                    },
                    onSavePicker = {
                        pendingSaveRuntime = null
                        saveRepatch.launch(PatchingService.exportName((vm.game?.sourceApkPaths?.size ?: 0) == 1))
                    },
                )
            }
            is RuntimeUpdateStatus.DownloadAndRepatch -> {
                val rtSize = Formatter.formatFileSize(context, runtimeStatus.release.manifest.runtime.arm64V8a.sizeBytes)
                Text(
                    "Newer runtime v${runtimeStatus.remoteVersion} (${runtimeStatus.remoteSha.take(8)}) available · $rtSize",
                    style = MaterialTheme.typography.bodySmall,
                    color = MaterialTheme.colorScheme.primary,
                )
                RepatchActionButton(
                    vm = vm,
                    enabled = enabled,
                    label = "Download & repatch · $rtSize",
                    links = links,
                    onRunDirect = {
                        vm.repatchInstalledGame(runtimeStatus.release, null)
                        links.open(Section.GAME)
                    },
                    onSavePicker = {
                        pendingSaveRuntime = runtimeStatus.release
                        saveRepatch.launch(PatchingService.exportName((vm.game?.sourceApkPaths?.size ?: 0) == 1))
                    },
                )
            }
        }

        HorizontalDivider()

        // 3. Translation Pack
        UpdateRowHeader("Translation Pack", vm.installed?.version ?: "Not installed")
        when (packStatus) {
            PackUpdateStatus.Unknown -> Text(
                if (vm.selected.isNotBlank()) "Source: ${vm.selected}" else "No pack repository selected.",
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
            PackUpdateStatus.NoRepository -> Text(
                "Add a pack repository in Resources & translation packs below.",
                style = MaterialTheme.typography.bodySmall,
            )
            PackUpdateStatus.UpToDate -> Text(
                "✓ Up to date · ${vm.installed?.version.orEmpty()}",
                style = MaterialTheme.typography.labelMedium,
                color = MaterialTheme.colorScheme.primary,
            )
            is PackUpdateStatus.UpdateAvailable -> {
                val manifest = packStatus.manifest
                val storiesLabel = when (val count = manifest.capabilities?.androidStoryBundles) {
                    null -> null
                    0 -> "Lean Stories (JSON)"
                    else -> "Full Stories (${"%,d".format(count)})"
                }
                val coreSize = Formatter.formatFileSize(context, packStatus.coreBytes)
                val texSize = packStatus.texturesBytes?.let { Formatter.formatFileSize(context, it) }
                val summaryLine = buildString {
                    append("Available: ${manifest.version}")
                    if (storiesLabel != null) append(" · $storiesLabel")
                    append(" · Core $coreSize")
                    if (texSize != null) append(" · Textures $texSize")
                }
                Text(summaryLine, style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.primary)
                if (packStatus.downgradeToLeanWarning) {
                    Text(
                        "Warning: remote pack is Lean (JSON only) and will remove installed Full Story bundles.",
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.error,
                    )
                }
                if (packStatus.requiresNewerRuntime) {
                    Text(
                        "Requires runtime ${manifest.minRuntimeVersion}. Update Eris first.",
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.error,
                    )
                }
                if (!vm.hasStorage) {
                    OutlinedButton(enabled = enabled, onClick = { links.open(Section.STORAGE) }) {
                        Text("Grant storage access")
                    }
                } else if (!packStatus.requiresNewerRuntime) {
                    FilledTonalButton(enabled = enabled, onClick = { vm.install() }) {
                        Text(vm.packAction)
                    }
                }
                TextButton(enabled = enabled, onClick = { vm.preview = manifest }) {
                    Text("Review pack details")
                }
            }
            is PackUpdateStatus.Error -> Text(
                "Pack check failed: ${packStatus.message}",
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.error,
            )
        }
    }

    vm.selfUpdateMismatch?.let { mismatch ->
        SignatureMismatchMigrationDialog(vm, mismatch, enabled) {
            vm.selfUpdateMismatch = null
        }
    }
}

@Composable
private fun UpdateRowHeader(title: String, badge: String) {
    Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
        Text(title, Modifier.weight(1f), style = MaterialTheme.typography.titleSmall)
        Text(badge, fontFamily = FontFamily.Monospace, style = MaterialTheme.typography.labelSmall,
            color = MaterialTheme.colorScheme.onSurfaceVariant)
    }
}

@Composable
private fun RepatchActionButton(
    vm: ErisAppViewModel,
    enabled: Boolean,
    label: String,
    links: SectionLinks,
    onRunDirect: () -> Unit,
    onSavePicker: () -> Unit,
) {
    val deliveryPermissionOk = when (vm.delivery) {
        Delivery.SESSION -> vm.canInstall
        Delivery.SHIZUKU -> vm.shizuku == ShizukuInstaller.Status.Ready
        else -> true
    }
    if (!deliveryPermissionOk) {
        OutlinedButton(enabled = enabled, onClick = { links.open(Section.STORAGE) }) {
            Text("Set up ${vm.delivery.label} in Advanced")
        }
    } else {
        FilledTonalButton(enabled = enabled, onClick = {
            if (vm.delivery == Delivery.SAVE) onSavePicker() else onRunDirect()
        }) {
            Text("$label · ${vm.delivery.label}")
        }
    }
}

@Composable
private fun SignatureMismatchMigrationDialog(
    vm: ErisAppViewModel,
    mismatch: AppSelfUpdater.Result.SignatureMismatch,
    enabled: Boolean,
    onDismiss: () -> Unit,
) {
    val context = LocalContext.current
    var pendingExportUri by remember { mutableStateOf<Uri?>(null) }
    val pickExport = rememberLauncherForActivityResult(CreateDocument("application/x-pkcs12")) {
        pendingExportUri = it
    }
    val pickSaveApk = rememberLauncherForActivityResult(CreateDocument("application/vnd.android.package-archive")) { uri ->
        if (uri != null) {
            vm.attempt {
                XapkExporter.save(context, mismatch.apkFile, uri)
                vm.message = "Saved ${mismatch.apkFile.name}"
            }
        }
    }

    AlertDialog(
        onDismissRequest = onDismiss,
        title = { Text("Different Eris signing key") },
        text = {
            Column(Modifier.verticalScroll(rememberScrollState()), verticalArrangement = Arrangement.spacedBy(10.dp)) {
                Text(
                    "Eris ${mismatch.versionName} is signed with a different certificate than this installed build " +
                        "(for example, moving from an older CI debug build to the signed release keystore)."
                )
                Text(
                    "Uninstalling Eris deletes your internal Priconne signing key. Export a .p12 backup FIRST so future Priconne JP updates stay in-place.",
                    color = MaterialTheme.colorScheme.error,
                    style = MaterialTheme.typography.titleSmall,
                )
                Text(
                    "Current: ${mismatch.currentSha256.take(16)}…\nIncoming: ${mismatch.incomingSha256.take(16)}…",
                    fontFamily = FontFamily.Monospace,
                    style = MaterialTheme.typography.bodySmall,
                )
                FilledTonalButton(
                    enabled = enabled,
                    modifier = Modifier.fillMaxWidth(),
                    onClick = { pickExport.launch("eris-signing.p12") },
                ) { Text("1. Export Priconne signing key (.p12)") }
                OutlinedButton(
                    enabled = enabled,
                    modifier = Modifier.fillMaxWidth(),
                    onClick = { pickSaveApk.launch(mismatch.apkFile.name) },
                ) { Text("2. Save downloaded APK") }
                OutlinedButton(
                    enabled = enabled,
                    modifier = Modifier.fillMaxWidth(),
                    onClick = {
                        vm.attempt { context.startActivity(XapkExporter.share(context, mismatch.apkFile)) }
                    },
                ) { Text("Share downloaded APK") }
                OutlinedButton(
                    enabled = enabled,
                    modifier = Modifier.fillMaxWidth(),
                    onClick = {
                        vm.attempt {
                            context.startActivity(Intent(Intent.ACTION_DELETE, Uri.parse("package:${context.packageName}")))
                        }
                    },
                ) { Text("3. Uninstall current Eris") }
                Text(
                    "4. Install the saved APK, open Eris → Advanced → Import .p12 to restore your Priconne signing key.",
                    style = MaterialTheme.typography.bodySmall,
                )
            }
        },
        confirmButton = { TextButton(onClick = onDismiss) { Text("Close") } },
    )

    pendingExportUri?.let { uri ->
        var password by remember { mutableStateOf("") }
        var confirm by remember { mutableStateOf("") }
        AlertDialog(
            onDismissRequest = { pendingExportUri = null },
            title = { Text("Back up Priconne signing key") },
            text = {
                Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    OutlinedTextField(
                        password, { password = it }, singleLine = true,
                        label = { Text("Backup password") },
                        visualTransformation = PasswordVisualTransformation(),
                    )
                    OutlinedTextField(
                        confirm, { confirm = it }, singleLine = true,
                        label = { Text("Confirm password") },
                        visualTransformation = PasswordVisualTransformation(),
                    )
                }
            },
            confirmButton = {
                TextButton(
                    enabled = enabled && password.isNotBlank() && password == confirm,
                    onClick = {
                        vm.exportKey(uri, password)
                        pendingExportUri = null
                    },
                ) { Text("Export") }
            },
            dismissButton = { TextButton(onClick = { pendingExportUri = null }) { Text("Cancel") } },
        )
    }
}
