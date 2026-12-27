package dev.imaterial.cornelia.eris.ui.screens

import android.Manifest
import android.content.ClipData
import android.content.ClipboardManager
import android.content.Intent
import android.net.Uri
import android.os.Build
import android.provider.Settings
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts.*
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.input.PasswordVisualTransformation
import dev.imaterial.cornelia.eris.BuildConfig
import dev.imaterial.cornelia.eris.data.StorageMode
import dev.imaterial.cornelia.eris.installer.ShizukuInstaller
import dev.imaterial.cornelia.eris.ui.*

@Composable
fun SettingsScreen(vm: ErisAppViewModel, enabled: Boolean) {
    val context = LocalContext.current
    val permission = rememberLauncherForActivityResult(RequestPermission()) { vm.refresh() }
    val folder = rememberLauncherForActivityResult(OpenDocumentTree()) { it?.let(vm::grant) }
    fun manage(action: String) = vm.attempt {
        context.startActivity(Intent(action, Uri.parse("package:${context.packageName}")))
    }
    Panel("Translation storage") {
        StorageToggle(vm, enabled)
        Text(if (vm.hasStorage) "Access granted" else "Access needed")
        if (vm.mode == StorageMode.INTERNAL_PROVIDER) {
            Text("Select the Eris root in Priconne JP. Keep enough free space for a local copy of the pack.")
            OutlinedButton(enabled = enabled, onClick = { folder.launch(vm.storage.initialUri) }) {
                Text("Select Eris folder")
            }
        } else {
            OutlinedButton(enabled = enabled, onClick = {
                if (Build.VERSION.SDK_INT >= 30) manage(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION)
                else permission.launch(Manifest.permission.WRITE_EXTERNAL_STORAGE)
            }) { Text("Manage storage permission") }
        }
    }
    Panel("Installation") {
        if (Build.VERSION.SDK_INT >= 26) OutlinedButton(onClick = {
            manage(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES)
        }) { Text(if (vm.canInstall) "Manage Android installer" else "Allow installs from Eris") }
        if (Build.VERSION.SDK_INT >= 33) TextButton(onClick = {
            permission.launch(Manifest.permission.POST_NOTIFICATIONS)
        }) { Text("Allow progress notifications") }
        HorizontalDivider()
        Text(when (vm.shizuku) {
            ShizukuInstaller.Status.Offline -> "Shizuku offline · Start Shizuku to use it"
            ShizukuInstaller.Status.PermissionRequired -> "Shizuku needs permission"
            ShizukuInstaller.Status.Ready -> "Shizuku ready"
        })
        if (vm.shizuku == ShizukuInstaller.Status.PermissionRequired) {
            OutlinedButton(onClick = { vm.attempt { ShizukuInstaller.request() } }) { Text("Grant Shizuku access") }
        }
    }
    SignerPanel(vm, enabled)
    Panel("About Eris · ${BuildConfig.VERSION_NAME}") {
        Text("Priconne JP · ARM64 · Runtime ${BuildConfig.ERIS_RUNTIME_VERSION}")
        Text(if (BuildConfig.INCLUDE_SENBEI) "This build includes Senbei under AGPL-3.0-only."
            else "This build excludes Senbei and requires pre-unpacked game libraries.")
        fun open(url: String) = vm.attempt { context.startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(url))) }
        TextButton(onClick = { open("https://github.com/ImaterialC/Eris") }) { Text("Project source") }
        if (BuildConfig.INCLUDE_SENBEI) TextButton(onClick = {
            open("https://www.gnu.org/licenses/agpl-3.0.html")
        }) { Text("Read AGPL-3.0") }
    }
}

@Composable
private fun SignerPanel(vm: ErisAppViewModel, enabled: Boolean) {
    val context = LocalContext.current
    val load = rememberLauncherForActivityResult(OpenDocument()) { vm.importUri = it }
    val save = rememberLauncherForActivityResult(CreateDocument("application/x-pkcs12")) { vm.exportUri = it }
    var regenerate by remember { mutableStateOf(false) }
    val warning = "Replacing your key prevents updates to games signed with the previous key. Export a backup first."
    Panel("Signing key · SHA-256") {
        Text(vm.signer.ifEmpty { "Signing key unavailable" }, style = MaterialTheme.typography.bodySmall)
        if (vm.fallback) Text("Android Keystore unavailable. The password is stored in private app preferences.",
            color = MaterialTheme.colorScheme.error)
        TextButton(enabled = vm.signer.isNotBlank(), onClick = {
            context.getSystemService(ClipboardManager::class.java)?.setPrimaryClip(ClipData.newPlainText("SHA-256", vm.signer))
            vm.message = "Certificate fingerprint copied"
        }) { Text("Copy fingerprint") }
        Text("Keep a password-protected backup before clearing app data or changing devices.")
        OutlinedButton(enabled = enabled, onClick = { save.launch("eris-signing.p12") }) { Text("Export .p12") }
        OutlinedButton(enabled = enabled, onClick = { load.launch(arrayOf("*/*")) }) { Text("Import .p12 or .jks") }
        TextButton(enabled = enabled, onClick = { regenerate = true }) { Text("Regenerate key") }
    }
    if (regenerate) AlertDialog(onDismissRequest = { regenerate = false }, title = { Text("Generate a new key?") },
        text = { Text(warning) }, confirmButton = {
            TextButton(onClick = { regenerate = false; vm.regenerate() }) { Text("Replace key") }
        }, dismissButton = { TextButton(onClick = { regenerate = false }) { Text("Cancel") } })
    val incoming = vm.importUri
    val export = vm.exportUri
    if (incoming != null || export != null) {
        fun close() { vm.importUri = null; vm.exportUri = null }
        var password by remember { mutableStateOf("") }
        var second by remember { mutableStateOf("") }
        var alias by remember { mutableStateOf("") }
        AlertDialog(onDismissRequest = ::close, title = { Text(if (incoming != null) "Replace key" else "Back up key") },
            text = {
                Column(Modifier.verticalScroll(rememberScrollState())) {
                    if (incoming != null) Text(warning)
                    OutlinedTextField(password, { password = it }, singleLine = true,
                        label = { Text("Keystore password") }, visualTransformation = PasswordVisualTransformation())
                    if (incoming != null) OutlinedTextField(alias, { alias = it }, singleLine = true,
                        label = { Text("Optional alias") })
                    OutlinedTextField(second, { second = it }, singleLine = true,
                        label = { Text(if (incoming != null) "Key password if different" else "Confirm password") },
                        visualTransformation = PasswordVisualTransformation())
                }
            }, confirmButton = {
                TextButton(enabled = enabled && (incoming != null || password.isNotBlank() && password == second),
                    onClick = {
                        if (incoming != null) vm.importKey(incoming, password, alias, second)
                        else vm.exportKey(requireNotNull(export), password)
                        close()
                    }) { Text(if (incoming != null) "Import" else "Export") }
            }, dismissButton = { TextButton(onClick = ::close) { Text("Cancel") } })
    }
}
