package dev.imaterial.cornelia.eris.ui

import android.content.Intent
import android.content.res.Configuration
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts.OpenMultipleDocuments
import androidx.compose.foundation.Image
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.text.selection.SelectionContainer
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.saveable.rememberSaveableStateHolder
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.LifecycleResumeEffect
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import dev.imaterial.cornelia.eris.BuildConfig
import dev.imaterial.cornelia.eris.R
import dev.imaterial.cornelia.eris.data.RuntimeConfigStore as Store
import dev.imaterial.cornelia.eris.data.StartTab
import dev.imaterial.cornelia.eris.data.StorageMode
import dev.imaterial.cornelia.eris.installer.SessionPackageInstaller
import dev.imaterial.cornelia.eris.installer.SignaturePreflightCheck.*
import dev.imaterial.cornelia.eris.service.PatchingService
import dev.imaterial.cornelia.eris.service.Stage
import dev.imaterial.cornelia.eris.ui.components.*
import dev.imaterial.cornelia.eris.ui.screens.*
import kotlinx.coroutines.delay
import kotlinx.serialization.json.JsonPrimitive

private enum class Tab(val icon: Int) {
    About(R.drawable.avatar_eris), Home(R.drawable.home), Patcher(R.drawable.packs), Advanced(R.drawable.settings)
}

internal enum class Section { GAME, LIBRARIES, STORAGE, PACKS, DEBUG, CONFIG, UPDATES }

internal class SectionLinks(
    private val target: Section?,
    private val navigate: (Section?) -> Unit,
    val importPack: () -> Unit
) {
    fun open(section: Section) = navigate(section)
    fun reveal(section: Section): (() -> Unit)? = if (target == section) ({ navigate(null) }) else null
}

