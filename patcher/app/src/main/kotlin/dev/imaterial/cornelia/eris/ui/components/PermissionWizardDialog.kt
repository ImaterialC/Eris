package dev.imaterial.cornelia.eris.ui.components

import android.content.Intent
import android.net.Uri
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts.*
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.unit.dp
import dev.imaterial.cornelia.eris.ui.ErisAppViewModel
import android.Manifest
import android.os.Build
import android.provider.Settings
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.graphics.Color

internal fun canContinueSetup(install: Boolean, files: Boolean, resolving: Boolean) =
    install && files && !resolving

@Composable
internal fun PermissionWizardDialog(vm: ErisAppViewModel, done: () -> Unit) {
    val context = LocalContext.current
    val uri = Uri.parse("package:${context.packageName}")
    var confirm by rememberSaveable { mutableStateOf(false) }
    var error by remember { mutableStateOf<String?>(null) }
    val legacy = rememberLauncherForActivityResult(RequestPermission()) { allowed ->
        vm.refresh()
        if (!allowed) error = "Open Eris app settings and allow file access under Permissions."
    }
    fun open(intent: Intent) {
        runCatching { context.startActivity(intent) }.onFailure {
            error = "Grant this permission to Eris in Android Settings under Special app access."
        }
    }
    if (confirm) {
        AlertDialog(onDismissRequest = { confirm = false }, title = { Text("Skip guided setup?") },
            text = { Text("You can choose a folder manually or save and share APKs. Install / Update All needs both permissions. Automatic key recovery needs access to the game folder.") },
            confirmButton = { TextButton(onClick = { vm.closeWizard(true) }) { Text("Use advanced mode") } },
            dismissButton = { TextButton(onClick = { confirm = false }) { Text("Go back") } })
        return
    }
    AlertDialog(onDismissRequest = {}, title = { Text("Set up Eris") },
        text = {
            Column(Modifier.verticalScroll(rememberScrollState()), verticalArrangement = Arrangement.spacedBy(10.dp)) {
                PermissionRow("Install unknown apps", vm.canInstall, "Allow Eris to install and update Priconne JP.") {
                    open(Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES, uri))
                }
                PermissionRow(if (Build.VERSION.SDK_INT >= 30) "All files access" else "File access",
                    vm.filePermission, "Eris saves translations and a recovery key in the Priconne JP folder. Anyone who can read that key can sign game updates. Keep it private.") {
                    when {
                        Build.VERSION.SDK_INT >= 30 -> {
                            val scoped = Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION, uri)
                            if (runCatching { context.startActivity(scoped) }.isFailure)
                                open(Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION))
                        }
                        error != null -> open(Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS, uri))
                        else -> legacy.launch(Manifest.permission.WRITE_EXTERNAL_STORAGE)
                    }
                }
                error?.let { Text(it, color = MaterialTheme.colorScheme.error) }
                if (vm.filePermission && vm.resolving) Text("Checking for a saved signing key…")
            }
        },
        confirmButton = {
            Button(enabled = canContinueSetup(vm.canInstall, vm.filePermission, vm.resolving),
                onClick = { vm.closeWizard(false); done() }) { Text("Continue to Eris") }
        },
        dismissButton = { TextButton(onClick = { confirm = true }) {
            Text("Advanced mode (skip)", style = MaterialTheme.typography.labelSmall)
        } })
}

@Composable
private fun PermissionRow(title: String, granted: Boolean, explanation: String, request: () -> Unit) {
    Text(if (granted) "✓ $title" else title, style = MaterialTheme.typography.titleMedium,
        color = if (granted) Color(0xFF29945D) else MaterialTheme.colorScheme.onSurface)
    Text(explanation)
    if (!granted) OutlinedButton(onClick = request) { Text("Allow $title") }
}
