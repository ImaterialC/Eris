package dev.imaterial.cornelia.eris.ui.screens

import android.content.Intent
import android.graphics.Bitmap
import android.net.Uri
import androidx.compose.foundation.Image
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import dev.imaterial.cornelia.eris.BuildConfig
import dev.imaterial.cornelia.eris.R
import dev.imaterial.cornelia.eris.data.Contributor
import dev.imaterial.cornelia.eris.ui.*
import dev.imaterial.cornelia.eris.ui.components.*
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

private const val TRANSLATIONS = "https://github.com/ImaterialC/PriconneRe-TL"
private const val GRAPH = "$TRANSLATIONS/graphs/contributors"
private val downloads = Dispatchers.IO.limitedParallelism(4)

@Composable
internal fun AboutScreen(vm: ErisAppViewModel, links: SectionLinks) {
    val context = LocalContext.current
    var sponsor by rememberSaveable { mutableStateOf(false) }
    fun open(url: String) = vm.attempt {
        context.startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(url)))
    }
    Surface(shape = MaterialTheme.shapes.extraLarge, color = MaterialTheme.colorScheme.primaryContainer) {
        Row(Modifier.fillMaxWidth().padding(18.dp), verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(14.dp)) {
            Image(painterResource(R.drawable.avatar_eris), null, Modifier.size(72.dp).clip(CircleShape))
            Column(verticalArrangement = Arrangement.spacedBy(4.dp)) {
                Text(stringResource(R.string.app_name), style = MaterialTheme.typography.titleMedium)
                Text("Princess Connect! Re:Dive JP localization patcher & runtime",
                    style = MaterialTheme.typography.bodySmall)
            }
        }
    }
    FilledTonalCard("Before you patch", MaterialTheme.colorScheme.errorContainer) {
        Text("Eris is an unofficial fan tool. Modifying the game client may violate the terms of service. Proceed at your own risk.")
        Text("Link your Cygames ID and verify account recovery before replacing a Play Store install.",
            style = MaterialTheme.typography.titleSmall)
    }
    Row(horizontalArrangement = Arrangement.spacedBy(12.dp)) {
        GradientPillButton("GitHub", Modifier.weight(1f)) { open("https://github.com/ImaterialC/Eris") }
        GradientPillButton("Sponsor", Modifier.weight(1f)) { sponsor = true }
    }
    CollapsibleGradientCard("About this tool") {
        Text("Patch Priconne JP on ARM64 Android without root and install Schema v1 translation packs.")
        val shortCommit = BuildConfig.GIT_SHA.take(7)
        val runtimeHash = vm.bundledRuntimeSha?.take(8)
        Text(
            buildString {
                append("Eris v${BuildConfig.VERSION_NAME} (${BuildConfig.VERSION_CODE}) · ${BuildConfig.APP_CHANNEL}")
                if (shortCommit != "local") append(" · $shortCommit")
            },
            style = MaterialTheme.typography.bodySmall,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
        )
        Text(
            buildString {
                append("Eris runtime ${BuildConfig.ERIS_RUNTIME_VERSION}")
                if (runtimeHash != null) append(" ($runtimeHash)")
            },
            color = MaterialTheme.colorScheme.primary,
        )
        OutlinedButton(
            onClick = {
                links.open(Section.UPDATES)
                vm.checkAllUpdates(automatic = false)
            },
            modifier = Modifier.fillMaxWidth(),
        ) { Text("Check all updates") }
        if (BuildConfig.INCLUDE_SENBEI) {
            Text("This build includes Senbei for on-device unpacking under AGPL-3.0-only.")
            TextButton(onClick = { open("https://www.gnu.org/licenses/agpl-3.0.html") }) { Text("Read AGPL-3.0") }
        } else Text("This build excludes Senbei and requires pre-unpacked game libraries.")
    }
    CollapsibleGradientCard("Project contribution") {
        listOf("ImaterialC / Cornelia" to "https://github.com/ImaterialC",
            "PriconneRe-TL repository" to TRANSLATIONS,
            "All translators & contributors" to GRAPH).forEach { (label, url) ->
            FilledTonalButton(onClick = { open(url) }, modifier = Modifier.fillMaxWidth()) { Text(label) }
        }
    }
    CollapsibleGradientCard("PriconneRe-TL contributors") {
        if (vm.contributorsOffline) Text(if (vm.contributors.isEmpty()) "Contributor list unavailable."
            else "Showing the last saved list.")
        vm.contributors.chunked(2).forEach { pair ->
            Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                pair.forEach { person ->
                    key(person.login) {
                        ContributorChip(vm, person, Modifier.weight(1f)) { open(person.profile) }
                    }
                }
                if (pair.size == 1) Spacer(Modifier.weight(1f))
            }
        }
        TextButton(onClick = { open(GRAPH) }) { Text("View all on GitHub") }
    }
    if (sponsor) SponsorDialog({ sponsor = false }, ::open)
}

@Composable
private fun ContributorChip(vm: ErisAppViewModel, person: Contributor, modifier: Modifier, open: () -> Unit) {
    val avatar by produceState<Bitmap?>(null, person) {
        value = withContext(downloads) { runCatching { vm.contributorsClient.thumbnail(person) }.getOrNull() }
    }
    Surface(onClick = open, modifier = modifier, shape = CircleShape,
        color = MaterialTheme.colorScheme.surfaceContainerHigh) {
        Row(Modifier.padding(8.dp), verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            val image = avatar
            if (image != null) Image(image.asImageBitmap(), null, Modifier.size(32.dp).clip(CircleShape))
            else Box(Modifier.size(32.dp), contentAlignment = Alignment.Center) {
                Text(person.login.take(1).uppercase(), color = MaterialTheme.colorScheme.primary)
            }
            Text(person.login, maxLines = 1, overflow = TextOverflow.Ellipsis, style = MaterialTheme.typography.labelMedium)
        }
    }
}

@Composable
private fun SponsorDialog(close: () -> Unit, open: (String) -> Unit) {
    AlertDialog(onDismissRequest = close, title = { Text("Support Eris") }, text = {
        Column(Modifier.verticalScroll(rememberScrollState()), verticalArrangement = Arrangement.spacedBy(10.dp)) {
            listOf("Ko-fi" to "https://ko-fi.com/imaterial",
                "Patreon" to "https://www.patreon.com/imaterial",
                "PayPal" to "https://paypal.me/CorneliaCrimson").forEach { (name, url) ->
                GradientPillButton(name, Modifier.fillMaxWidth()) { open(url) }
            }
        }
    }, confirmButton = { TextButton(onClick = close) { Text("Close") } })
}
