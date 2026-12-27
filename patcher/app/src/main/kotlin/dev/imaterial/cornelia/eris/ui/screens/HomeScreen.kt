package dev.imaterial.cornelia.eris.ui.screens

import androidx.compose.foundation.layout.*
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.platform.LocalContext
import dev.imaterial.cornelia.eris.installer.GAME
import dev.imaterial.cornelia.eris.installer.SignaturePreflightCheck.*
import dev.imaterial.cornelia.eris.ui.*

@Composable
fun HomeScreen(vm: ErisAppViewModel, enabled: Boolean, showPacks: () -> Unit) {
    val context = LocalContext.current
    var expanded by rememberSaveable { mutableStateOf(false) }
    FilledTonalCard("Game status", MaterialTheme.colorScheme.primaryContainer) {
        Text(when (vm.signature) {
            NotInstalled -> "Game not installed"
            CompatibleErisSignature -> "Installed · Signing key matches"
            IncompatibleSignature -> "Installed · Different signing key"
            null -> "Checking signing key…"
        })
        Text(if (vm.runtime) "Bundled Eris runtime" else "Custom runtime required")
        SuggestionChip(onClick = vm::refresh, label = {
            Text(if (vm.senbei) "Senbei · On-device" else "Pre-unpacked libraries")
        })
        Button(enabled = vm.signature != null && vm.signature != NotInstalled, onClick = {
            vm.attempt {
                context.startActivity(requireNotNull(context.packageManager.getLaunchIntentForPackage(GAME)) {
                    "No game launcher found"
                })
            }
        }) { Text("Launch game") }
    }
    Panel("Active pack") {
        val pack = vm.installed
        Text(when {
            !vm.hasStorage -> "Grant storage access in Settings"
            pack == null -> "No translation pack installed"
            else -> "${pack.packId} · ${pack.version}" + if (pack.texturesEnabled) " · Textures" else " · Core"
        })
        val repo = pack?.repoUrl?.takeIf { it in vm.repos } ?: vm.selected
        FilledTonalButton(enabled = enabled, onClick = {
            showPacks()
            if (repo.isNotEmpty()) vm.previewPack(repo)
        }) { Text(if (repo.isEmpty()) "Manage packs" else "Check for updates") }
    }
    Panel("Diagnostics") {
        AssistChip(onClick = vm::refresh, label = { Text(if (vm.hasStorage) "Storage granted" else "Storage unavailable") })
        AssistChip(onClick = vm::refresh, label = { Text("Shizuku · ${vm.shizuku}") })
        TextButton(onClick = { expanded = !expanded; if (expanded) vm.refresh() }) {
            Text(if (expanded) "Hide eris.log" else "Show eris.log")
        }
        if (expanded) Console(vm.log.ifBlank { "No runtime log available" })
    }
}
