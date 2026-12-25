package dev.imaterial.cornelia.eris.core.manifest

import com.reandroid.arsc.chunk.xml.AndroidManifestBlock
import dev.imaterial.cornelia.eris.core.apk.InputSplitDetector
import java.io.File

/**
 * Rewrites stock Priconne JP binary AndroidManifest.xml via ARSCLib:
 * - Validates package == jp.co.cygames.princessconnectredive (unless test override enabled)
 * - Redirects <application android:name> to dev.imaterial.cornelia.eris.bridge.ErisApplication
 * - Preserves extractNativeLibs="true", appComponentFactory, and stock permissions (zero permission bloat)
 */
object PriconneManifestPatcher {
    const val ERIS_APPLICATION_CLASS = "dev.imaterial.cornelia.eris.bridge.ErisApplication"

    private const val ATTR_NAME = 0x01010003
    private const val ATTR_EXTRACT_NATIVE_LIBS = 0x010104ea

    data class PatchResult(
        val packageName: String?,
        val previousApplicationClass: String?,
        val newApplicationClass: String,
        val extractNativeLibs: Boolean?,
    )

    fun patchBaseManifest(
        manifestFile: File,
        allowAnyPackage: Boolean = false,
    ): PatchResult {
        require(manifestFile.isFile) { "Missing AndroidManifest.xml at ${manifestFile.absolutePath}" }

        val manifest = AndroidManifestBlock.load(manifestFile)
        val pkg = manifest.packageName
        if (!allowAnyPackage) {
            require(pkg == InputSplitDetector.PRICONNE_JP_PACKAGE) {
                "Unexpected package '$pkg' (expected '${InputSplitDetector.PRICONNE_JP_PACKAGE}')"
            }
        }

        val application = manifest.getOrCreateApplicationElement()
        val prevApp = (application.searchAttributeByResourceId(ATTR_NAME)
            ?: application.searchAttributeByName(AndroidManifestBlock.NAME_name))?.valueAsString
        val extractNativeLibs = application.searchAttributeByResourceId(ATTR_EXTRACT_NATIVE_LIBS)?.valueAsBoolean

        application.getOrCreateAndroidAttribute(AndroidManifestBlock.NAME_name, ATTR_NAME)
            .setValueAsString(ERIS_APPLICATION_CLASS)

        manifest.refreshFull()
        manifestFile.writeBytes(manifest.bytes)

        return PatchResult(
            packageName = pkg,
            previousApplicationClass = prevApp,
            newApplicationClass = ERIS_APPLICATION_CLASS,
            extractNativeLibs = extractNativeLibs,
        )
    }
}