@Composable
fun ErisApp(vm: ErisAppViewModel) {
    val context = LocalContext.current
    var tab by rememberSaveable { mutableStateOf(if (vm.firstTab == StartTab.ABOUT) Tab.About else Tab.Home) }
    var intro by rememberSaveable { mutableStateOf(vm.introAtLaunch) }
    val states = rememberSaveableStateHolder()
    var target by rememberSaveable { mutableStateOf<Section?>(null) }
    val local = rememberLauncherForActivityResult(OpenMultipleDocuments()) {
        if (it.isNotEmpty()) vm.install(it)
    }
    val links = SectionLinks(target, { section ->
        target = section
        tab = when (section) {
            Section.GAME, Section.LIBRARIES -> Tab.Patcher
            Section.STORAGE, Section.DEBUG -> Tab.Advanced
            Section.PACKS, Section.CONFIG, Section.UPDATES -> Tab.Home
            null -> tab
        }
    }) { local.launch(arrayOf("*/*")) }
    LaunchedEffect(vm.initialRefreshDone) {
        if (!vm.initialRefreshDone) delay(1100)
        intro = false
    }
    LaunchedEffect(tab, intro) {
        if (!intro && tab == Tab.About) vm.aboutSeen()
    }
    val job by PatchingService.state.collectAsStateWithLifecycle()
    val installConfirmation by SessionPackageInstaller.confirmation.collectAsStateWithLifecycle()
    val snack = remember { SnackbarHostState() }
    LifecycleResumeEffect(Unit) {
        vm.refresh()
        onPauseOrDispose { vm.showSuccess = false }
    }
    LaunchedEffect(job.stage) {
        if (!job.busy && job.stage != Stage.Idle) {
            vm.refresh()
            vm.showSuccess = PatchingService.consumeVerified(job)
        }
    }
    val enabled = !job.busy && !vm.busy
    val task by vm.taskProgress.collectAsStateWithLifecycle()
    val undo = vm.undo
    LaunchedEffect(undo, enabled) {
        if (undo != null && enabled) {
            val result = snack.showSnackbar(undo.notice ?: "Reset ${undo.title} to defaults.", actionLabel = "Undo",
                withDismissAction = true, duration = SnackbarDuration.Long)
            vm.finishUndo(undo, result == SnackbarResult.ActionPerformed)
        }
    }
    LaunchedEffect(vm.message, undo, vm.wizard) {
        if (!vm.wizard && undo == null) vm.message?.let { snack.showSnackbar(it); vm.message = null }
    }
    val landscape = LocalConfiguration.current.orientation == Configuration.ORIENTATION_LANDSCAPE
    Scaffold(topBar = {
        Column(Modifier.windowInsetsPadding(WindowInsets.safeDrawing.only(
            WindowInsetsSides.Top + WindowInsetsSides.Horizontal))) {
            if (!landscape) StatusHeader(vm, links)
            // Keep progress visible even when the initiating action is far down a scrolled tab.
            val progress = if (job.busy) job.progress else if (vm.busy) task else null
            progress?.let { DualProgressCard(it, Modifier.align(Alignment.CenterHorizontally)) }
            vm.mismatchedMode?.let { gameMode -> StorageWarning(vm, gameMode, enabled) }
        }
    }, floatingActionButton = { LaunchGameFab(vm) },
        snackbarHost = { SnackbarHost(snack) }, bottomBar = {
        NavigationBar {
            Tab.entries.forEach { item ->
                NavigationBarItem(selected = tab == item, onClick = { target = null; tab = item },
                    icon = {
                        val painter = painterResource(item.icon)
                        if (item == Tab.About) Image(painter, null, Modifier.size(26.dp).clip(CircleShape))
                        else Icon(painter, null, Modifier.size(24.dp))
                    },
                    label = { Text(item.name) })
            }
        }
    }) { insets ->
        Box(Modifier.padding(insets).consumeWindowInsets(insets).fillMaxSize().imePadding(),
            contentAlignment = Alignment.TopCenter) {
            states.SaveableStateProvider(tab.name) {
                val scroll = rememberScrollState()
                if (target == Section.CONFIG) LaunchedEffect(Unit) {
                    scroll.scrollTo(0)
                    target = null
                }
                Column(Modifier.widthIn(max = 640.dp).fillMaxWidth().verticalScroll(scroll)
                    .padding(start = 16.dp, end = 16.dp, top = 12.dp, bottom = 92.dp),
                    verticalArrangement = Arrangement.spacedBy(12.dp)) {
                    if (landscape) StatusHeader(vm, links)
                    installConfirmation?.let { prompt ->
                        Button(onClick = { vm.attempt { context.startActivity(Intent(prompt)) } }) {
                            Text("Continue Android installation")
                        }
                    }
                    if (!enabled && (!job.busy || job.progress == null) && (!vm.busy || task == null)) {
                        LinearProgressIndicator(Modifier.fillMaxWidth())
                        Text(if (vm.busy) vm.progress else job.log.lastOrNull().orEmpty())
                    }
                    when (tab) {
                        Tab.About -> AboutScreen(vm, links)
                        Tab.Home -> HomeScreen(vm, enabled, links, job)
                        Tab.Patcher -> PatcherScreen(vm, job, enabled, links) { tab = Tab.Advanced }
                        Tab.Advanced -> AdvancedScreen(vm, enabled, links)
                    }
                }
            }
        }
        if (!intro) when {
            vm.bulkOffer != null -> vm.bulkOffer?.let { BulkTextureDownloadDialog(vm, it) }
            vm.wizard -> PermissionWizardDialog(vm) { tab = Tab.Home }
            vm.importUri != null || vm.exportUri != null -> KeyFileDialog(vm, enabled)
            vm.conflict && enabled -> KeyConflictDialog(vm)
            vm.resume != null && enabled && !vm.resolving -> AlertDialog(
                onDismissRequest = vm::dismissResume, title = { Text("Eris updated") },
                text = { Text("Continue with Priconne JP and the English translation pack?") },
                confirmButton = { Button(onClick = {
                    tab = Tab.Home
                    vm.setup(vm.resume == true, null, false)
                }) { Text("Resume Install / Update All") } },
                dismissButton = { TextButton(onClick = vm::dismissResume) { Text("Later") } })
            else -> vm.preview?.let { TranslationUpdateDialog(vm, it, enabled) }
        }
    }
    if (intro) SplashOverlay { intro = false }
}

