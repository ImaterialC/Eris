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
import dev.imaterial.cornelia.eris.data.AppOrientation
import dev.imaterial.cornelia.eris.data.Appearance
import dev.imaterial.cornelia.eris.data.RuntimeConfigStore as Store
import dev.imaterial.cornelia.eris.data.StartTab
import dev.imaterial.cornelia.eris.data.ThemeMode
import dev.imaterial.cornelia.eris.ui.components.CollapsibleGradientCard
import kotlinx.serialization.json.JsonPrimitive
import dev.imaterial.cornelia.eris.data.StorageMode
import dev.imaterial.cornelia.eris.installer.ShizukuInstaller
import dev.imaterial.cornelia.eris.ui.*

@Composable
internal fun AdvancedScreen(vm: ErisAppViewModel, enabled: Boolean, links: SectionLinks) {
    val context = LocalContext.current
    val permission = rememberLauncherForActivityResult(RequestPermission()) { vm.refresh() }
    val folder = rememberLauncherForActivityResult(OpenDocumentTree()) { it?.let(vm::grant) }
    fun manage(action: String) = vm.attempt {
        context.startActivity(Intent(action, Uri.parse("package:${context.packageName}")))
    }
    FontRisk(vm, enabled)
    ConfigNotice(vm, enabled)
    CollapsibleGradientCard(Store.Category.DEBUG.title, initiallyExpanded = false, reveal = links.reveal(Section.DEBUG)) {
        StorySwap(vm, enabled, links)
        ConfigFlag(vm, enabled, "Bundle redirection", "enable_bundle_redirection")
        ConfigFlag(vm, enabled, "Dump missing strings", "dump_missing_strings")
        ConfigFlag(vm, enabled, "Allow legacy font bundles (risky)", "allow_legacy_font_bundles")
        Text("Log level")
        Choices(Store.levels, Store.level(vm.config ?: Store.defaults), enabled && vm.config != null && vm.hasStorage) {
            vm.edit("log_level", JsonPrimitive(it))
        }
        CategoryReset(vm, enabled, Store.Category.DEBUG)
    }
    TextureScopeEditor(vm, enabled)
    CollapsibleGradientCard("Show eris.log", initiallyExpanded = false) {
        Console(vm.log.ifBlank { "No runtime log available in ${vm.mode.label}" })
        Row {
            TextButton(onClick = vm::refresh, enabled = enabled) { Text("Refresh") }
            TextButton(enabled = vm.log.isNotEmpty(), onClick = {
                context.getSystemService(ClipboardManager::class.java)?.setPrimaryClip(ClipData.newPlainText("eris.log", vm.log))
                vm.message = "Log copied"
            }) { Text("Copy log") }
        }
    }
    CollapsibleGradientCard("Translation storage", reveal = links.reveal(Section.STORAGE)) {
        Text("Default storage · Android/media", style = MaterialTheme.typography.titleSmall)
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
    CollapsibleGradientCard("Installation") {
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
    CollapsibleGradientCard("Appearance & app") {
        val current = vm.appearance
        Text("Orientation")
        Choices(AppOrientation.entries, current.orientation) { vm.customize(current.copy(orientation = it)) }
        Text("Auto follows your device’s rotation settings.", style = MaterialTheme.typography.bodySmall)
        Text("Theme")
        Choices(ThemeMode.entries, current.themeMode) { vm.customize(current.copy(themeMode = it)) }
        Toggle("Material You dynamic color", current.dynamic, Build.VERSION.SDK_INT >= 31) {
            vm.customize(current.copy(dynamic = it))
        }
        if (Build.VERSION.SDK_INT < 31) Text("Dynamic color requires Android 12 or later.")
        Toggle("Show splash screen", current.showIntro, true) { vm.customize(current.copy(showIntro = it)) }
        Text("Start tab")
        Choices(StartTab.entries, current.startTab) { vm.customize(current.copy(startTab = it)) }
        ResetFooter(current != Appearance(), enabled, vm::resetAppearance)
    }
}

@Composable
private fun StorySwap(vm: ErisAppViewModel, enabled: Boolean, links: SectionLinks) {
    val health = vm.health
    val count = health.pack?.androidStoryBundles
    // Never trap an already enabled switch when a parent is turned off or a pack changes.
    ConfigFlag(vm, enabled && (health.canSwap || health.swapRequested), "Story bundle swap", "enable_story_bundle_swap")
    if (vm.config == null) return
    if (health.missingParents.isNotEmpty()) {
        val missing = health.missingParents.joinToString(" and ")
        val verb = if (health.missingParents.size == 1) "is" else "are"
        DependencyNote("Paused while $missing $verb off.", "Enable required", enabled,
            onClick = vm::enableStoryRequirements)
    }
    when {
        health.pack == null -> DependencyNote("Story swap needs an installed Full Story pack.",
            "Go to Packs", enabled) { links.open(Section.PACKS) }
        count == null -> DependencyNote("Can’t verify the Android story index. Check the installed pack.",
            "Go to Packs", enabled) { links.open(Section.PACKS) }
        count == 0 -> DependencyNote("Lean pack · JSON only. Swap needs a Full Story pack.",
            "Import Full pack", enabled, onClick = links.importPack)
        health.canSwap && health.swapRequested -> Text("Swap on · ${"%,d".format(count)} Android story bundles",
            style = MaterialTheme.typography.labelMedium, color = MaterialTheme.colorScheme.primary)
    }
}

@Composable
private fun SignerPanel(vm: ErisAppViewModel, enabled: Boolean) {
    val context = LocalContext.current
    val load = rememberLauncherForActivityResult(OpenDocument()) { vm.importUri = it }
    val save = rememberLauncherForActivityResult(CreateDocument("application/x-pkcs12")) { vm.exportUri = it }
    var regenerate by remember { mutableStateOf(false) }
    val warning = "Replacing your key prevents updates to games signed with the previous key. Export a backup first."
    CollapsibleGradientCard("Signing key · SHA-256") {
        Text(vm.signer.ifEmpty { "Signing key unavailable" }, style = MaterialTheme.typography.bodySmall)
        if (vm.fallback) Text("Android Keystore unavailable. The password is stored in private app preferences.",
            color = MaterialTheme.colorScheme.error)
        TextButton(enabled = vm.signer.isNotBlank(), onClick = {
            context.getSystemService(ClipboardManager::class.java)?.setPrimaryClip(ClipData.newPlainText("SHA-256", vm.signer))
            vm.message = "Certificate fingerprint copied"
        }) { Text("Copy fingerprint") }
        Text("Keep a password-protected backup before clearing app data or changing devices.")
        OutlinedButton(enabled = enabled && vm.signer.isNotBlank(), onClick = { save.launch("eris-signing.p12") }) { Text("Export .p12") }
        OutlinedButton(enabled = enabled, onClick = { load.launch(arrayOf("*/*")) }) { Text("Import .p12 or .jks") }
        TextButton(enabled = enabled, onClick = { regenerate = true }) { Text("Regenerate key") }
    }
    if (regenerate) AlertDialog(onDismissRequest = { regenerate = false }, title = { Text("Generate a new key?") },
        text = { Text(warning) }, confirmButton = {
            TextButton(onClick = { regenerate = false; vm.regenerate() }) { Text("Replace key") }
        }, dismissButton = { TextButton(onClick = { regenerate = false }) { Text("Cancel") } })
}

@Composable
internal fun KeyFileDialog(vm: ErisAppViewModel, enabled: Boolean) {
    val warning = "Replacing your key prevents updates to games signed with the previous key. Export a backup first."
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

@Composable
private fun TextureScopeEditor(vm: ErisAppViewModel, enabled: Boolean) {
    CollapsibleGradientCard("Path-scoped textures", initiallyExpanded = false) {
        val canEdit = enabled && vm.hasStorage && vm.config != null
        val rules = vm.textureRules
        Text("Match exact texture names to game bundles. Changes take effect after a game restart.")
        OutlinedButton(onClick = vm::loadTextureRules, enabled = canEdit) {
            Text(if (rules == null) "Load pack rules" else "Reload rules and settings")
        }
        val root = vm.config ?: return@CollapsibleGradientCard
        if (rules == null) return@CollapsibleGradientCard
        val saved = remember(root[Store.SCOPES]) { runCatching { Store.scopeChanges(root) }.getOrNull() }
        if (saved == null) {
            Text("Invalid texture overrides. Reset this section to restore pack defaults.")
        } else {
            var draft by remember(rules.pack, saved) { mutableStateOf(saved) }
            var query by remember(rules.pack) { mutableStateOf("") }
            val effective = (rules.defaults + draft.add) - draft.remove
            Text("${effective.size} scoped · ${rules.defaults.size} pack defaults · revision ${rules.revision.take(10)}")
            Text("Changes from pack defaults · +${draft.add.size} / −${draft.remove.size}")
            OutlinedTextField(
                value = query, onValueChange = { query = it }, singleLine = true,
                label = { Text("Search or enter exact name") },
                modifier = Modifier.fillMaxWidth(),
                isError = query.isNotEmpty() && !Store.validScopeName(query)
            )
            val names = (rules.defaults + draft.add + draft.remove).sorted()
                .filter { it.contains(query, ignoreCase = true) }
            var page by remember(query, draft) { mutableIntStateOf(0) }
            fun status(name: String): String = when {
                name in draft.remove && name in rules.defaults -> "Replacement disabled"
                name in draft.remove -> "Override no longer needed"
                name in rules.blocked || name in draft.add && name !in rules.hints && name !in rules.defaults ->
                    "Waiting for a pack binding"
                name in draft.add && name !in rules.defaults -> "Local addition"
                name in rules.defaults -> "Pack default"
                name in rules.hints -> "Binding available"
                name in rules.available -> "Flat lookup only"
                else -> "Missing from pack"
            }
            names.drop(page * 6).take(6).forEach { name ->
                TextButton(onClick = { query = name }) { Text("$name · ${status(name)}") }
            }
            if (names.size > 6) Row {
                TextButton(onClick = { page-- }, enabled = page > 0) { Text("Previous") }
                TextButton(onClick = { page++ }, enabled = (page + 1) * 6 < names.size) { Text("Next") }
            }
            if (Store.validScopeName(query)) {
                Text(status(query))
                Row {
                    TextButton(onClick = { draft = draft.change(query, true) },
                        enabled = canEdit && query !in effective && query !in rules.defaults && draft.add.size < 256) {
                        Text("Add")
                    }
                    TextButton(onClick = { draft = draft.change(query, false) },
                        enabled = canEdit && query in rules.defaults && query !in draft.remove && draft.remove.size < 256) {
                        Text("Disable")
                    }
                    TextButton(onClick = { draft = draft.change(query, null) },
                        enabled = canEdit && (query in draft.add || query in draft.remove)) { Text("Inherit") }
                }
            }
            if (draft != saved) {
                val changed = (saved.add + saved.remove + draft.add + draft.remove).filter {
                    (it in saved.add) != (it in draft.add) || (it in saved.remove) != (it in draft.remove)
                }
                Text(changed.sorted().joinToString("\n") { "$it · ${status(it)}" })
                Button(onClick = { vm.saveTextureRules(rules, draft) }, enabled = canEdit) { Text("Save changes") }
            }
        }
        OutlinedButton(onClick = { vm.saveTextureRules(rules, null) },
            enabled = canEdit && Store.SCOPES in root) { Text("Reset texture scope overrides") }
    }
}
