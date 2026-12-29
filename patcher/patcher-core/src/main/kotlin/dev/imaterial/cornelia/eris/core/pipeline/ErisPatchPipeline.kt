package dev.imaterial.cornelia.eris.core.pipeline

import dev.imaterial.cornelia.eris.core.apk.ApkRebuilder
import dev.imaterial.cornelia.eris.core.apk.ApkSigningService
import dev.imaterial.cornelia.eris.core.apk.Elf16KbValidator
import dev.imaterial.cornelia.eris.core.apk.InputSplitDetector
import dev.imaterial.cornelia.eris.core.apk.ZipSafeExtractor
import dev.imaterial.cornelia.eris.core.dex.DexInjector
import dev.imaterial.cornelia.eris.core.manifest.PriconneManifestPatcher
import dev.imaterial.cornelia.eris.core.unpack.LibraryUnpacker
import dev.imaterial.cornelia.eris.core.unpack.UnavailableUnpacker
import java.io.BufferedInputStream
import java.io.BufferedOutputStream
import java.io.File
import java.io.FileInputStream
import java.io.FileOutputStream
import java.io.IOException
import java.util.zip.CRC32
import java.util.zip.ZipEntry
import java.util.zip.ZipOutputStream

/**
 * Shared end-to-end Priconne JP APK/XAPK patching pipeline consumed by both Path 1 CLI
 * and Path 2 Android App (`dev.imaterial.cornelia.eris`).
 */
object ErisPatchPipeline {
    const val DEFAULT_MIN_FREE_SPACE_BYTES: Long = 1_200_000_000L // ~1.2 GB mobile headroom
    private const val ARM64_DIR = "lib/arm64-v8a"
    private val PROTECTED_GAME_LIBS = listOf("libil2cpp.so", "libnative.so")
    private const val ERIS_LIB_NAME = "liberis.so"

    data class PatchOptions(
        val inputs: List<File>,
        val liberisArm64: File,
        val outputTarget: File,
        val workDir: File,
        val signingMaterial: ApkSigningService.SigningMaterial,
        val unpacker: LibraryUnpacker = UnavailableUnpacker,
        val preUnpackedOverrides: Map<String, File> = emptyMap(),
        val bridgeDexBytes: ByteArray? = null,
        val compressOuterXapk: Boolean = true,
        val compressSoInApk: Boolean = false,
        val allowAnyPackage: Boolean = false,
        val minFreeSpaceBytes: Long = DEFAULT_MIN_FREE_SPACE_BYTES,
        val exportUnpackedLibIl2CppTo: File? = null,
        val enableInternalStorageMode: Boolean = false,
        val logger: (String) -> Unit = {},
    )

    data class PatchResult(
        val outputPath: File,
        val patchedSplitFiles: List<File>,
        val packageName: String?,
        val versionName: String?,
        val versionCode: Long?,
        val removedStubs: List<String>,
        val injectedDexName: String?,
        val signerCertSha256: String,
    )

