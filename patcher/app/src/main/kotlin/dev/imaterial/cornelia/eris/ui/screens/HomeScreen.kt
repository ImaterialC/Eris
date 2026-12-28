package dev.imaterial.cornelia.eris.ui.screens

import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.unit.dp
import dev.imaterial.cornelia.eris.data.RuntimeConfigStore as Store
import dev.imaterial.cornelia.eris.ui.*
import dev.imaterial.cornelia.eris.ui.components.CollapsibleGradientCard
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlin.math.roundToInt

@Composable
fun HomeScreen(vm: ErisAppViewModel, enabled: Boolean, advanced: () -> Unit) {
    ConfigNotice(vm, enabled)
    val config = vm.config ?: Store.defaults
    val editable = enabled && vm.config != null && vm.hasStorage
    CollapsibleGradientCard("Basic settings") {
        if (!vm.hasStorage) TextButton(onClick = advanced) { Text("Set up storage in Advanced") }
        ConfigFlag(vm, editable, "UI translation", "enable_ui_translation")
        ConfigFlag(vm, editable, "MasterDB translation", "enable_master_translation")
        ConfigFlag(vm, editable, "Story translation", "enable_story_translation")
        ConfigFlag(vm, editable, "Texture replacement", "enable_texture_replacement")
        ConfigFlag(vm, editable, "Custom font", "enable_custom_font")
        ConfigFlag(vm, editable, "Text settings", "enable_text_settings")
    }
    PacksScreen(vm, enabled, advanced)
    CollapsibleGradientCard("Story & runtime modules", initiallyExpanded = false) {
        Text("Story timing requires a Phase 4A-2 runtime. Earlier versions ignore these settings.",
            style = MaterialTheme.typography.bodySmall)
        ConfigFlag(vm, editable, "Story Instant & Auto", "enabled")
        ConfigFlag(vm, editable, "Instant text reveal", "instant_text_reveal")
        TimingControls(vm, config, editable)
    }
    CollapsibleGradientCard("Graphics") {
        ConfigFlag(vm, editable, "Unlock FPS in menus and stories", "fps_unlock")
        Text("Target FPS · ${Store.fps(config)}")
        Choices(listOf(30, 60), Store.fps(config), editable) { vm.edit("target_fps", JsonPrimitive(it)) }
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
