package dev.imaterial.cornelia.eris.ui.screens

import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.unit.dp
import dev.imaterial.cornelia.eris.data.RuntimeConfigStore as Store
import dev.imaterial.cornelia.eris.ui.*
import dev.imaterial.cornelia.eris.ui.components.CollapsibleGradientCard
import dev.imaterial.cornelia.eris.service.PatchJobState
import dev.imaterial.cornelia.eris.ui.components.GameSetupActions
import dev.imaterial.cornelia.eris.ui.components.UpdatesCard
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlin.math.roundToInt

@Composable
internal fun HomeScreen(vm: ErisAppViewModel, enabled: Boolean, links: SectionLinks, job: PatchJobState) {
    val health = vm.health
    GameSetupActions(vm, enabled, job, links)
    if (vm.initialRefreshDone && !health.ready && health.patched) SetupReadiness(vm, links)
    FontRisk(vm, enabled)
    ConfigNotice(vm, enabled)
    val config = vm.config ?: Store.defaults
    val editable = enabled && vm.config != null && vm.hasStorage
    CollapsibleGradientCard(Store.Category.BASIC.title) {
        ConfigFlag(vm, editable, "UI translation", "enable_ui_translation")
        ConfigFlag(vm, editable, "MasterDB translation", "enable_master_translation")
        ConfigFlag(vm, editable, "Story translation", "enable_story_translation")
        if (health.pack != null && health.swapRequested && !health.canSwap) {
            DependencyNote("Story bundle swap is paused. Check its requirements in Advanced.",
                "Review swap", enabled) { links.open(Section.DEBUG) }
        }
        ConfigFlag(vm, editable, "Texture replacement", "enable_texture_replacement")
        if (health.missingTextures) {
            DependencyNote("Core only. Turn on Include textures and reinstall a pack with textures.",
                "Go to Packs", enabled) { links.open(Section.PACKS) }
        }
        ConfigFlag(vm, editable, "Custom font", "enable_custom_font")
        if (health.missingFonts) {
            DependencyNote("This pack has no fonts. Priconne uses its default font.",
                "Go to Packs", enabled) { links.open(Section.PACKS) }
        }
        ConfigFlag(vm, editable, "Text settings", "enable_text_settings")
        CategoryReset(vm, enabled, Store.Category.BASIC)
    }
    UpdatesCard(vm, enabled, links)
    PacksScreen(vm, enabled, links)
    CollapsibleGradientCard("Story & runtime modules", initiallyExpanded = false) {
        ConfigFlag(vm, editable, "Story Instant & Auto", "enabled")
        if (health.game?.storyModuleDetected != true) {
            val reason = if (health.game?.storyModuleDetected == null && health.patched)
                "Couldn’t verify the installed runtime." else "Requires the Phase 4A-2 runtime."
            DependencyNote("$reason Settings save now and take effect after patching with Phase 4A-2 or later.",
                "Patcher", enabled) { links.open(Section.GAME) }
        }
        val active = Store.flag(config, "enabled")
        Column(Modifier.alpha(if (active) 1f else 0.65f), verticalArrangement = Arrangement.spacedBy(8.dp)) {
            ConfigFlag(vm, editable && active, "Instant text reveal", "instant_text_reveal")
            TimingControls(vm, config, editable && active)
        }
        ResetFooter(Store.isModuleCustomized(config, Store.STORY), editable, vm::resetStoryModule)
    }
    CollapsibleGradientCard("Texture downloads", initiallyExpanded = false) {
        ConfigFlag(vm, editable, "Fetch missing textures in game", Store.REMOTE)
        Text("Downloads use GitHub. Cached files remain available offline.")
        Toggle("Use PriconneRe-TL release bundle for bulk downloads (> 1,000 files)",
            vm.useReleaseBundleForBulkTextures, enabled) { vm.preferReleaseBundle(it) }
        Text("Sets the default in the download dialog. Up to 1,000 missing files download in parallel automatically.")
        ResetFooter(Store.isCategoryCustomized(config, setOf(Store.REMOTE)), editable, vm::resetRemote)
        val indexed = (health.pack?.counts?.texturesIndex ?: 0) > 0
        val sync = enabled && vm.hasStorage && indexed
        if (!indexed) Text("Install a core pack with a texture index to sync files.")
        Button(enabled = sync, onClick = { vm.syncTextures(false) }) { Text("Sync UI Atlases") }
        OutlinedButton(enabled = sync, onClick = { vm.syncTextures(true) }) { Text("Download all textures offline") }
    }
    CollapsibleGradientCard("Dynamic text and unit search", initiallyExpanded = false) {
        for ((id, label) in listOf(
            Store.REGEX to "Dynamic UI translations",
            Store.ALIAS to "English unit search",
            Store.SKILL to "Unit skill details",
        )) {
            Toggle(label, Store.moduleEnabled(config, id), editable) { vm.editSwitch(id, it) }
            ResetFooter(Store.isModuleCustomized(config, id), editable) { vm.resetSwitch(id, label) }
        }
    }
    CollapsibleGradientCard("Monster Details", initiallyExpanded = false) {
        Toggle("Enable improved Monster Details", Store.monsterEnabled(config), editable) {
            vm.editMonster("enabled", JsonPrimitive(it))
        }
        val saved = Store.bullet(config)
        var symbol by remember(config, vm.mode) { mutableStateOf(saved) }
        val normalized = Store.normalizeSymbol(symbol)
        OutlinedTextField(
            value = symbol, onValueChange = { symbol = it }, singleLine = true,
            enabled = editable, isError = normalized == null,
            label = { Text("Shadow bullet symbol") },
            supportingText = { Text("Use 1–8 characters without spaces or markup. Default ►") }
        )
        OutlinedButton(
            enabled = editable && normalized != null && normalized != saved,
            onClick = { vm.editMonster(Store.BULLET, JsonPrimitive(symbol)) }
        ) { Text("Save symbol") }
        ResetFooter(Store.isModuleCustomized(config, Store.MONSTER), editable, vm::resetMonsterModule)
    }
    CollapsibleGradientCard(Store.Category.GRAPHICS.title) {
        ConfigFlag(vm, editable, "Unlock FPS in menus and stories", "fps_unlock")
        val unlocked = Store.flag(config, "fps_unlock")
        Text(if (unlocked) "Target FPS · ${Store.fps(config)}" else "Target FPS is paused while Unlock FPS is off.")
        Choices(listOf(30, 60), Store.fps(config), editable && unlocked) { vm.edit("target_fps", JsonPrimitive(it)) }
        CategoryReset(vm, enabled, Store.Category.GRAPHICS)
    }
}

