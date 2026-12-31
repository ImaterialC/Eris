package dev.imaterial.cornelia.eris.installer

import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.pm.PackageInstaller
import dev.imaterial.cornelia.eris.data.AppPreferences
import androidx.core.content.IntentCompat

class PackageInstallerStatusReceiver : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) {
        val id = intent.getIntExtra("eris.session", -1)
        if (intent.getIntExtra(PackageInstaller.EXTRA_SESSION_ID, id) != id) return
        val status = intent.getIntExtra(PackageInstaller.EXTRA_STATUS, PackageInstaller.STATUS_FAILURE)
        if (id >= 0 && status != PackageInstaller.STATUS_PENDING_USER_ACTION && status != PackageInstaller.STATUS_SUCCESS)
            AppPreferences(context).clearUpdate(id)
        val result = SessionPackageInstaller.pending[id] ?: return
        when (status) {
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