@Composable
private fun StorageWarning(vm: ErisAppViewModel, gameMode: StorageMode, enabled: Boolean) {
    Surface(color = MaterialTheme.colorScheme.errorContainer) {
        Row(Modifier.fillMaxWidth().padding(horizontal = 16.dp, vertical = 6.dp),
            verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            Column(Modifier.weight(1f)) {
                Text("Storage mismatch", style = MaterialTheme.typography.titleSmall)
                Text("Game uses ${gameMode.label}. Eris writes to ${vm.mode.label}.",
                    style = MaterialTheme.typography.bodySmall)
            }
            FilledTonalButton(enabled = enabled, onClick = {
                vm.setInternal(gameMode == StorageMode.INTERNAL_PROVIDER)
                vm.message = "Using ${gameMode.label}. Check access in Advanced and reinstall the pack if needed."
            }) { Text("Match game") }
        }
    }
}

@Composable
private fun StatusHeader(vm: ErisAppViewModel, links: SectionLinks) {
    val installed = vm.installed
    val pack = if (!vm.hasStorage) "Unknown" else installed?.version ?: "Not installed"
    val textures = when (installed?.texturesEnabled) {
        true -> "Enabled"
        false -> if ((vm.health.pack?.counts?.texturesIndex ?: 0) > 0) "Indexed" else "Core only"
        null -> "Unknown"
    }
    val signature = when (vm.health.signature) {
        TrackAMatch -> "Personal key"
        TrackBMatch -> "Pre-patched"
        StockCygamesJp -> "Stock JP"
        IncompatibleOther -> "Recovery needed"
        NotInstalled -> "No game"
        null -> "Checking key"
    }
    Surface(color = MaterialTheme.colorScheme.surfaceContainerLow) {
        Column(Modifier.fillMaxWidth().padding(horizontal = 16.dp, vertical = 8.dp),
            verticalArrangement = Arrangement.spacedBy(4.dp)) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                Text(stringResource(R.string.app_name), Modifier.weight(1f), style = MaterialTheme.typography.titleSmall)
                Text("  v${BuildConfig.VERSION_NAME} (${BuildConfig.VERSION_CODE})",
                    style = MaterialTheme.typography.labelSmall, color = MaterialTheme.colorScheme.primary)
            }
            Text("Assets / Pack  $pack   ·   Textures  $textures", style = MaterialTheme.typography.bodySmall,
                maxLines = 1, overflow = TextOverflow.Ellipsis)
            Row(Modifier.horizontalScroll(rememberScrollState()), horizontalArrangement = Arrangement.spacedBy(5.dp)) {
                vm.updateBadge?.let { badge ->
                    Surface(
                        onClick = { links.open(Section.UPDATES) },
                        shape = CircleShape,
                        color = MaterialTheme.colorScheme.tertiaryContainer,
                    ) {
                        Text("↑ $badge", Modifier.padding(horizontal = 8.dp, vertical = 3.dp),
                            style = MaterialTheme.typography.labelSmall,
                            color = MaterialTheme.colorScheme.onTertiaryContainer)
                    }
                }
                listOf(signature, if (vm.runtime) "liberis.so" else "Runtime needed",
                    if (vm.hasStorage) "${vm.mode.label} access" else "No access",
                    if (BuildConfig.INCLUDE_SENBEI) "Senbei · On-device" else "AGPL-free").forEach { status ->
                    Surface(shape = CircleShape, color = if (status == "Recovery needed")
                        MaterialTheme.colorScheme.errorContainer else MaterialTheme.colorScheme.primaryContainer) {
                        Text(status, Modifier.padding(horizontal = 8.dp, vertical = 3.dp),
                            style = MaterialTheme.typography.labelSmall)
                    }
                }
            }
        }
    }
}

