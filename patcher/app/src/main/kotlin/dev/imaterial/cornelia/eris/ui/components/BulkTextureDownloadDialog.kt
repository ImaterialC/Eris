package dev.imaterial.cornelia.eris.ui.components

import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.*
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import dev.imaterial.cornelia.eris.core.pack.TextureSync
import dev.imaterial.cornelia.eris.core.pack.TextureSync.Choice
import dev.imaterial.cornelia.eris.ui.ErisAppViewModel

@Composable
internal fun BulkTextureDownloadDialog(vm: ErisAppViewModel, offer: TextureSync.BulkOffer) {
    fun mb(bytes: Long) = "${(bytes + 999_999) / 1_000_000} MB"
    val preferBundle = vm.useReleaseBundleForBulkTextures && offer.canDownload
    val cancel = { vm.chooseTextureDownload(Choice.CANCEL) }
    AlertDialog(
        onDismissRequest = cancel,
        title = { Text("Download offline textures") },
        text = {
            Column(Modifier.verticalScroll(rememberScrollState()), verticalArrangement = Arrangement.spacedBy(10.dp)) {
                Text("${offer.missingCount} missing textures (~${mb(offer.missingBytes)})")
                if (offer.filename == null) {
                    Text("Release bundle unavailable for this repository.")
                } else {
                    Text("${offer.filename} (~${mb(offer.archiveBytes)})")
                    val space = "Requires ${mb(offer.requiredBytes)} free. ${offer.availableBytes / 1_000_000} MB available."
                    if (offer.canDownload) Text(space)
                    else Text("$space Use parallel per-file download instead.", color = MaterialTheme.colorScheme.error)
                }
                Row(verticalAlignment = Alignment.CenterVertically) {
                    Checkbox(vm.useReleaseBundleForBulkTextures, vm::preferReleaseBundle)
                    Text("Prefer the release bundle for more than 1,000 files")
                }
                Text("The bundle downloads one ZIP, then fetches any remaining files. Per-file downloads use less temporary space and can resume.")
                val methods = if (preferBundle) listOf(Choice.BUNDLE, Choice.PARALLEL)
                    else listOf(Choice.PARALLEL, Choice.BUNDLE)
                methods.forEachIndexed { index, method ->
                    val onClick = { vm.chooseTextureDownload(method) }
                    val label = if (method == Choice.BUNDLE) "Download Release Bundle + Delta" else "Download Per-File (Parallel)"
                    if (index == 0) Button(onClick, Modifier.fillMaxWidth()) { Text(label) }
                    else OutlinedButton(onClick, Modifier.fillMaxWidth(), enabled = method != Choice.BUNDLE || offer.canDownload) {
                        Text(label)
                    }
                }
            }
        },
        confirmButton = { TextButton(onClick = cancel) { Text("Cancel") } },
    )
}