    fun run(options: PatchOptions): PatchResult {
        val log = options.logger
        require(options.inputs.isNotEmpty()) { "At least one input APK or XAPK is required" }
        require(options.liberisArm64.isFile) { "Missing liberis.so: ${options.liberisArm64.absolutePath}" }

        // 1. Validate liberis.so ELF64 AArch64 + 16 KB PT_LOAD before doing heavy disk work.
        val erisElf = Elf16KbValidator.requireAarch6416Kb(options.liberisArm64, ERIS_LIB_NAME)
        log("Validated $ERIS_LIB_NAME (${erisElf.loadSegmentCount} PT_LOAD >= 16 KB)")

        // 2. Pre-flight disk space check.
        options.workDir.mkdirs()
        if (options.minFreeSpaceBytes > 0L) {
            val usable = options.workDir.usableSpace
            if (usable < options.minFreeSpaceBytes) {
                throw IOException(
                    "Insufficient free space in ${options.workDir.absolutePath}: " +
                        "${usable / (1024 * 1024)} MB available, need at least ${options.minFreeSpaceBytes / (1024 * 1024)} MB"
                )
            }
        }

        val stageDir = File(options.workDir, "stage")
        val signedDir = File(options.workDir, "signed")
        stageDir.deleteRecursively()
        signedDir.deleteRecursively()
        stageDir.mkdirs()
        signedDir.mkdirs()

        try {
            // 3. Collect split APKs (extracting nested APKs if XAPK/APKS container).
            val splitApks = collectInputApks(options.inputs, File(stageDir, "xapk_splits"), log)
            require(splitApks.isNotEmpty()) { "No APK files found in inputs" }

            val inspections = splitApks.map { InputSplitDetector.inspectApk(it) }
            if (!options.allowAnyPackage) {
                require(inspections.all { it.packageName == InputSplitDetector.PRICONNE_JP_PACKAGE }) {
                    "All splits must belong to Priconne JP"
                }
            }
            val hasBase = inspections.any { it.kind == InputSplitDetector.SplitKind.BASE || it.kind == InputSplitDetector.SplitKind.MERGED }
            val hasArm64 = inspections.any { it.kind == InputSplitDetector.SplitKind.CONFIG_ARM64 || it.kind == InputSplitDetector.SplitKind.MERGED }
            require(hasBase) { "Input set is missing a base split (classes.dex)" }
            require(hasArm64) { "Input set is missing an arm64-v8a config split (lib/arm64-v8a/)" }

            if (options.compressSoInApk) {
                val allExtractTrue = inspections
                    .filter { it.kind != InputSplitDetector.SplitKind.PASSTHROUGH }
                    .all { it.extractNativeLibs == true }
                require(allExtractTrue) {
                    "--compress-so is only permitted when extractNativeLibs=\"true\" is confirmed on base & arm64 splits"
                }
            }

            val baseInfo = inspections.first {
                it.kind == InputSplitDetector.SplitKind.BASE || it.kind == InputSplitDetector.SplitKind.MERGED
            }

            val removedStubs = mutableListOf<String>()
            var injectedDexName: String? = null
            val signedOutputs = mutableListOf<File>()

            // 4. Process ONE split at a time to bound peak disk usage on mobile.
            for (info in inspections) {
                val splitWork = File(stageDir, "extract_${info.file.nameWithoutExtension}")
                splitWork.deleteRecursively()
                val unsignedApk = File(stageDir, "unsigned_${info.file.name}")
                val signedApk = File(signedDir, info.file.name)

                try {
                    log("Extracting ${info.file.name} (${info.kind})...")
                    val originalStored = ZipSafeExtractor.extractAllStreaming(info.file, splitWork)
                    val forceStored = linkedSetOf<String>()

                    if (info.kind == InputSplitDetector.SplitKind.BASE || info.kind == InputSplitDetector.SplitKind.MERGED) {
                        val manifestRes = PriconneManifestPatcher.patchBaseManifest(
                            manifestFile = File(splitWork, "AndroidManifest.xml"),
                            allowAnyPackage = options.allowAnyPackage,
                            enableInternalStorageMode = options.enableInternalStorageMode,
                        )
                        val marker = File(splitWork, "assets/eris_internal_storage")
                        if (options.enableInternalStorageMode) {
                            marker.parentFile.mkdirs()
                            marker.writeText("1")
                        } else if (marker.exists()) {
                            check(marker.delete()) { "Cannot remove internal storage marker" }
                        }
                        log("Manifest android:name: ${manifestRes.previousApplicationClass} -> ${manifestRes.newApplicationClass}")

                        val dexBytes = options.bridgeDexBytes ?: DexInjector.loadEmbeddedBridgeDex()
                        val dexRes = DexInjector.injectBridgeDex(splitWork, dexBytes)
                        injectedDexName = dexRes.dexFileName
                        forceStored += dexRes.dexFileName
                        log(
                            when {
                                dexRes.refreshed -> "Refreshed Eris bridge DEX in ${dexRes.dexFileName}"
                                dexRes.alreadyPresent -> "Bridge DEX already present in ${dexRes.dexFileName}"
                                else -> "Injected Eris bridge DEX as ${dexRes.dexFileName}"
                            }
                        )

                        removedStubs += removePackerStubs(splitWork, log)
                    }

                    if (info.kind == InputSplitDetector.SplitKind.CONFIG_ARM64 || info.kind == InputSplitDetector.SplitKind.MERGED) {
                        removedStubs += removePackerStubs(splitWork, log)
                        val arm64Dir = File(splitWork, ARM64_DIR)
                        require(arm64Dir.isDirectory) { "Expected $ARM64_DIR inside ${info.file.name}" }

                        val writtenLibNames = patchArm64Libraries(
                            arm64Dir = arm64Dir,
                            options = options,
                            unpackScratch = File(stageDir, "senbei_work"),
                            log = log,
                        )
                        if (!options.compressSoInApk) {
                            writtenLibNames.forEach { forceStored += "$ARM64_DIR/$it" }
                        }
                    }

                    log("Rebuilding ${info.file.name}...")
                    ApkRebuilder.rebuild(
                        extractDir = splitWork,
                        outputApk = unsignedApk,
                        originalStoredEntries = originalStored,
                        forceStoredPaths = forceStored,
                    )

                    log("Signing ${info.file.name} (v2+v3)...")
                    ApkSigningService.signApk(unsignedApk, signedApk, options.signingMaterial)
                    signedOutputs += signedApk
                } finally {
                    splitWork.deleteRecursively()
                    unsignedApk.delete()
                }
            }

            // 5. Export final target (directory of signed splits OR .xapk container).
            val finalPath = exportResult(signedOutputs, options.outputTarget, options.compressOuterXapk, log)

            return PatchResult(
                outputPath = finalPath,
                patchedSplitFiles = if (finalPath.isDirectory) {
                    signedOutputs.map { File(finalPath, it.name) }
                } else {
                    listOf(finalPath)
                },
                packageName = baseInfo.packageName,
                versionName = baseInfo.versionName,
                versionCode = baseInfo.versionCode,
                removedStubs = removedStubs.distinct().sorted(),
                injectedDexName = injectedDexName,
                signerCertSha256 = options.signingMaterial.primaryCertSha256,
            )
        } finally {
            stageDir.deleteRecursively()
            signedDir.deleteRecursively()
        }
    }