@Composable
fun FilledTonalCard(title: String, color: androidx.compose.ui.graphics.Color, content: @Composable ColumnScope.() -> Unit) {
    Card(Modifier.fillMaxWidth(), colors = CardDefaults.cardColors(containerColor = color)) {
        Column(Modifier.padding(18.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
            Text(title, style = MaterialTheme.typography.titleMedium)
            content()
        }
    }
}

@Composable
fun Toggle(label: String, value: Boolean, enabled: Boolean, action: (Boolean) -> Unit) {
    Row(verticalAlignment = Alignment.CenterVertically) {
        Text(label, Modifier.weight(1f), color = LocalContentColor.current.copy(alpha = if (enabled) 1f else 0.65f))
        Switch(checked = value, onCheckedChange = action, enabled = enabled)
    }
}

@Composable
internal fun DependencyNote(
    reason: String,
    action: String,
    enabled: Boolean,
    danger: Boolean = false,
    onClick: () -> Unit
) {
    val colors = MaterialTheme.colorScheme
    Surface(shape = MaterialTheme.shapes.medium,
        color = if (danger) colors.errorContainer else colors.secondaryContainer) {
        Row(Modifier.fillMaxWidth().padding(start = 12.dp, end = 4.dp),
            verticalAlignment = Alignment.CenterVertically) {
            Text(reason, Modifier.weight(1f).padding(vertical = 8.dp), style = MaterialTheme.typography.bodySmall)
            TextButton(enabled = enabled, onClick = onClick, modifier = Modifier.widthIn(max = 144.dp)) {
                Text(action, color = LocalContentColor.current)
            }
        }
    }
}

@Composable
internal fun FontRisk(vm: ErisAppViewModel, enabled: Boolean) {
    if (vm.health.riskyFonts) {
        DependencyNote("Legacy fonts are allowed. Priconne may crash on startup.", "Disable risky mode",
            enabled, danger = true) { vm.edit("allow_legacy_font_bundles", JsonPrimitive(false)) }
    }
}

@Composable
internal fun CategoryReset(vm: ErisAppViewModel, enabled: Boolean, category: Store.Category) {
    val customized = vm.config?.let { Store.isCategoryCustomized(it, category.keys) } == true
    ResetFooter(customized, enabled && vm.hasStorage) { vm.resetCategory(category) }
}

@Composable
internal fun ResetFooter(customized: Boolean, enabled: Boolean, reset: () -> Unit) {
    Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
        Text(if (customized) "• Customized" else "", Modifier.weight(1f),
            style = MaterialTheme.typography.labelMedium, color = MaterialTheme.colorScheme.primary)
        TextButton(enabled = enabled && customized, onClick = reset) { Text("Reset defaults") }
    }
}

@Composable
fun StorageToggle(vm: ErisAppViewModel, enabled: Boolean) {
    val internal = vm.mode == StorageMode.INTERNAL_PROVIDER
    Toggle("Internal Storage Mode", internal, enabled, vm::setInternal)
    Text("Eris will use ${vm.mode.label} for packs and the next patch. Repatch and reinstall to change the game’s mode. Existing packs stay where they are.",
        style = MaterialTheme.typography.bodySmall)
    if (internal) Text("Grant the Eris folder in Advanced after installing. Uninstalling the game clears internal files.",
        style = MaterialTheme.typography.bodySmall)
}

@Composable
fun Console(text: String) {
    val scroll = rememberScrollState()
    LaunchedEffect(text, scroll.maxValue) { scroll.scrollTo(scroll.maxValue) }
    Surface(shape = MaterialTheme.shapes.small, color = MaterialTheme.colorScheme.surfaceContainerHighest) {
        SelectionContainer {
            Text(text, Modifier.fillMaxWidth().heightIn(max = 240.dp).verticalScroll(scroll).padding(12.dp),
                fontFamily = FontFamily.Monospace, style = MaterialTheme.typography.bodySmall)
        }
    }
}
