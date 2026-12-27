package dev.imaterial.cornelia.eris.installer

import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.pm.PackageInstaller
import androidx.core.content.IntentCompat

class PackageInstallerStatusReceiver : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) {
        val id = intent.getIntExtra("eris.session", -1)
        if (intent.getIntExtra(PackageInstaller.EXTRA_SESSION_ID, id) != id) return
        val result = SessionPackageInstaller.pending[id] ?: return
        when (val status = intent.getIntExtra(PackageInstaller.EXTRA_STATUS, PackageInstaller.STATUS_FAILURE)) {
            PackageInstaller.STATUS_PENDING_USER_ACTION -> try {
                val prompt = requireNotNull(IntentCompat.getParcelableExtra(intent, Intent.EXTRA_INTENT, Intent::class.java))
                // Some ROMs silently suppress background activity launches. Also offer a foreground retry.
                SessionPackageInstaller.userAction.value = prompt
                context.startActivity(Intent(prompt).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
            } catch (e: Exception) {
                result.completeExceptionally(e)
            }
            PackageInstaller.STATUS_SUCCESS -> result.complete(Unit)
            else -> {
                val message = intent.getStringExtra(PackageInstaller.EXTRA_STATUS_MESSAGE)
                result.completeExceptionally(IllegalStateException("Install $id failed ($status) $message"))
            }
        }
    }
}