    private fun collectInputApks(inputs: List<File>, xapkWorkDir: File, log: (String) -> Unit): List<File> {
        if (inputs.size == 1 && InputSplitDetector.isXapkContainer(inputs[0])) {
            log("Detected XAPK/APKS container: ${inputs[0].name}")
            return ZipSafeExtractor.extractNestedApks(inputs[0], xapkWorkDir)
        }
        return inputs.map { file ->
            require(file.isFile) { "Input file not found: ${file.absolutePath}" }
            file
        }
    }

    private fun removePackerStubs(extractDir: File, log: (String) -> Unit): List<String> {
        val libDir = File(extractDir, "lib")
        if (!libDir.isDirectory) return emptyList()
        val removed = mutableListOf<String>()

        libDir.walkTopDown()
            .filter { it.isFile && InputSplitDetector.isPackerStub(it.name) }
            .toList()
            .forEach { stub ->
                if (!stub.delete()) {
                    throw IOException("Failed to delete packer stub: ${stub.absolutePath}")
                }
                removed += stub.name
                log("Removed packer stub ${stub.name}")
            }

        libDir.walkBottomUp()
            .filter { it != libDir && it.isDirectory && it.list()?.isEmpty() == true }
            .forEach { it.delete() }
        if (libDir.list()?.isEmpty() == true) libDir.delete()

        return removed
    }

    private fun patchArm64Libraries(
        arm64Dir: File,
        options: PatchOptions,
        unpackScratch: File,
        log: (String) -> Unit,
    ): List<String> {
        val written = mutableListOf<String>()

        for (libName in PROTECTED_GAME_LIBS) {
            val dest = File(arm64Dir, libName)
            val overrideFile = options.preUnpackedOverrides[libName]

            if (overrideFile != null) {
                require(overrideFile.isFile && overrideFile.length() > 0L) {
                    "Pre-unpacked override for $libName is missing or empty: ${overrideFile.absolutePath}"
                }
                Elf16KbValidator.requireAarch6416Kb(overrideFile, "$libName (override)")
                copyFileStreaming(overrideFile, dest)
                log("Applied pre-unpacked override for $libName (${overrideFile.length()} bytes)")
            } else {
                require(dest.isFile) { "Missing $libName inside $ARM64_DIR" }
                if (options.unpacker.isAvailable && options.unpacker.isProtected(dest)) {
                    log("Unpacking protected $libName via Senbei...")
                    val unpackedTmp = File(unpackScratch, "$libName.unpacked")
                    unpackScratch.mkdirs()
                    val report = options.unpacker.unpack(dest, unpackedTmp, File(unpackScratch, "work"))
                    if (!report.ok || !unpackedTmp.isFile) {
                        throw IOException("Failed to unpack $libName: ${report.error ?: "unknown error"}")
                    }
                    Elf16KbValidator.requireAarch6416Kb(unpackedTmp, "$libName (unpacked)")
                    copyFileStreaming(unpackedTmp, dest)
                    unpackedTmp.delete()
                    log("Restored $libName (${report.outputBytes} bytes, ${report.dynamicSymbols} dynsyms, ${report.elapsedMs} ms)")
                } else if (!options.unpacker.isAvailable && !options.allowAnyPackage) {
                    // Validate existing file is at least a clean 16 KB ELF64 (already-unpacked split).
                    Elf16KbValidator.requireAarch6416Kb(dest, libName)
                    log("Using existing $libName (unpacker unavailable; verified ELF64 16 KB)")
                } else {
                    Elf16KbValidator.requireAarch6416Kb(dest, libName)
                    log("$libName is not packer-protected; kept as-is")
                }
            }

            if (libName == "libil2cpp.so" && options.exportUnpackedLibIl2CppTo != null) {
                copyFileStreaming(dest, options.exportUnpackedLibIl2CppTo)
                log("Exported unpacked libil2cpp.so to ${options.exportUnpackedLibIl2CppTo.absolutePath}")
            }
            written += libName
        }

        val erisDest = File(arm64Dir, ERIS_LIB_NAME)
        copyFileStreaming(options.liberisArm64, erisDest)
        written += ERIS_LIB_NAME
        log("Injected $ERIS_LIB_NAME (${options.liberisArm64.length()} bytes)")

        unpackScratch.deleteRecursively()
        return written
    }

