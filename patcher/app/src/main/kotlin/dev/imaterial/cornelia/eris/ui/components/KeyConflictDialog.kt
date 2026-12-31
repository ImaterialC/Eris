package dev.imaterial.cornelia.eris.ui.components

import android.content.Intent
import android.net.Uri
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts.*
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.unit.dp
import dev.imaterial.cornelia.eris.ui.ErisAppViewModel
import androidx.compose.ui.Alignment
import dev.imaterial.cornelia.eris.data.StorageMode
import dev.imaterial.cornelia.eris.installer.GAME
import dev.imaterial.cornelia.eris.installer.SignaturePreflightCheck

@Composable
internal fun KeyConflictDialog(vm: ErisAppViewModel) {
    val context = LocalContext.current
    val stock = vm.signature == SignaturePreflightCheck.StockCygamesJp
    var linked by remember { mutableStateOf(false) }
    val key = rememberLauncherForActivityResult(OpenDocument()) {
        if (it != null) { vm.conflict = false; vm.importUri = it }
    }
    val folder = rememberLauncherForActivityResult(OpenDocumentTree()) { tree ->
        if (tree != null) {
            vm.setInternal(true)
            vm.grant(tree)
        }
    }
    AlertDialog(onDismissRequest = { vm.conflict = false },
        title = { Text(if (stock) "Switch to translated Priconne JP" else "Recover your Priconne JP signing key") },
        text = {
            if (vm.resolving) {
                Text("Checking for a saved signing key…")
                return@AlertDialog
            }
            Column(Modifier.verticalScroll(rememberScrollState()), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                Text("Android requires every update to have the same digital signature as the installed game.")
                if (stock) Text("The original game uses the publisher’s key. Eris needs a fresh installation to add translations.")
                else {
                    Text("Reinstalling Eris can remove its key, or another installer may have signed the game. Eris couldn’t find a matching backup in the folders it can read.")
                    if (vm.game?.mode == StorageMode.INTERNAL_PROVIDER && (!vm.hasStorage || vm.mode != vm.game?.mode)) {
                        OutlinedButton(onClick = { folder.launch(vm.storage.initialUri) }) { Text("Check Priconne JP’s Eris folder") }
                    } else if (!vm.filePermission) {
                        OutlinedButton(onClick = { vm.wizard = true }) { Text("Allow file access and retry") }
                    }
                    Button(onClick = { key.launch(arrayOf("*/*")) }) { Text("Import key (.p12 / .jks)") }
                    Text("Without the key, reinstall Priconne JP with Install / Update All.")
                }
                Text("Uninstalling deletes local game data. First verify that you can recover your account with Cygames ID or your Data Link password.",
                    color = MaterialTheme.colorScheme.error)
                OutlinedButton(onClick = { vm.attempt {
                    context.startActivity(checkNotNull(context.packageManager.getLaunchIntentForPackage(GAME)))
                } }) { Text("Open Priconne JP") }
                Row(verticalAlignment = Alignment.CenterVertically) {
                    Checkbox(linked, { linked = it })
                    Text("I verified account recovery")
                }
                OutlinedButton(enabled = linked, onClick = { vm.attempt {
                    context.startActivity(Intent(Intent.ACTION_DELETE, Uri.parse("package:$GAME")))
                    vm.conflict = false
                } }) { Text("Uninstall old Priconne JP") }
            }
        }, confirmButton = { TextButton(onClick = { vm.conflict = false }) { Text("Close") } })
}
