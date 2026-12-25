package dev.imaterial.cornelia.eris.cli

import com.reandroid.arsc.chunk.xml.AndroidManifestBlock
import dev.imaterial.cornelia.eris.core.apk.ApkRebuilder
import dev.imaterial.cornelia.eris.core.apk.ApkSigningService
import dev.imaterial.cornelia.eris.core.apk.Elf16KbValidator
import dev.imaterial.cornelia.eris.core.apk.InputSplitDetector
import dev.imaterial.cornelia.eris.core.apk.ZipSafeExtractor
import dev.imaterial.cornelia.eris.core.manifest.PriconneManifestPatcher
import dev.imaterial.cornelia.eris.core.pack.PackInstaller
import dev.imaterial.cornelia.eris.core.pipeline.ErisPatchPipeline
import dev.imaterial.cornelia.eris.core.unpack.ProcessSenbeiUnpacker
import dev.imaterial.cornelia.eris.core.unpack.UnavailableUnpacker
import kotlinx.serialization.encodeToString
import kotlinx.serialization.json.Json
import java.io.ByteArrayInputStream
import java.io.File
import java.io.RandomAccessFile
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.UUID
import java.util.zip.ZipEntry
import java.util.zip.ZipFile
import kotlin.system.exitProcess

private val prettyJson = Json { prettyPrint = true }

fun main(args: Array<String>) {
    if (args.isEmpty()) {
        printUsage()
        exitProcess(2)
    }

    val exitCode = try {
        when (args[0]) {
            "patch" -> runPatch(args.drop(1))
            "verify-apk" -> runVerifyApk(args.drop(1))
            "audit-il2cpp-syms" -> runAuditSyms(args.drop(1))
            "install-pack" -> runInstallPack(args.drop(1))
            "-h", "--help", "help" -> {
                printUsage()
                0
            }
            else -> {
                System.err.println("Unknown subcommand: ${args[0]}")
                printUsage()
                2
            }
        }
    } catch (t: Throwable) {
        System.err.println("[ERROR] ${t.message ?: t.javaClass.simpleName}")
        1
    }
    exitProcess(exitCode)
}

private fun printUsage() {
    println(
        """
        Project Eris Path 1 Patcher CLI

        Subcommands:
          patch
            --input <apk|xapk>          Input APK/XAPK (repeatable for split APKs)
            --liberis <path>            16 KB arm64-v8a liberis.so
            --out <path>                Output .xapk, .apk, or directory for split APKs
            [--work-dir <dir>]          Working scratch directory
            [--senbei-cli <path>]       Path to eris-senbei-cli binary
            [--override-libil2cpp <so>] Pre-unpacked libil2cpp.so override
            [--override-libnative <so>] Pre-unpacked libnative.so override
            [--keystore <p12|jks>]      Signing keystore (ephemeral PKCS12 generated if omitted)
            [--ks-pass-env <ENV>]       Env var holding keystore password
            [--ks-alias <alias>]        Keystore alias (optional)
            [--key-pass-env <ENV>]      Env var holding key password (defaults to ks-pass-env)
            [--uncompressed-xapk]       Store inner APKs uncompressed in outer XAPK
            [--compress-so]             DEFLATE .so entries inside APK (requires extractNativeLibs=true)
            [--export-libil2cpp <path>] Save unpacked libil2cpp.so copy for symbol auditing
            [--allow-any-package]       Bypass Priconne JP package check (fixtures only)
            [--min-free-mb <N>]         Minimum free disk space in MB (default 1200)

          verify-apk
            --input <apk|xapk>          Patched APK/XAPK (repeatable)
            [--allow-any-package]       Bypass Priconne JP package check

          audit-il2cpp-syms
            --libil2cpp <path>          Unpacked libil2cpp.so
            [--readelf <tool>]          readelf binary (default llvm-readelf)
            [--out-json <path>]         Write JSON audit report to file

          install-pack
            --local-dir <dir>           Local pack dir containing eris-pack.json + tier ZIPs
            --dest <dir>                Target translations/ directory
            [--runtime-version <ver>]   Active liberis.so version (default 0.1.0)
            [--include-textures]        Install optional textures tier
            [--force]                   Force reinstall even if SHA-256 matches
        """.trimIndent()
    )
}

