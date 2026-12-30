package dev.imaterial.cornelia.eris.core.source

import dev.imaterial.cornelia.eris.core.apk.ApkSigningService
import dev.imaterial.cornelia.eris.core.apk.InputSplitDetector
import dev.imaterial.cornelia.eris.core.apk.InputSplitDetector.ApkInspection
import dev.imaterial.cornelia.eris.core.apk.InputSplitDetector.SplitKind
import java.io.File
import java.util.zip.ZipFile

object GameApks {
    // apksigner verify --print-certs on stock 327 and 330, base and config.arm64_v8a.
    const val CYGAMES_JP_SHA256 = "69d286e7a8ca9d137707002e3d9e5a3ba192080ea1ff2e436371ba1519b6f764"

    fun verify(
        archive: File, dir: File, expectedCode: Long? = null, expectedVersion: String? = null,
        signer: String = CYGAMES_JP_SHA256,
    ): List<ApkInspection> {
        require(archive.length() in 1..MAX_GAME_BYTES)
        val files = if (InputSplitDetector.isXapkContainer(archive)) extract(archive, dir) else listOf(archive)
        val splits = files.map { apk ->
            val report = ApkSigningService.verifyApk(apk)
            require(report.verified && (report.verifiedV2 || report.verifiedV3) &&
                report.signerCertSha256s.singleOrNull().equals(signer, true)) {
                "Invalid APK signature or unexpected game signer"
            }
            InputSplitDetector.inspectApk(apk)
        }
        val base = requireNotNull(splits.singleOrNull { it.splitName == null && it.hasClassesDex }) {
            "Expected one Priconne JP base APK"
        }
        val code = requireNotNull(base.versionCode)
        require(code > 0 && (expectedCode == null || code == expectedCode) &&
            (expectedVersion == null || base.versionName == expectedVersion) &&
            splits.all { it.packageName == InputSplitDetector.PRICONNE_JP_PACKAGE && it.versionCode == code }) {
            "Unexpected Priconne JP package or game version"
        }
        require(splits.distinctBy { it.splitName }.size == splits.size &&
            (base.kind == SplitKind.MERGED && splits.size == 1 ||
                base.kind == SplitKind.BASE && splits.any {
                    it.splitName == "config.arm64_v8a" && it.kind == SplitKind.CONFIG_ARM64
                } && splits.all { it === base || it.splitName == "config.arm64_v8a" ||
                    it.kind == SplitKind.PASSTHROUGH && !it.hasClassesDex })) {
            "Expected a base APK and matching arm64-v8a libraries"
        }
        return splits.sortedBy { it.splitName }
    }

    // Never use remote paths as local filenames or inflate non-APK assets.
    private fun extract(archive: File, dir: File): List<File> = ZipFile(archive).use { zip ->
        val entries = zip.entries().asSequence().filter { it.name.endsWith(".apk", true) }.take(17).toList()
        require(entries.size in 1..16 && entries.distinctBy { it.name }.size == entries.size)
        check(dir.mkdirs())
        var remaining = MAX_GAME_BYTES
        val buffer = ByteArray(256 * 1024)
        entries.mapIndexed { index, entry ->
            require(entry.size in 1..remaining)
            val file = File(dir, "input$index.apk")
            zip.getInputStream(entry).use { input ->
                file.outputStream().use { output ->
                    while (true) {
                        val n = input.read(buffer)
                        if (n < 0) break
                        remaining -= n
                        require(remaining >= 0) { "Oversized game archive" }
                        output.write(buffer, 0, n)
                    }
                }
            }
            require(file.length() == entry.size)
            file
        }
    }
}
