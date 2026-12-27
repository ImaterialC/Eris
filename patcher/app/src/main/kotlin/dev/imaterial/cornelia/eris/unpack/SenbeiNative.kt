package dev.imaterial.cornelia.eris.unpack

import dev.imaterial.cornelia.eris.BuildConfig
import dev.imaterial.cornelia.eris.core.unpack.LibraryUnpacker
import dev.imaterial.cornelia.eris.core.unpack.UnpackReport
import kotlinx.serialization.json.Json
import java.io.File

internal object SenbeiNative {
    external fun nativeIsProtectedLibrary(path: String): Boolean
    external fun nativeUnpackLibrary(input: String, output: String, workDir: String): String?
}

object SenbeiJniUnpacker : LibraryUnpacker {
    private val json = Json { ignoreUnknownKeys = true }
    override val isAvailable by lazy {
        BuildConfig.INCLUDE_SENBEI && runCatching { System.loadLibrary("senbei_jni") }.isSuccess
    }

    override fun isProtected(libraryFile: File) =
        isAvailable && SenbeiNative.nativeIsProtectedLibrary(libraryFile.absolutePath)

    override fun unpack(inputFile: File, outputFile: File, workDir: File): UnpackReport {
        if (!isAvailable) return UnpackReport(false, error = "Select both pre-unpacked libraries")
        workDir.mkdirs()
        val raw = SenbeiNative.nativeUnpackLibrary(inputFile.path, outputFile.path, workDir.path)
            ?: return UnpackReport(false, error = "No response from Senbei")
        return json.decodeFromString<UnpackReport>(raw)
    }
}
