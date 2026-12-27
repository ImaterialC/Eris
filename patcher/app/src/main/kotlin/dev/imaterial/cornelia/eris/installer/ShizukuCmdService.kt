package dev.imaterial.cornelia.eris.installer

import android.os.ParcelFileDescriptor
import java.io.InputStream
import java.util.concurrent.FutureTask
import java.util.concurrent.TimeUnit
import kotlin.concurrent.thread
import kotlin.system.exitProcess

/** Runs in the dedicated Shizuku process. Only fixed package commands cross this boundary. */
class ShizukuCmdService : IInstallerService.Stub() {
    @Volatile private var active: Process? = null

    override fun destroy() {
        active?.destroy()
        exitProcess(0)
    }

    private fun command(vararg args: String, input: InputStream? = null, size: Long = 0): String {
        val process = ProcessBuilder("/system/bin/cmd", "package", *args).redirectErrorStream(true).start()
        active = process
        val result = FutureTask {
            val text = process.inputStream.bufferedReader().use { it.readText() }
            check(process.waitFor() == 0 && text.trimStart().startsWith("Success")) {
                "${args.first()} failed: $text"
            }
            text
        }
        val writer = FutureTask<Unit> {
            process.outputStream.use { out ->
                if (input != null) check(input.copyTo(out, 64 * 1024) == size) { "Short APK stream" }
            }
        }
        return try {
            thread { result.run() }
            thread { writer.run() }
            val text = result.get(180, TimeUnit.SECONDS)
            writer.get(5, TimeUnit.SECONDS)
            text
        } finally {
            process.destroy()
            active = null
        }
    }

    @Synchronized
    override fun installFromFds(
        fds: Array<ParcelFileDescriptor>, splitNames: Array<String>, splitSizes: LongArray,
    ): String {
        var session: String? = null
        return try {
            require(fds.size in 1..64 && splitNames.size == fds.size && splitSizes.size == fds.size)
            val created = command("install-create", "-r", "-i", "com.android.shell")
            val id = Regex("""\[(\d+)]""").find(created)?.groupValues?.get(1) ?: error(created)
            session = id
            fds.forEachIndexed { i, fd ->
                val name = splitNames[i]
                val size = splitSizes[i]
                require(name == "split$i.apk" && size > 0 && fd.statSize == size)
                ParcelFileDescriptor.AutoCloseInputStream(fd).use {
                    command("install-write", "-S", size.toString(), id, name, "-", input = it, size = size)
                }
            }
            command("install-commit", id)
            session = null
            "Success"
        } catch (e: Exception) {
            "Install failed: ${e.cause ?: e}"
        } finally {
            session?.let { runCatching { command("install-abandon", it) } }
            fds.forEach { runCatching { it.close() } }
        }
    }
}
