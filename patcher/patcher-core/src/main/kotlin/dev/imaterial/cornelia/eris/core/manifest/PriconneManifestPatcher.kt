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

    const val DOCUMENTS_PROVIDER = "dev.imaterial.cornelia.eris.bridge.ErisDocumentsProvider"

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
        enableInternalStorageMode: Boolean = false,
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

        // Rebuild only our own declaration, including when switching back to media mode.
        application.getElements("provider").asSequence().filter {
            it.searchAttributeByResourceId(ATTR_NAME)?.valueAsString == DOCUMENTS_PROVIDER
        }.toList().forEach { application.removeElement(it) }
        if (enableInternalStorageMode) {
            require(!pkg.isNullOrBlank()) { "Missing package for documents authority" }
            application.createChildElement("provider").apply {
                getOrCreateAndroidAttribute("name", ATTR_NAME).setValueAsString(DOCUMENTS_PROVIDER)
                getOrCreateAndroidAttribute("authorities", 0x01010018).setValueAsString("$pkg.eris.documents")
                getOrCreateAndroidAttribute("exported", 0x01010010).setValueAsBoolean(true)
                getOrCreateAndroidAttribute("grantUriPermissions", 0x0101001b).setValueAsBoolean(true)
                getOrCreateAndroidAttribute("permission", 0x01010006)
                    .setValueAsString("android.permission.MANAGE_DOCUMENTS")
                createChildElement("intent-filter").createChildElement("action")
                    .getOrCreateAndroidAttribute("name", ATTR_NAME)
                    .setValueAsString("android.content.action.DOCUMENTS_PROVIDER")
            }
        }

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