private fun runPatch(args: List<String>): Int {
    val inputs = mutableListOf<File>()
    var liberis: File? = null
    var outTarget: File? = null
    var workDir = File(System.getProperty("java.io.tmpdir"), "eris-patcher-${UUID.randomUUID()}")
    var senbeiCli: File? = null
    val overrides = linkedMapOf<String, File>()
    var keystoreFile: File? = null
    var ksPassEnv: String? = null
    var ksAlias: String? = null
    var keyPassEnv: String? = null
    var compressOuterXapk = true
    var compressSo = false
    var exportLibIl2Cpp: File? = null
    var allowAnyPackage = false
    var minFreeMb = 1200L

    var i = 0
    while (i < args.size) {
        when (val arg = args[i]) {
            "--input" -> { inputs += File(args[++i]); i++ }
            "--liberis" -> { liberis = File(args[++i]); i++ }
            "--out" -> { outTarget = File(args[++i]); i++ }
            "--work-dir" -> { workDir = File(args[++i]); i++ }
            "--senbei-cli" -> { senbeiCli = File(args[++i]); i++ }
            "--override-libil2cpp" -> { overrides["libil2cpp.so"] = File(args[++i]); i++ }
            "--override-libnative" -> { overrides["libnative.so"] = File(args[++i]); i++ }
            "--keystore" -> { keystoreFile = File(args[++i]); i++ }
            "--ks-pass-env" -> { ksPassEnv = args[++i]; i++ }
            "--ks-alias" -> { ksAlias = args[++i]; i++ }
            "--key-pass-env" -> { keyPassEnv = args[++i]; i++ }
            "--uncompressed-xapk" -> { compressOuterXapk = false; i++ }
            "--compress-so" -> { compressSo = true; i++ }
            "--export-libil2cpp" -> { exportLibIl2Cpp = File(args[++i]); i++ }
            "--allow-any-package" -> { allowAnyPackage = true; i++ }
            "--min-free-mb" -> { minFreeMb = args[++i].toLong(); i++ }
            else -> throw IllegalArgumentException("Unknown patch option: $arg")
        }
    }

    require(inputs.isNotEmpty()) { "--input is required" }
    val liberisFile = requireNotNull(liberis) { "--liberis is required" }
    val outFile = requireNotNull(outTarget) { "--out is required" }

    val signingMaterial = if (keystoreFile != null) {
        val storePass = ksPassEnv?.let { System.getenv(it) }
            ?: throw IllegalArgumentException("--ks-pass-env must reference a non-empty environment variable")
        val keyPass = keyPassEnv?.let { System.getenv(it) } ?: storePass
        ApkSigningService.loadSigningMaterial(
            ApkSigningService.KeystoreConfig(keystoreFile, storePass, ksAlias, keyPass)
        )
    } else {
        val ephKs = File(workDir, "ephemeral-eris.p12")
        val ephPwd = UUID.randomUUID().toString()
        val cfg = ApkSigningService.generatePkcs12Keystore(ephKs, ephPwd)
        println("[INFO] Generated ephemeral PKCS12 keystore (CN=${ApkSigningService.DEFAULT_CN})")
        ApkSigningService.loadSigningMaterial(cfg)
    }

    val unpacker = senbeiCli?.let { ProcessSenbeiUnpacker(it) } ?: UnavailableUnpacker
    val result = ErisPatchPipeline.run(
        ErisPatchPipeline.PatchOptions(
            inputs = inputs,
            liberisArm64 = liberisFile,
            outputTarget = outFile,
            workDir = workDir,
            signingMaterial = signingMaterial,
            unpacker = unpacker,
            preUnpackedOverrides = overrides,
            compressOuterXapk = compressOuterXapk,
            compressSoInApk = compressSo,
            allowAnyPackage = allowAnyPackage,
            minFreeSpaceBytes = minFreeMb * 1024L * 1024L,
            exportUnpackedLibIl2CppTo = exportLibIl2Cpp,
            logger = { println("[PATCH] $it") },
        )
    )

    println("[PASS] Patched ${result.packageName} ${result.versionName} (${result.versionCode})")
    println("  Output:       ${result.outputPath.absolutePath}")
    println("  Bridge DEX:   ${result.injectedDexName}")
    println("  Removed Stubs:${result.removedStubs}")
    println("  Signer SHA256:${result.signerCertSha256}")
    return 0
}

