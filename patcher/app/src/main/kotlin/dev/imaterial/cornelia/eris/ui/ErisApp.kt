package dev.imaterial.cornelia.eris.ui

import androidx.compose.foundation.layout.*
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
import androidx.lifecycle.viewmodel.compose.viewModel
import dev.imaterial.cornelia.eris.R
import dev.imaterial.cornelia.eris.data.StorageMode
import dev.imaterial.cornelia.eris.service.PatchingService
import dev.imaterial.cornelia.eris.service.Stage
import dev.imaterial.cornelia.eris.ui.screens.*

private enum class Tab(val icon: Int, val title: String) {
    Home(R.drawable.home, "Priconne JP"),
    Patcher(R.drawable.star, "Patcher studio"),
    Packs(R.drawable.packs, "Translation packs"),
    Settings(R.drawable.settings, "Settings")
}

@Composable
fun ErisApp(vm: ErisAppViewModel = viewModel()) {
    var tab by rememberSaveable { mutableStateOf(Tab.Home) }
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
    Scaffold(snackbarHost = { SnackbarHost(snack) }, bottomBar = {
        NavigationBar {
            Tab.entries.forEach { item ->
                NavigationBarItem(selected = tab == item, onClick = { tab = item },
                    icon = { Icon(painterResource(item.icon), null, Modifier.size(24.dp)) },
                    label = { Text(item.name) })
            }
        }
    }) { insets ->
        val scroll = Tab.entries.map { rememberScrollState() }
        val enabled = !job.busy && !vm.busy
        Box(Modifier.padding(insets).fillMaxSize(), contentAlignment = Alignment.TopCenter) {
            Column(Modifier.widthIn(max = 640.dp).fillMaxWidth().verticalScroll(scroll[tab.ordinal])
                .padding(20.dp), verticalArrangement = Arrangement.spacedBy(14.dp)) {
                Column {
                    Text("ERIS   /   ANDROID", style = MaterialTheme.typography.labelMedium,
                        color = MaterialTheme.colorScheme.primary)
                    Text(tab.title, style = MaterialTheme.typography.headlineLarge)
                }
                if (!enabled) {
                    LinearProgressIndicator(Modifier.fillMaxWidth())
                    Text(if (vm.busy) vm.progress else job.log.lastOrNull().orEmpty())
                }
                when (tab) {
                    Tab.Home -> HomeScreen(vm, enabled) { tab = Tab.Packs }
                    Tab.Patcher -> PatcherScreen(vm, job, enabled) { tab = Tab.Settings }
                    Tab.Packs -> PacksScreen(vm, enabled) { tab = Tab.Settings }
                    Tab.Settings -> SettingsScreen(vm, enabled)
                }
            }
        }
    }
}

@Composable
fun Panel(title: String, content: @Composable ColumnScope.() -> Unit) {
    FilledTonalCard(title, MaterialTheme.colorScheme.surfaceContainer, content)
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
    Text(if (internal) "Patch and install with this option on, then grant the Eris folder in Settings. Uninstalling clears internal files."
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