@OptIn(ExperimentalLayoutApi::class)
@Composable
private fun SetupReadiness(vm: ErisAppViewModel, links: SectionLinks) {
    val health = vm.health
    val storageReady = health.access && (!health.patched || health.storageMatches)
    val next = when {
        !health.patched -> Section.GAME
        !storageReady -> Section.STORAGE
        !health.packReady -> Section.PACKS
        else -> Section.CONFIG
    }
    Text(when (next) {
        Section.GAME -> if (health.game == null) "Patch and install Priconne JP to get started."
            else "Patch the installed game to use Eris translations."
        Section.STORAGE -> if (!health.storageMatches) "Match the game’s storage mode to continue."
            else "Grant access to ${health.mode.label}."
        Section.PACKS -> if (health.pack == null) "Install a translation pack to enable translations."
            else "Check the installed pack metadata."
        else -> "Check config.json before launching."
    }, style = MaterialTheme.typography.bodySmall)
    FlowRow(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
        @Composable
        fun Step(name: String, passed: Boolean, section: Section) {
            if (passed) {
                Surface(shape = MaterialTheme.shapes.large, color = MaterialTheme.colorScheme.primaryContainer,
                    modifier = Modifier.padding(vertical = 8.dp)) {
                    Text("✓ $name", Modifier.padding(horizontal = 10.dp, vertical = 7.dp),
                        style = MaterialTheme.typography.labelMedium)
                }
            } else AssistChip(onClick = { links.open(section) }, label = { Text(name) })
        }
        Step("Game", health.patched, Section.GAME)
        Step("Storage", storageReady, Section.STORAGE)
        Step("Pack", health.packReady, if (health.access) Section.PACKS else Section.STORAGE)
        Step("Launch", health.ready, next)
    }
}

