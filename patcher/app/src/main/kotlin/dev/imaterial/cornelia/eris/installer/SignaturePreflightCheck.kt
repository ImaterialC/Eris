package dev.imaterial.cornelia.eris.installer

import android.content.Context
import android.content.pm.PackageManager
import android.os.Build
import dev.imaterial.cornelia.eris.core.apk.InputSplitDetector
import dev.imaterial.cornelia.eris.BuildConfig
import dev.imaterial.cornelia.eris.core.release.ErisGameRelease
import dev.imaterial.cornelia.eris.core.source.GameApks
import dev.imaterial.cornelia.eris.crypto.KeystoreManager
import java.security.MessageDigest

const val GAME = InputSplitDetector.PRICONNE_JP_PACKAGE

enum class SignaturePreflightCheck {
    NotInstalled, TrackAMatch, TrackBMatch, StockCygamesJp, IncompatibleOther;

    val localInstallAllowed get() = this == NotInstalled || this == TrackAMatch

    val guidance get() = when (this) {
        StockCygamesJp -> "Open stock Priconne JP, link your Cygames ID and verify account recovery before uninstalling manually. Uninstalling deletes local game data."
        IncompatibleOther -> "Priconne JP needs its original signing key. Check your recovery options before removing the game."
        TrackBMatch -> "Use Install / Update All to keep the pre-patched game signing key."
        TrackAMatch -> "Eris can update Priconne JP with your personal signing key."
        NotInstalled -> "Eris patches Priconne JP locally and creates a personal signing key if needed."
    }

    companion object {
        fun classify(installed: String?, active: String?, pin: String): SignaturePreflightCheck = when {
            installed == null -> NotInstalled
            installed.equals(GameApks.CYGAMES_JP_SHA256, true) -> StockCygamesJp
            ErisGameRelease.validPin(pin) && installed.equals(pin, true) -> TrackBMatch
            installed.matches(Regex("[0-9a-fA-F]{64}")) && installed.equals(active, true) -> TrackAMatch
            else -> IncompatibleOther
        }

        fun inspect(context: Context) = inspect(context, runCatching {
            KeystoreManager(context).existingMaterial()?.primaryCertSha256
        }.getOrNull().orEmpty())

        fun inspect(context: Context, activeSha: String) =
            classify(installedSha(context), activeSha, BuildConfig.TRACK_B_SIGNER_SHA256)

        // Null means absent. An unreadable or multi-signer identity must never look like a fresh install.
        @Suppress("DEPRECATION")
        internal fun installedSha(context: Context): String? {
            val pm = context.packageManager
            val signatures = try {
                if (Build.VERSION.SDK_INT >= 28) {
                    pm.getPackageInfo(GAME, PackageManager.GET_SIGNING_CERTIFICATES)
                        .signingInfo?.apkContentsSigners
                } else pm.getPackageInfo(GAME, PackageManager.GET_SIGNATURES).signatures
            } catch (_: PackageManager.NameNotFoundException) {
                return null
            }
            val cert = signatures?.singleOrNull() ?: return ""
            return MessageDigest.getInstance("SHA-256").digest(cert.toByteArray())
                .joinToString("") { "%02x".format(it) }
        }
    }
}
