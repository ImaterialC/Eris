package dev.imaterial.cornelia.eris.core.unpack

import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable
import kotlinx.serialization.json.Json
import java.io.File

/**
 * Clean abstraction isolating Senbei (AGPL-3.0-only) from pure-JVM patcher-core.
 * Implementations: ProcessSenbeiUnpacker (Path 1 CLI), SenbeiJniUnpacker (Path 2 Android),
 * or PreUnpackedOverrideUnpacker (AGPL-free / emergency override mode).
 */
interface LibraryUnpacker {
    val isAvailable: Boolean
    fun isProtected(libraryFile: File): Boolean
    fun unpack(inputFile: File, outputFile: File, workDir: File): UnpackReport
}

@Serializable
data class UnpackReport(
    val ok: Boolean,
    @SerialName("output_bytes") val outputBytes: Long = 0L,
    @SerialName("elapsed_ms") val elapsedMs: Long = 0L,
    val sections: Int = 0,
    val segments: Int = 0,
    @SerialName("dynamic_symbols") val dynamicSymbols: Int = 0,
    @SerialName("dynamic_relocations") val dynamicRelocations: Int = 0,
    @SerialName("private_payload_section") val privatePayloadSection: Boolean = false,
    val error: String? = null,
)

@Serializable
private data class ProbeJson(
    val ok: Boolean = false,
    val protected: Boolean = false,
)

/**
 * No-op unpacker used when `-PerisIncludeSenbei=false` or when the user supplies pre-unpacked
 * `libil2cpp.so` / `libnative.so` overrides directly.
 */
object UnavailableUnpacker : LibraryUnpacker {
    override val isAvailable: Boolean = false
    override fun isProtected(libraryFile: File): Boolean = false
    override fun unpack(inputFile: File, outputFile: File, workDir: File): UnpackReport =
        UnpackReport(ok = false, error = "No unpacker configured; supply pre-unpacked .so overrides.")
}

/**
 * Invokes the host/CI `eris-senbei-cli` binary produced by `patcher/senbei-bridge`.
 */
class ProcessSenbeiUnpacker(
    private val cliBinary: File,
) : LibraryUnpacker {
    private val json = Json { ignoreUnknownKeys = true }

    override val isAvailable: Boolean
        get() = cliBinary.isFile

    override fun isProtected(libraryFile: File): Boolean {
        if (!isAvailable || !libraryFile.isFile) return false
        val proc = ProcessBuilder(
            cliBinary.absolutePath,
            "is-protected",
            libraryFile.absolutePath,
        ).redirectErrorStream(false).start()

        val stdout = proc.inputStream.bufferedReader().readText().trim()
        val exitCode = proc.waitFor()
        if (exitCode != 0 || stdout.isEmpty()) return false
        return runCatching { json.decodeFromString<ProbeJson>(stdout).protected }.getOrDefault(false)
    }

    override fun unpack(inputFile: File, outputFile: File, workDir: File): UnpackReport {
        if (!isAvailable) {
            return UnpackReport(ok = false, error = "eris-senbei-cli not found: ${cliBinary.absolutePath}")
        }
        val proc = ProcessBuilder(
            cliBinary.absolutePath,
            "unpack",
            inputFile.absolutePath,
            outputFile.absolutePath,
            "--work-dir",
            workDir.absolutePath,
        ).redirectErrorStream(false).start()

        val stdout = proc.inputStream.bufferedReader().readText().trim()
        val stderr = proc.errorStream.bufferedReader().readText().trim()
        val exitCode = proc.waitFor()

        val parsed = runCatching {
            val line = stdout.lineSequence().lastOrNull { it.trim().startsWith("{") } ?: stdout
            json.decodeFromString<UnpackReport>(line)
        }.getOrNull()

        if (parsed != null) {
            return if (exitCode == 0 && parsed.ok) parsed
            else parsed.copy(ok = false, error = parsed.error ?: stderr.ifEmpty { "exit code $exitCode" })
        }
        return UnpackReport(
            ok = false,
            error = "eris-senbei-cli failed (exit $exitCode): ${stderr.ifEmpty { stdout }}",
        )
    }
}
