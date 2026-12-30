package dev.imaterial.cornelia.eris.ui.screens

import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import dev.imaterial.cornelia.eris.BuildConfig
import dev.imaterial.cornelia.eris.storage.PackCapabilities
import androidx.compose.ui.text.input.PasswordVisualTransformation
import dev.imaterial.cornelia.eris.ui.components.*
import dev.imaterial.cornelia.eris.ui.*

@Composable
internal fun PacksScreen(vm: ErisAppViewModel, enabled: Boolean, links: SectionLinks) {
    var editor by remember { mutableStateOf<String?>(null) }
    var removing by remember { mutableStateOf(false) }
    CollapsibleGradientCard("Resources & translation packs", reveal = links.reveal(Section.PACKS)) {
        Text(vm.installed?.let { "Installed · ${it.packId} ${it.version}" }
            ?: if (vm.hasStorage) "No pack installed" else "Storage access needed")
        vm.health.pack?.let { PackPills(it) }
        vm.health.newerRuntime?.let {
            Text("This pack requires runtime $it. Eris bundles ${BuildConfig.ERIS_RUNTIME_VERSION}.",
                color = MaterialTheme.colorScheme.error)
        }
        Text("Pack repositories support owner/repo, owner/repo@tag (e.g. ImaterialC/Eris-Release@pack-en-latest), or a direct HTTPS manifest URL.",
            style = MaterialTheme.typography.bodySmall)
        if (vm.selected.isEmpty()) {
            Text("Add a repository below to check for pack updates.", color = MaterialTheme.colorScheme.primary)
        }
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
        GradientPillButton(vm.packAction, Modifier.fillMaxWidth(),
            enabled && vm.hasStorage && vm.selected.isNotEmpty()) { vm.install() }
        TextButton(onClick = { vm.previewPack() }, enabled = enabled && vm.selected.isNotEmpty()) {
            Text("Review pack details")
        }
        Toggle("Include textures", vm.textures, enabled, vm::toggleTextures)
        Text("Turning textures off removes previously managed textures on the next install.",
            style = MaterialTheme.typography.bodySmall)
        if (!vm.hasStorage) TextButton(onClick = { links.open(Section.STORAGE) }) { Text("Grant storage access in Advanced") }
        HorizontalDivider()
        Text("Choose a bundle ZIP or select eris-pack.json and the core ZIP together. " +
            if (vm.textures) "Include the texture ZIP if the pack offers one." else "Textures will be skipped.")
        OutlinedButton(enabled = enabled && vm.hasStorage, onClick = links.importPack) {
            Text("Import local pack")
        }
    }
    editor?.let { original ->
        var input by remember { mutableStateOf(original) }
        var token by remember { mutableStateOf("") }
        AlertDialog(onDismissRequest = { editor = null }, title = { Text("Pack repository") }, text = {
            Column(Modifier.verticalScroll(rememberScrollState())) {
                Text("Use owner/repo, owner/repo@tag, a GitHub URL, or a direct HTTPS link to eris-pack.json.")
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

@OptIn(ExperimentalLayoutApi::class)
@Composable
private fun PackPills(pack: PackCapabilities) {
    val counts = pack.counts
    val stories = pack.androidStoryBundles
    val labels = listOf(
        if (counts == null) "Core unknown" else "Core",
        when (stories) {
            null -> "Stories unknown"
            0 -> "Lean Stories (JSON)"
            else -> "Full Stories (${"%,d".format(stories)})"
        },
        if (pack.state.texturesEnabled) "Textures" else if ((pack.counts?.texturesIndex ?: 0) > 0) "Indexed textures" else "No textures",
        counts?.let { "Fonts (${it.fonts})" } ?: "Fonts unknown",
        counts?.let { "ConstText (${"%,d".format(it.constText)})" } ?: "ConstText unknown"
    )
    FlowRow(horizontalArrangement = Arrangement.spacedBy(6.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
        labels.forEach { label ->
            Surface(color = MaterialTheme.colorScheme.primaryContainer, shape = MaterialTheme.shapes.large) {
                Text(label, Modifier.padding(horizontal = 10.dp, vertical = 5.dp),
                    style = MaterialTheme.typography.labelMedium)
            }
        }
    }
    if (counts == null || stories == null) {
        Text("Pack details could not be verified. Reinstall the pack to refresh its metadata.",
            style = MaterialTheme.typography.bodySmall)
    }
}