private fun runVerifyApk(args: List<String>): Int {
    val inputs = mutableListOf<File>()
    var allowAnyPackage = false
    var i = 0
    while (i < args.size) {
        when (val arg = args[i]) {
            "--input" -> { inputs += File(args[++i]); i++ }
            "--allow-any-package" -> { allowAnyPackage = true; i++ }
            else -> throw IllegalArgumentException("Unknown verify-apk option: $arg")
        }
    }
    require(inputs.isNotEmpty()) { "--input is required" }

    val tmpDir = File(System.getProperty("java.io.tmpdir"), "eris-verify-${UUID.randomUUID()}")
    tmpDir.mkdirs()
    try {
        val apks = if (inputs.size == 1 && InputSplitDetector.isXapkContainer(inputs[0])) {
            ZipSafeExtractor.extractNestedApks(inputs[0], tmpDir)
        } else {
            inputs
        }
        require(apks.isNotEmpty()) { "No APKs to verify" }

        val errors = mutableListOf<String>()
        val signerCerts = linkedSetOf<String>()
        var sawBase = false
        var sawArm64 = false

        for (apk in apks) {
            val sig = ApkSigningService.verifyApk(apk)
            if (!sig.verified || (!sig.verifiedV2 && !sig.verifiedV3)) {
                errors += "${apk.name}: signature verification failed (${sig.errors})"
            }
            sig.signerCertSha256s.forEach { signerCerts += it }

            val info = InputSplitDetector.inspectApk(apk)
            if (!allowAnyPackage && info.packageName != InputSplitDetector.PRICONNE_JP_PACKAGE) {
                errors += "${apk.name}: unexpected package '${info.packageName}'"
            }
            if (info.packerStubs.isNotEmpty()) {
                errors += "${apk.name}: packer stub(s) still present: ${info.packerStubs}"
            }

            verifyZipLayoutAndEntries(apk, info, tmpDir, errors)

            if (info.kind == InputSplitDetector.SplitKind.BASE || info.kind == InputSplitDetector.SplitKind.MERGED) {
                sawBase = true
                verifyBaseManifest(apk, errors)
            }
            if (info.kind == InputSplitDetector.SplitKind.CONFIG_ARM64 || info.kind == InputSplitDetector.SplitKind.MERGED) {
                sawArm64 = true
                verifyArm64SplitLibs(apk, tmpDir, errors)
            }
        }

        if (!sawBase) errors += "Split set missing base APK"
        if (!sawArm64) errors += "Split set missing arm64-v8a config split"
        if (signerCerts.size != 1) {
            errors += "Expected exactly 1 consistent signer certificate across splits, found ${signerCerts.size}: $signerCerts"
        }

        if (errors.isNotEmpty()) {
            System.err.println("[FAIL] APK verification failed with ${errors.size} error(s):")
            errors.forEach { System.err.println("  - $it") }
            return 1
        }
        println("[PASS] Verified ${apks.size} APK split(s), signer=${signerCerts.first()}")
        return 0
    } finally {
        tmpDir.deleteRecursively()
    }
}

private fun verifyBaseManifest(apk: File, errors: MutableList<String>) {
    ZipFile(apk).use { zf ->
        val entry = zf.getEntry("AndroidManifest.xml")
            ?: run { errors += "${apk.name}: missing AndroidManifest.xml"; return }
        val manifest = AndroidManifestBlock.load(ByteArrayInputStream(zf.getInputStream(entry).readBytes()))
        val app = manifest.applicationElement
        val appName = app?.searchAttributeByResourceId(0x01010003)?.valueAsString
        val extractNative = app?.searchAttributeByResourceId(0x010104ea)?.valueAsBoolean
        if (appName != PriconneManifestPatcher.ERIS_APPLICATION_CLASS) {
            errors += "${apk.name}: android:name='$appName' (expected '${PriconneManifestPatcher.ERIS_APPLICATION_CLASS}')"
        }
        if (extractNative != true) {
            errors += "${apk.name}: extractNativeLibs=$extractNative (expected true)"
        }
    }
}

