package dev.imaterial.cornelia.eris.installer

import android.content.Context
import android.content.pm.PackageManager
import android.os.Build
import dev.imaterial.cornelia.eris.core.apk.InputSplitDetector
import java.security.MessageDigest

const val GAME = InputSplitDetector.PRICONNE_JP_PACKAGE

enum class SignaturePreflightCheck {
    NotInstalled, CompatibleErisSignature, IncompatibleSignature;

    companion object {
        @Suppress("DEPRECATION")
        fun inspect(context: Context, activeSha: String): SignaturePreflightCheck {
            val pm = context.packageManager
            val signatures = try {
                if (Build.VERSION.SDK_INT >= 28) {
                    pm.getPackageInfo(GAME, PackageManager.GET_SIGNING_CERTIFICATES)
                        .signingInfo?.apkContentsSigners
                } else pm.getPackageInfo(GAME, PackageManager.GET_SIGNATURES).signatures
            } catch (_: PackageManager.NameNotFoundException) {
                return NotInstalled
            }
            val cert = signatures?.singleOrNull() ?: return IncompatibleSignature
            val sha = MessageDigest.getInstance("SHA-256").digest(cert.toByteArray())
                .joinToString("") { "%02x".format(it) }
            return if (sha.equals(activeSha, true)) CompatibleErisSignature else IncompatibleSignature
        }
    }
}
