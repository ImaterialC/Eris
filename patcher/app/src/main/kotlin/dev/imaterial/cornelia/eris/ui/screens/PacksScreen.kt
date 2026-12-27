package dev.imaterial.cornelia.eris.ui.screens

import android.text.format.Formatter
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts.OpenMultipleDocuments
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.input.PasswordVisualTransformation
import dev.imaterial.cornelia.eris.BuildConfig
import dev.imaterial.cornelia.eris.core.pack.PackManifestParser
import dev.imaterial.cornelia.eris.ui.*

@Composable
fun PacksScreen(vm: ErisAppViewModel, enabled: Boolean, settings: () -> Unit) {
    var editor by remember { mutableStateOf<String?>(null) }
    var removing by remember { mutableStateOf(false) }
    var credits by remember { mutableStateOf(false) }
    val local = rememberLauncherForActivityResult(OpenMultipleDocuments()) {
        if (it.isNotEmpty()) vm.install(it)
    }
    Panel("Pack repositories") {
        vm.repos.forEach { repo ->
            FilterChip(selected = repo == vm.selected, enabled = enabled,
                onClick = { vm.select(repo) }, label = { Text(repo) })
        }
        Row {
            TextButton(onClick = { editor = "" }, enabled = enabled) { Text("Add") }
            if (vm.selected.isNotEmpty()) {
                TextButton(onClick = { editor = vm.selected }, enabled = enabled) { Text("Edit") }
                TextButton(onClick = { removing = true }, enabled = enabled) { Text("Remove") }
            }
        }
        OutlinedButton(enabled = enabled && vm.selected.isNotEmpty(), onClick = { vm.previewPack() }) {
            Text("Preview latest release")
        }
    }
    Panel("Install options") {
        Toggle("Include textures", vm.textures, enabled, vm::toggleTextures)
        Text("Turning textures off removes previously managed textures on the next install.",
            style = MaterialTheme.typography.bodySmall)
        if (!vm.hasStorage) TextButton(onClick = settings) { Text("Grant storage access in Settings") }
    }
    vm.preview?.let { pack ->
        val context = LocalContext.current
        val current = BuildConfig.ERIS_RUNTIME_VERSION
        val compatible = PackManifestParser.isRuntimeVersionCompatible(current, pack.minRuntimeVersion)
        FilledTonalCard(pack.name, MaterialTheme.colorScheme.primaryContainer) {
            Text("${pack.languageName ?: pack.language} · ${pack.version} · ${pack.author}")
            vm.installed?.let { Text("Installed · ${it.packId} ${it.version}") }
            Text("Requires Eris ${pack.minRuntimeVersion} · Bundled version $current")
            if (!compatible) Text("Update Eris before installing this pack.", color = MaterialTheme.colorScheme.error)
            pack.tiers?.let { tiers ->
                Text("Core · ${Formatter.formatFileSize(context, tiers.core.sizeBytes)}")
                Text(tiers.textures?.let { "Textures · ${Formatter.formatFileSize(context, it.sizeBytes)}" }
                    ?: "No texture tier")
            }
            if (pack.credits.isNotEmpty()) TextButton(onClick = { credits = true }) { Text("Credits") }
            Button(enabled = enabled && vm.hasStorage && compatible, onClick = { vm.install() }) {
                Text(if (vm.installed?.packId == pack.id) "Update pack" else "Install pack")
            }
        }
        if (credits) AlertDialog(onDismissRequest = { credits = false }, title = { Text("Credits") },
            text = { Text(pack.credits.joinToString("\n"), Modifier.verticalScroll(rememberScrollState())) },
            confirmButton = { TextButton(onClick = { credits = false }) { Text("Done") } })
    }
    Panel("Local import") {
        Text("Choose one bundle ZIP or select eris-pack.json and the core and optional texture ZIPs together.")
        OutlinedButton(enabled = enabled && vm.hasStorage, onClick = { local.launch(arrayOf("*/*")) }) {
            Text("Import local pack")
        }
    }
    editor?.let { original ->
        var input by remember { mutableStateOf(original) }
        var token by remember { mutableStateOf("") }
        AlertDialog(onDismissRequest = { editor = null }, title = { Text("Pack repository") }, text = {
            Column(Modifier.verticalScroll(rememberScrollState())) {
                Text("Use owner/repo, a GitHub URL or a direct HTTPS link to eris-pack.json.")
                OutlinedTextField(input, { input = it }, label = { Text("Repository") }, singleLine = true)
                OutlinedTextField(token, { token = it }, label = { Text("Optional bearer token") },
                    singleLine = true, visualTransformation = PasswordVisualTransformation())
                Text("Tokens stay in memory for this session. Saving a blank token clears it.")
            }
        }, confirmButton = {
            TextButton(enabled = input.isNotBlank(), onClick = {
                vm.saveRepo(original.ifEmpty { null }, input, token)
                if (vm.message == null) editor = null
            }) { Text("Save") }
        }, dismissButton = { TextButton(onClick = { editor = null }) { Text("Cancel") } })
    }
    if (removing) AlertDialog(onDismissRequest = { removing = false }, title = { Text("Remove repository?") },
        text = { Text("${vm.selected} will leave this list. Installed files stay on your device.") },
        confirmButton = { TextButton(onClick = { vm.removeRepo(); removing = false }) { Text("Remove") } },
        dismissButton = { TextButton(onClick = { removing = false }) { Text("Cancel") } })
}