    private fun exportResult(
        signedApks: List<File>,
        outputTarget: File,
        compressOuterXapk: Boolean,
        log: (String) -> Unit,
    ): File {
        val isXapkOut = outputTarget.name.endsWith(".xapk", ignoreCase = true) ||
            outputTarget.name.endsWith(".apks", ignoreCase = true) ||
            outputTarget.name.endsWith(".zip", ignoreCase = true)

        if (!isXapkOut && signedApks.size == 1 && outputTarget.name.endsWith(".apk", ignoreCase = true)) {
            outputTarget.parentFile?.mkdirs()
            copyFileStreaming(signedApks[0], outputTarget)
            return outputTarget
        }

        if (!isXapkOut) {
            outputTarget.mkdirs()
            signedApks.forEach { apk ->
                copyFileStreaming(apk, File(outputTarget, apk.name))
            }
            log("Exported ${signedApks.size} signed split APK(s) to ${outputTarget.absolutePath}")
            return outputTarget
        }

        outputTarget.parentFile?.mkdirs()
        if (outputTarget.exists()) outputTarget.delete()
        val buffer = ByteArray(256 * 1024)

        ZipOutputStream(BufferedOutputStream(FileOutputStream(outputTarget), 256 * 1024)).use { zos ->
            for (apk in signedApks) {
                val entry = ZipEntry(apk.name)
                if (!compressOuterXapk) {
                    entry.method = ZipEntry.STORED
                    entry.size = apk.length()
                    entry.compressedSize = apk.length()
                    entry.crc = computeCrc32(apk, buffer)
                } else {
                    entry.method = ZipEntry.DEFLATED
                }
                zos.putNextEntry(entry)
                BufferedInputStream(FileInputStream(apk), 256 * 1024).use { input ->
                    while (true) {
                        val read = input.read(buffer)
                        if (read <= 0) break
                        zos.write(buffer, 0, read)
                    }
                }
                zos.closeEntry()
            }
        }
        log(
            "Exported patched XAPK (${outputTarget.length() / (1024 * 1024)} MB, outer=${
                if (compressOuterXapk) "DEFLATED" else "STORED"
            }) -> ${outputTarget.absolutePath}"
        )
        return outputTarget
    }

    private fun computeCrc32(file: File, buffer: ByteArray): Long {
        val crc = CRC32()
        BufferedInputStream(FileInputStream(file), buffer.size).use { input ->
            while (true) {
                val read = input.read(buffer)
                if (read <= 0) break
                crc.update(buffer, 0, read)
            }
        }
        return crc.value
    }

    private fun copyFileStreaming(src: File, dst: File) {
        dst.parentFile?.mkdirs()
        val buffer = ByteArray(256 * 1024)
        BufferedInputStream(FileInputStream(src), buffer.size).use { input ->
            BufferedOutputStream(FileOutputStream(dst), buffer.size).use { out ->
                ZipSafeExtractor.copyStreaming(input, out, buffer)
            }
        }
    }
}
