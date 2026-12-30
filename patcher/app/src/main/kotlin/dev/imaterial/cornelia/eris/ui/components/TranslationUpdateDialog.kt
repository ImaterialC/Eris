package dev.imaterial.cornelia.eris.ui.components

import android.text.format.Formatter
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.unit.dp
import dev.imaterial.cornelia.eris.BuildConfig
import dev.imaterial.cornelia.eris.core.pack.PackManifest
import dev.imaterial.cornelia.eris.core.pack.PackManifestParser
import dev.imaterial.cornelia.eris.data.AppPreferences
import dev.imaterial.cornelia.eris.ui.ErisAppViewModel
import dev.imaterial.cornelia.eris.ui.RuntimeUpdateStatus
import dev.imaterial.cornelia.eris.ui.Toggle

@Composable
fun TranslationUpdateDialog(vm: ErisAppViewModel, pack: PackManifest, enabled: Boolean) {
    val context = LocalContext.current
    val current = BuildConfig.ERIS_RUNTIME_VERSION
    val compatible = PackManifestParser.isRuntimeVersionCompatible(current, pack.minRuntimeVersion)
    val tiers = requireNotNull(pack.tiers)
    val textures = tiers.textures
    var include by remember(pack) { mutableStateOf(textures != null && vm.textures) }
    var credits by remember(pack) { mutableStateOf(false) }
    val storiesCount = pack.capabilities?.androidStoryBundles
    val hasStories = (vm.health.pack?.androidStoryBundles ?: 0) > 0
    val expectFull = vm.textures && vm.selected == AppPreferences.DEFAULT_REPO
    fun close() { vm.preview = null }
    AlertDialog(onDismissRequest = ::close, title = { Text("Translation update") }, text = {
        Column(Modifier.verticalScroll(rememberScrollState()), verticalArrangement = Arrangement.spacedBy(10.dp)) {
            Text(pack.name, style = MaterialTheme.typography.titleMedium)
            vm.mismatchedMode?.let {
                Text("This pack will go to ${vm.mode.label}. Priconne JP uses ${it.label}. Cancel and match the game, or repatch to use this folder.",
                    color = MaterialTheme.colorScheme.error)
            }
            val from = vm.installed?.let { "${it.packId} ${it.version}" } ?: if (vm.hasStorage) "Not installed" else "Unknown"
            Text("$from → ${pack.id} ${pack.version}", color = MaterialTheme.colorScheme.primary)
            Text("${pack.languageName ?: pack.language} · ${pack.author}")
            storiesCount?.let { count ->
                val storySummary = if (count > 0) "Full Stories (${"%,d".format(count)} Android bundles)"
                else "Lean Stories (JSON only)"
                Text(storySummary, style = MaterialTheme.typography.labelMedium, color = MaterialTheme.colorScheme.primary)
            }
            if ((hasStories || expectFull) && pack.capabilities?.fullStories != true) {
                Text(if (hasStories) "This update may remove your installed Story bundles."
                    else "This release does not confirm that it includes Full Stories.",
                    color = MaterialTheme.colorScheme.error)
            }
            Text("Requires runtime ${pack.minRuntimeVersion} · Bundled $current")
            if (!compatible) Text("Update Eris before installing this pack.", color = MaterialTheme.colorScheme.error)
            if (vm.localRuntimeStatus is RuntimeUpdateStatus.RepatchWithBundled) {
                Text(
                    "Note: Priconne JP still has an older liberis.so installed. Repatch Priconne JP in Updates to match Eris’s bundled runtime.",
                    style = MaterialTheme.typography.bodySmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
            }
            if (!vm.hasStorage) Text("Grant storage access in Advanced first.")
            HorizontalDivider()
            Text("Core · ${Formatter.formatFileSize(context, tiers.core.sizeBytes)}")
            if (textures != null) {
                Toggle("Include textures · ${Formatter.formatFileSize(context, textures.sizeBytes)}",
                    include, enabled) { include = it }
            } else if (pack.capabilities?.scopedTextures == true || pack.counts.texturesIndex > 0) {
                Text("Textures are indexed. Sync them from Home or fetch them in game.")
            } else Text("This release does not include textures.",
                color = if (expectFull) MaterialTheme.colorScheme.error else LocalContentColor.current)
            if (!include && vm.installed?.texturesEnabled == true) Text("This will remove previously managed textures.")
            if (pack.credits.isNotEmpty()) {
                TextButton(onClick = { credits = !credits }) { Text(if (credits) "Hide credits" else "Credits") }
                if (credits) Text(pack.credits.joinToString("\n"))
            }
        }
    }, confirmButton = {
        GradientPillButton(if (vm.installed == null) "Install pack" else "Update pack", enabled = enabled && compatible && vm.hasStorage) {
            if (textures != null) vm.toggleTextures(include)
            close()
            vm.install(reviewed = pack)
        }
    }, dismissButton = { TextButton(onClick = ::close) { Text("Cancel") } })
}