private fun verifyArm64SplitLibs(apk: File, tmpDir: File, errors: MutableList<String>) {
    val required = listOf("lib/arm64-v8a/libil2cpp.so", "lib/arm64-v8a/libnative.so", "lib/arm64-v8a/liberis.so")
    for (entryPath in required) {
        val out = File(tmpDir, "check_${entryPath.substringAfterLast('/')}")
        if (!ZipSafeExtractor.extractSingleEntry(apk, entryPath, out)) {
            errors += "${apk.name}: missing required library $entryPath"
            continue
        }
        val report = Elf16KbValidator.inspect(out)
        out.delete()
        if (report == null || report.machine != Elf16KbValidator.EM_AARCH64 || !report.is16KbCompatible) {
            errors += "${apk.name}: $entryPath failed ELF64 AArch64 16 KB check ($report)"
        }
    }
}

private fun verifyZipLayoutAndEntries(
    apk: File,
    info: InputSplitDetector.ApkInspection,
    tmpDir: File,
    errors: MutableList<String>,
) {
    // Check for backslashes, stale signature files, resources.arsc / .dex STORED, and data-offset alignment.
    val storedAlignmentTargets = linkedMapOf<String, Long>()
    ZipFile(apk).use { zf ->
        val entries = zf.entries()
        while (entries.hasMoreElements()) {
            val e = entries.nextElement()
            if (e.name.contains('\\')) {
                errors += "${apk.name}: backslash ZIP entry '${e.name}'"
            }
            if (ApkRebuilder.shouldStripSignatureEntry(e.name)) {
                errors += "${apk.name}: stale signature/stamp entry '${e.name}' was not stripped"
            }
            if (e.name == "resources.arsc") {
                if (e.method != ZipEntry.STORED) {
                    errors += "${apk.name}: resources.arsc must be STORED on Android 11+ (targetSdk 36)"
                } else {
                    storedAlignmentTargets[e.name] = 4L
                }
            } else if (e.name.matches(Regex("^classes(?:[0-9]+)?\\.dex$")) && e.method == ZipEntry.STORED) {
                storedAlignmentTargets[e.name] = 4L
            } else if (e.name.endsWith(".so") && e.method == ZipEntry.STORED) {
                storedAlignmentTargets[e.name] = 16_384L
            }
        }
    }

    if (storedAlignmentTargets.isEmpty()) return

    // Scan ZIP local file headers to verify exact data-offset alignment for STORED entries.
    val offsets = scanStoredDataOffsets(apk)
    for ((name, requiredAlign) in storedAlignmentTargets) {
        val dataOffset = offsets[name]
        if (dataOffset == null) {
            errors += "${apk.name}: could not locate LFH data offset for '$name'"
        } else if (dataOffset % requiredAlign != 0L) {
            errors += "${apk.name}: STORED entry '$name' data offset $dataOffset is not $requiredAlign-byte aligned"
        }
    }
}

