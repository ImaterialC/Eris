package dev.imaterial.cornelia.eris.installer

import android.content.ComponentName
import android.content.Context
import android.content.ServiceConnection
import android.content.pm.PackageManager
import android.os.IBinder
import android.os.ParcelFileDescriptor
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.withTimeoutOrNull
import rikka.shizuku.Shizuku
import java.io.File
import kotlin.concurrent.thread

object ShizukuInstaller {
    enum class Status { Offline, PermissionRequired, Ready }

    fun status() = runCatching {
        when {
            !Shizuku.pingBinder() -> Status.Offline
            Shizuku.checkSelfPermission() == PackageManager.PERMISSION_GRANTED -> Status.Ready
            else -> Status.PermissionRequired
        }
    }.getOrDefault(Status.Offline)

    fun request() = Shizuku.requestPermission(42)

    suspend fun install(context: Context, files: List<File>) {
        check(status() == Status.Ready) { "Grant Shizuku permission in Settings" }
        val args = Shizuku.UserServiceArgs(ComponentName(context, ShizukuCmdService::class.java))
            .processNameSuffix("installer").daemon(false).version(1)
        val ready = CompletableDeferred<IInstallerService>()
        val result = CompletableDeferred<String>()
        val connection = object : ServiceConnection {
            override fun onServiceConnected(name: ComponentName, binder: IBinder) {
                ready.complete(IInstallerService.Stub.asInterface(binder))
            }
            override fun onServiceDisconnected(name: ComponentName) {
                val error = IllegalStateException("Shizuku disconnected")
                ready.completeExceptionally(error)
                result.completeExceptionally(error)
            }
        }
        try {
            Shizuku.bindUserService(args, connection)
            val remote = withTimeoutOrNull(15000) { ready.await() } ?: error("Shizuku binding timed out")
            // Binder calls block. Keep unbind reachable on cancellation or timeout.
            thread(name = "eris-install") {
                val handles = mutableListOf<ParcelFileDescriptor>()
                try {
                    files.forEach { handles += ParcelFileDescriptor.open(it, ParcelFileDescriptor.MODE_READ_ONLY) }
                    result.complete(remote.installFromFds(handles.toTypedArray(),
                        Array(files.size) { "split$it.apk" }, LongArray(files.size) { files[it].length() }))
                } catch (e: Exception) {
                    result.completeExceptionally(e)
                } finally {
                    handles.forEach { runCatching { it.close() } }
                }
            }
            val message = withTimeoutOrNull(600000) { result.await() } ?: error("Shizuku install timed out")
            check(message == "Success") { message }
        } finally {
            runCatching { Shizuku.unbindUserService(args, connection, true) }
        }
    }
}