@Composable
internal fun <T> Choices(values: List<T>, current: T, enabled: Boolean = true, select: (T) -> Unit) {
    Row(Modifier.horizontalScroll(rememberScrollState()), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
        values.forEach { value ->
            FilterChip(selected = current == value, enabled = enabled, onClick = { select(value) },
                label = { Text(value.toString().lowercase().replaceFirstChar { it.uppercase() }) })
        }
    }
}

@Composable
internal fun ConfigNotice(vm: ErisAppViewModel, enabled: Boolean) {
    val error = vm.configError
    if (error == null) {
        Text(when {
            vm.mismatchedMode != null -> "Settings here apply to ${vm.mode.label}. Match the game or repatch to use them."
            !vm.hasStorage -> "Grant storage access to edit config.json."
            vm.config == null -> "Reading config.json…"
            else -> "Changes save automatically. Restart the game to apply them."
        }, style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
    } else {
        FilledTonalCard("Cannot edit config.json", MaterialTheme.colorScheme.errorContainer) {
            Text(error)
            TextButton(onClick = vm::refresh, enabled = enabled) { Text("Reload") }
            vm.malformed?.let { original ->
                var confirm by remember(original, vm.mode) { mutableStateOf(false) }
                OutlinedButton(onClick = { confirm = true }, enabled = enabled) { Text("Reset config.json") }
                if (confirm) AlertDialog(onDismissRequest = { confirm = false },
                    title = { Text("Reset config.json?") },
                    text = { Text("This replaces the entire file, including unknown settings and modules. Back it up first.") },
                    confirmButton = {
                        TextButton(enabled = enabled, onClick = { confirm = false; vm.resetConfig(original) }) { Text("Reset") }
                    }, dismissButton = { TextButton(onClick = { confirm = false }) { Text("Cancel") } })
            }
        }
    }
}

@Composable
internal fun ConfigFlag(vm: ErisAppViewModel, enabled: Boolean, label: String, key: String) {
    Toggle(label, Store.flag(vm.config ?: Store.defaults, key), enabled && vm.config != null && vm.hasStorage) {
        vm.edit(key, JsonPrimitive(it))
    }
}

@Composable
private fun TimingControls(vm: ErisAppViewModel, config: JsonObject, enabled: Boolean) {
    // Only commit on release. Keep the preview responsive while dragging.
    var moving by remember(config, enabled) { mutableStateOf<Pair<String, Int>?>(null) }
    fun ms(key: String) = moving?.takeIf { it.first == key }?.second ?: Store.duration(config, key)
    val min = ms(Store.MIN)
    val max = ms(Store.MAX)
    if (min <= max) {
        val wait = (ms("auto_base_wait_ms") + 50 * ms("auto_ms_per_char")).coerceIn(min, max)
        Text("50-char silent line ≈ ${"%,d".format(wait)} ms", color = MaterialTheme.colorScheme.primary)
    } else Text("Lower the minimum or raise the maximum wait.", color = MaterialTheme.colorScheme.error)
    Store.timings.forEach { spec ->
        val range = when (spec.key) {
            Store.MIN -> spec.range.first..minOf(max, spec.range.last)
            Store.MAX -> maxOf(min, spec.range.first)..spec.range.last
            else -> spec.range
        }
        val value = ms(spec.key)
        Column {
            Row(verticalAlignment = Alignment.CenterVertically) {
                Text(spec.label, Modifier.weight(1f))
                Text("$value ms", fontFamily = FontFamily.Monospace, style = MaterialTheme.typography.bodySmall)
            }
            Slider(value = value.toFloat(), enabled = enabled,
                valueRange = range.first.toFloat()..range.last.toFloat(),
                onValueChange = { moving = spec.key to it.roundToInt() },
                onValueChangeFinished = {
                    moving?.takeIf { it.first == spec.key }?.let { vm.edit(it.first, JsonPrimitive(it.second)) }
                    moving = null
                })
        }
    }
}
