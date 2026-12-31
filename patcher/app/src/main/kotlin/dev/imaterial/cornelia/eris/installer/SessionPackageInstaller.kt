package dev.imaterial.cornelia.eris.installer

import android.app.PendingIntent
import android.content.Context
import android.content.Intent
import android.content.pm.PackageInstaller
import android.os.Build
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.withTimeoutOrNull
import java.io.File
import java.util.concurrent.ConcurrentHashMap

object SessionPackageInstaller {
    internal val userAction = MutableStateFlow<Intent?>(null)
    val confirmation = userAction.asStateFlow()
    internal val pending = ConcurrentHashMap<Int, CompletableDeferred<Unit>>()

    suspend fun install(context: Context, files: List<File>, targetPackage: String = GAME,
                        beforeCommit: (Int) -> Unit = {}) {
        val installer = context.packageManager.packageInstaller
        val params = PackageInstaller.SessionParams(PackageInstaller.SessionParams.MODE_FULL_INSTALL).apply {
            setAppPackageName(targetPackage)
            setSize(files.sumOf { it.length() })
            if (Build.VERSION.SDK_INT >= 31 && targetPackage == context.packageName) {
                setRequireUserAction(PackageInstaller.SessionParams.USER_ACTION_NOT_REQUIRED)
            }
        }
        val id = installer.createSession(params)
        val done = CompletableDeferred<Unit>()
        pending[id] = done
        try {
            installer.openSession(id).use { session ->
                files.forEachIndexed { i, file ->
                    currentCoroutineContext().ensureActive()
                    session.openWrite("split$i.apk", 0, file.length()).use { output ->
                        file.inputStream().use { check(it.copyTo(output, 256 * 1024) == file.length()) }
                        session.fsync(output)
                    }
                }
                currentCoroutineContext().ensureActive()
                val callback = Intent(context, PackageInstallerStatusReceiver::class.java)
                    .putExtra("eris.session", id)
                val flags = PendingIntent.FLAG_UPDATE_CURRENT or
                    (if (Build.VERSION.SDK_INT >= 31) PendingIntent.FLAG_MUTABLE else 0)
                beforeCommit(id)
                session.commit(PendingIntent.getBroadcast(context, id, callback, flags).intentSender)
            }
            withTimeoutOrNull(600000) { done.await() } ?: error("Android installation timed out")
        } catch (e: Throwable) {
            runCatching { installer.abandonSession(id) }
            throw e
        } finally {
            userAction.value = null
            pending.remove(id)
        }
    }
}
