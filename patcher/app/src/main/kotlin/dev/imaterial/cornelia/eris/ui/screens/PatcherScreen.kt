package dev.imaterial.cornelia.eris.ui.screens

import android.content.Intent
import android.net.Uri
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts.*
import androidx.compose.foundation.layout.*
import androidx.compose.material3.*
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import dev.imaterial.cornelia.eris.data.Delivery
import dev.imaterial.cornelia.eris.installer.*
import dev.imaterial.cornelia.eris.service.*
import dev.imaterial.cornelia.eris.ui.*
import dev.imaterial.cornelia.eris.ui.components.*

@Composable
internal fun PatcherScreen(vm: ErisAppViewModel, job: PatchJobState, enabled: Boolean, links: SectionLinks, settings: () -> Unit) {
    val context = LocalContext.current
    val inputs = rememberLauncherForActivityResult(OpenMultipleDocuments(), vm::inspect)
    val library = rememberLauncherForActivityResult(OpenDocument()) { uri ->
        if (uri != null && vm.libraryPicker.isNotEmpty()) vm.libraries[vm.libraryPicker] = uri
    }
    val save = rememberLauncherForActivityResult(CreateDocument(
        if (job.single) "application/vnd.android.package-archive" else "application/zip"
    )) { it?.let(vm::patch) }

    val confirmation by SessionPackageInstaller.confirmation.collectAsStateWithLifecycle()
    confirmation?.let { prompt ->
        Button(onClick = { vm.attempt { context.startActivity(Intent(prompt)) } }) {
            Text("Continue Android installation")
        }
    }
    CollapsibleGradientCard("Game files", reveal = links.reveal(Section.GAME)) {
        Text("Choose a merged APK, all APK splits together, or one XAPK. Use files from a trusted source.")
        OutlinedButton(onClick = { inputs.launch(arrayOf("*/*")) }, enabled = enabled) { Text("Choose files") }
        job.splits.forEach { apk ->
            Text("${apk.splitName ?: "Base"} · ${apk.versionName ?: apk.versionCode} · ${apk.kind}")
        }
    }
    val overrides = listOf("libil2cpp.so", "libnative.so")
    CollapsibleGradientCard("ARM64 libraries") {
        Text(if (vm.senbei) "Senbei unpacks on device. Pick files below to override it."
            else "Supply both pre-unpacked game libraries.")
        Text(if (vm.runtime) "Bundled runtime available" else "Choose a custom liberis.so")
        (overrides + "liberis.so").forEach { name ->
            OutlinedButton(onClick = {
                vm.libraryPicker = name
                library.launch(arrayOf("*/*"))
            }, enabled = enabled) { Text(if (name in vm.libraries) "Replace $name" else "Choose $name") }
            vm.libraries[name]?.let {
                Text(it.lastPathSegment.orEmpty(), style = MaterialTheme.typography.bodySmall)
                TextButton(onClick = { vm.libraries.remove(name) }, enabled = enabled) { Text("Clear override") }
            }
        }
    }
    val conflict = vm.signature == SignaturePreflightCheck.IncompatibleSignature
    if (conflict) {
        FilledTonalCard("Different signing key", MaterialTheme.colorScheme.errorContainer) {
            Text("Link your Cygames ID and verify account recovery first. Uninstalling deletes local game data. You can still export or import a matching signing key.")
            OutlinedButton(enabled = enabled, onClick = {
                vm.attempt { context.startActivity(Intent(Intent.ACTION_DELETE, Uri.parse("package:$GAME"))) }
            }) { Text("Open uninstall prompt") }
        }
    }
    CollapsibleGradientCard("Patch options") {
        StorageToggle(vm, enabled)
        HorizontalDivider()
        Delivery.entries.forEach { item ->
            FilterChip(selected = vm.delivery == item, enabled = enabled,
                onClick = { vm.chooseDelivery(item) }, label = { Text(item.label) })
        }
        val installing = vm.delivery == Delivery.SESSION || vm.delivery == Delivery.SHIZUKU
        val permission = when (vm.delivery) {
            Delivery.SESSION -> vm.canInstall
            Delivery.SHIZUKU -> vm.shizuku == ShizukuInstaller.Status.Ready
            else -> true
        }
        if (!permission) TextButton(onClick = settings) { Text("Set up ${vm.delivery.label} in Advanced") }
        val ready = enabled && job.stage == Stage.Ready && permission &&
            (!installing || (!conflict && vm.signature != null)) &&
            (vm.runtime || "liberis.so" in vm.libraries) && (vm.senbei || overrides.all { it in vm.libraries })
        GradientPillButton("Patch · ${vm.delivery.label}", Modifier.fillMaxWidth(), ready) {
            if (vm.delivery == Delivery.SAVE) save.launch(PatchingService.exportName(job.single)) else vm.patch()
        }
    }
    if (job.log.isNotEmpty()) CollapsibleGradientCard("Patch log · ${job.stage}") {
        Console(job.log.joinToString("\n"))
        job.share?.let { file ->
            Button(onClick = { vm.attempt { context.startActivity(XapkExporter.share(context, file)) } }) {
                Text("Share ${file.name}")
            }
        }
    }
}