private fun scanStoredDataOffsets(zipFile: File): Map<String, Long> {
    val result = hashMapOf<String, Long>()
    RandomAccessFile(zipFile, "r").use { raf ->
        val len = raf.length()
        // Locate End of Central Directory (EOCD)
        val searchLen = minOf(len, 65_557L).toInt()
        val tail = ByteArray(searchLen)
        raf.seek(len - searchLen)
        raf.readFully(tail)
        val tailBuf = ByteBuffer.wrap(tail).order(ByteOrder.LITTLE_ENDIAN)
        var eocdPos = -1
        for (p in searchLen - 22 downTo 0) {
            if (tailBuf.getInt(p) == 0x06054b50) {
                eocdPos = p
                break
            }
        }
        if (eocdPos < 0) return result

        val cdSize = tailBuf.getInt(eocdPos + 12).toLong() and 0xFFFF_FFFFL
        val cdOffset = tailBuf.getInt(eocdPos + 16).toLong() and 0xFFFF_FFFFL
        val cdBytes = ByteArray(cdSize.toInt())
        raf.seek(cdOffset)
        raf.readFully(cdBytes)
        val cdBuf = ByteBuffer.wrap(cdBytes).order(ByteOrder.LITTLE_ENDIAN)

        var pos = 0
        val lfh = ByteArray(30)
        while (pos + 46 <= cdBytes.size && cdBuf.getInt(pos) == 0x02014b50) {
            val method = cdBuf.getShort(pos + 10).toInt() and 0xFFFF
            val nameLen = cdBuf.getShort(pos + 28).toInt() and 0xFFFF
            val extraLen = cdBuf.getShort(pos + 30).toInt() and 0xFFFF
            val commentLen = cdBuf.getShort(pos + 32).toInt() and 0xFFFF
            val lfhOffset = cdBuf.getInt(pos + 42).toLong() and 0xFFFF_FFFFL
            val name = String(cdBytes, pos + 46, nameLen, Charsets.UTF_8)

            if (method == ZipEntry.STORED) {
                raf.seek(lfhOffset)
                raf.readFully(lfh)
                val lfhBuf = ByteBuffer.wrap(lfh).order(ByteOrder.LITTLE_ENDIAN)
                if (lfhBuf.getInt(0) == 0x04034b50) {
                    val lfhNameLen = lfhBuf.getShort(26).toInt() and 0xFFFF
                    val lfhExtraLen = lfhBuf.getShort(28).toInt() and 0xFFFF
                    result[name] = lfhOffset + 30L + lfhNameLen + lfhExtraLen
                }
            }
            pos += 46 + nameLen + extraLen + commentLen
        }
    }
    return result
}

private fun runAuditSyms(args: List<String>): Int {
    var libIl2Cpp: File? = null
    var readelf = "llvm-readelf"
    var outJson: File? = null

    var i = 0
    while (i < args.size) {
        when (val arg = args[i]) {
            "--libil2cpp" -> { libIl2Cpp = File(args[++i]); i++ }
            "--readelf" -> { readelf = args[++i]; i++ }
            "--out-json" -> { outJson = File(args[++i]); i++ }
            else -> throw IllegalArgumentException("Unknown audit-il2cpp-syms option: $arg")
        }
    }
    val lib = requireNotNull(libIl2Cpp) { "--libil2cpp is required" }
    val report = Il2CppSymbolAuditor.audit(lib, readelf)
    val encoded = prettyJson.encodeToString(report)
    if (outJson != null) {
        outJson.parentFile?.mkdirs()
        outJson.writeText(encoded, Charsets.UTF_8)
    }
    println(encoded)
    return if (report.passed) 0 else 1
}

private fun runInstallPack(args: List<String>): Int {
    var localDir: File? = null
    var destDir: File? = null
    var runtimeVersion = "0.1.0"
    var includeTextures = false
    var force = false

    var i = 0
    while (i < args.size) {
        when (val arg = args[i]) {
            "--local-dir" -> { localDir = File(args[++i]); i++ }
            "--dest" -> { destDir = File(args[++i]); i++ }
            "--runtime-version" -> { runtimeVersion = args[++i]; i++ }
            "--include-textures" -> { includeTextures = true; i++ }
            "--force" -> { force = true; i++ }
            else -> throw IllegalArgumentException("Unknown install-pack option: $arg")
        }
    }

    val src = requireNotNull(localDir) { "--local-dir is required" }
    val dst = requireNotNull(destDir) { "--dest is required" }
    val res = PackInstaller.installFromLocalDir(
        localPackDir = src,
        translationsDir = dst,
        activeRuntimeVersion = runtimeVersion,
        includeTextures = includeTextures,
        forceReinstall = force,
        logger = { println("[PACK] $it") },
    )
    println(
        "[PASS] Installed pack '${res.packId}' v${res.version} " +
            "(coreUpdated=${res.coreUpdated}, texturesUpdated=${res.texturesUpdated}, " +
            "extracted=${res.filesExtracted}, pruned=${res.filesPruned})"
    )
    return 0
}
