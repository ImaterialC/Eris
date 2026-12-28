package dev.imaterial.cornelia.eris.ui

import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.runtime.saveable.rememberSaveableStateHolder
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.style.TextOverflow
import dev.imaterial.cornelia.eris.BuildConfig
import dev.imaterial.cornelia.eris.data.StartTab
import dev.imaterial.cornelia.eris.installer.SignaturePreflightCheck.*
import dev.imaterial.cornelia.eris.ui.components.*
import kotlinx.coroutines.delay
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.text.selection.SelectionContainer
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.LifecycleResumeEffect
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import dev.imaterial.cornelia.eris.R
import dev.imaterial.cornelia.eris.data.StorageMode
import dev.imaterial.cornelia.eris.service.PatchingService
import dev.imaterial.cornelia.eris.service.Stage
import dev.imaterial.cornelia.eris.ui.screens.*

private enum class Tab(val icon: Int) {
    About(R.drawable.star), Home(R.drawable.home), Patcher(R.drawable.packs), Advanced(R.drawable.settings)
}

@Composable
fun ErisApp(vm: ErisAppViewModel) {
    var tab by rememberSaveable { mutableStateOf(if (vm.firstTab == StartTab.ABOUT) Tab.About else Tab.Home) }
    var intro by rememberSaveable { mutableStateOf(vm.introAtLaunch) }
    val states = rememberSaveableStateHolder()
    LaunchedEffect(vm.initialRefreshDone) {
        if (!vm.initialRefreshDone) delay(1100)
        intro = false
    }
    LaunchedEffect(tab, intro) {
        if (!intro && tab == Tab.About) vm.aboutSeen()
    }
    val job by PatchingService.state.collectAsStateWithLifecycle()
    val snack = remember { SnackbarHostState() }
    LifecycleResumeEffect(Unit) {
        vm.refresh()
        onPauseOrDispose {}
    }
    LaunchedEffect(job.stage) { if (job.stage == Stage.Finished) vm.refresh() }
    LaunchedEffect(vm.message) {
        vm.message?.let { snack.showSnackbar(it); vm.message = null }
    }
    Scaffold(topBar = { StatusHeader(vm) }, floatingActionButton = { LaunchGameFab(vm) },
        snackbarHost = { SnackbarHost(snack) }, bottomBar = {
        NavigationBar {
            Tab.entries.forEach { item ->
                NavigationBarItem(selected = tab == item, onClick = { tab = item },
                    icon = { Icon(painterResource(item.icon), null, Modifier.size(24.dp)) },
                    label = { Text(item.name) })
            }
        }
    }) { insets ->
        val enabled = !job.busy && !vm.busy
        Box(Modifier.padding(insets).consumeWindowInsets(insets).fillMaxSize().imePadding(),
            contentAlignment = Alignment.TopCenter) {
            states.SaveableStateProvider(tab.name) {
                Column(Modifier.widthIn(max = 640.dp).fillMaxWidth().verticalScroll(rememberScrollState())
                    .padding(start = 16.dp, end = 16.dp, top = 12.dp, bottom = 92.dp),
                    verticalArrangement = Arrangement.spacedBy(12.dp)) {
                    if (!enabled) {
                        LinearProgressIndicator(Modifier.fillMaxWidth())
                        Text(if (vm.busy) vm.progress else job.log.lastOrNull().orEmpty())
                    }
                    when (tab) {
                        Tab.About -> AboutScreen(vm)
                        Tab.Home -> HomeScreen(vm, enabled) { tab = Tab.Advanced }
                        Tab.Patcher -> PatcherScreen(vm, job, enabled) { tab = Tab.Advanced }
                        Tab.Advanced -> AdvancedScreen(vm, enabled)
                    }
                }
            }
        }
        if (!intro) vm.preview?.let { TranslationUpdateDialog(vm, it, enabled) }
    }
    if (intro) SplashOverlay { intro = false }
}

@Composable
private fun StatusHeader(vm: ErisAppViewModel) {
    val installed = vm.installed
    val pack = if (!vm.hasStorage) "Unknown" else installed?.version ?: "Not installed"
    val textures = when (installed?.texturesEnabled) {
        true -> "Enabled"
        false -> "Core only"
        null -> "Unknown"
    }
    val signature = when (vm.signature) {
        CompatibleErisSignature -> "Key matches"
        IncompatibleSignature -> "Key conflict"
        NotInstalled -> "No game"
        null -> "Checking key"
    }
    Surface(color = MaterialTheme.colorScheme.surfaceContainerLow) {
        Column(Modifier.fillMaxWidth().windowInsetsPadding(WindowInsets.safeDrawing.only(
            WindowInsetsSides.Top + WindowInsetsSides.Horizontal)).padding(horizontal = 16.dp, vertical = 8.dp),
            verticalArrangement = Arrangement.spacedBy(4.dp)) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                Text(stringResource(R.string.app_name), Modifier.weight(1f), style = MaterialTheme.typography.titleSmall)
                Text("  v${BuildConfig.VERSION_NAME} (${BuildConfig.VERSION_CODE})",
                    style = MaterialTheme.typography.labelSmall, color = MaterialTheme.colorScheme.primary)
            }
            Text("Assets / Pack  $pack   ·   Textures  $textures", style = MaterialTheme.typography.bodySmall,
                maxLines = 1, overflow = TextOverflow.Ellipsis)
            Row(Modifier.horizontalScroll(rememberScrollState()), horizontalArrangement = Arrangement.spacedBy(5.dp)) {
                listOf(signature, if (vm.runtime) "liberis.so" else "Runtime needed",
                    if (vm.hasStorage) "Storage OK" else "No access",
                    if (BuildConfig.INCLUDE_SENBEI) "Senbei · On-device" else "AGPL-free").forEach { status ->
                    Surface(shape = CircleShape, color = if (status == "Key conflict")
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
        Text(label, Modifier.weight(1f))
        Switch(checked = value, onCheckedChange = action, enabled = enabled)
    }
}

@Composable
fun StorageToggle(vm: ErisAppViewModel, enabled: Boolean) {
    val internal = vm.mode == StorageMode.INTERNAL_PROVIDER
    Toggle("Internal Storage Mode", internal, enabled, vm::setInternal)
    Text(if (internal) "Patch and install with this option on, then grant the Eris folder in Advanced. Uninstalling clears internal files."
        else "Use Android/media. Changing modes requires repatching and a separate pack install.",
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
