package dev.imaterial.cornelia.eris.service

import dev.imaterial.cornelia.eris.core.apk.ApkSigningService
import dev.imaterial.cornelia.eris.core.release.*
import dev.imaterial.cornelia.eris.crypto.SigningRecovery
import dev.imaterial.cornelia.eris.data.StorageMode
import dev.imaterial.cornelia.eris.data.resumeMatches
import dev.imaterial.cornelia.eris.installer.InstalledGame
import dev.imaterial.cornelia.eris.installer.SignaturePreflightCheck
import dev.imaterial.cornelia.eris.storage.RecoveryFolder
import dev.imaterial.cornelia.eris.ui.*
import dev.imaterial.cornelia.eris.ui.components.canContinueSetup
import org.junit.Assert.*
import org.junit.Test
import java.io.File

class GuidedUpdateTest {
    private val commit = "a".repeat(40)
    private val sha = "b".repeat(64)
    private val local = "c".repeat(64)
    private val channel = UpdateChannel.NIGHTLY
    private val apk = AppFlavorArtifact("Eris.apk", 1, sha)
    private val remote = ErisReleaseClient.RemoteReleaseDescriptor(
        ErisReleaseManifest(1, channel.id, "nightly", commit, "",
            app = AppReleaseInfo("1", 12, sha, AppFlavorArtifacts(apk, apk)),
            runtime = RuntimeReleaseInfo("2", commit, ReleaseAsset("runtime.so", 4, sha))), "", "", "")
    private val mode = StorageMode.ANDROID_MEDIA
    private val game = InstalledGame(null, mode, true, sha, listOf("base.apk"), "3.0", 330, 1, true)

    @Test fun continueRequiresBothGrantsAndCompletedKeyCheck() {
        assertFalse(canContinueSetup(false, false, false))
        assertFalse(canContinueSetup(true, false, false))
        assertFalse(canContinueSetup(false, true, false))
        assertFalse(canContinueSetup(true, true, true))
        assertTrue(canContinueSetup(true, true, false))
    }

    @Test fun continuationRequiresFreshMatchingInstallAndChannel() {
        fun fresh(now: Long, code: Int = 12, git: String = commit, active: String = channel.id) =
            resumeMatches(1, now, 12, commit, channel.id, code, git, active)
        assertTrue(fresh(900001))
        assertFalse(fresh(900002))
        assertFalse(fresh(0))
        assertFalse(fresh(5, code = 11))
        assertFalse(fresh(5, git = "old"))
        assertFalse(fresh(5, active = "stable"))
    }

    @Test fun runtimeCanAdvanceWithoutLoopingThroughSameAppOrDowngradingNewerBuild() {
        val status = UpdateEvaluator.evaluateApp(channel, remote, null, 12, commit, true)
        assertEquals(AppUpdateStatus.UpToDate, status)
        assertTrue(UpdateEvaluator.evaluateApp(channel, remote, null, 11, commit, true) is AppUpdateStatus.UpdateAvailable)
        assertTrue(UpdateEvaluator.evaluateApp(channel, remote, null, 12, "different", true) is AppUpdateStatus.UpdateAvailable)
        assertEquals(remote, RuntimeTarget.select(null, "1", remote, false)?.download)
        assertEquals(remote, RuntimeTarget.select(local, "1", remote, false)?.download)
        assertEquals(local, RuntimeTarget.select(local, "1", remote, true)?.sha)
        assertNull(RuntimeTarget.select(null, "1", null, false))
        assertTrue(game.matchesGame(330, "3.0", mode))
        assertFalse(game.matchesGame(331, "3.0", mode))
        assertFalse(game.matchesGame(330, "3.1", mode))
        assertFalse(game.matchesGame(330, "3.0", StorageMode.INTERNAL_PROVIDER))
        fun runtime(current: InstalledGame, bundle: String = local) = UpdateEvaluator.evaluateRuntime(
            current, SignaturePreflightCheck.TrackAMatch, bundle, "1", status, remote)
        assertTrue(runtime(game) is RuntimeUpdateStatus.UpToDate)
        assertTrue(runtime(game.copy(runtimeSha256 = local)) is RuntimeUpdateStatus.DownloadAndRepatch)
        assertTrue(runtime(game.copy(bridgeCurrent = false), sha) is RuntimeUpdateStatus.RepatchWithBundled)
    }

    @Test fun noBadgeIsInsufficientForGreen() {
        val good = UnifiedUpdateSummary(channel, AppUpdateStatus.UpToDate, RuntimeUpdateStatus.UpToDate(sha, "1"),
            PackUpdateStatus.UpToDate, 1)
        assertTrue(good.remaining.isEmpty())
        assertTrue(good.copy(app = AppUpdateStatus.InstalledNewerThanChannel(channel, 13, "1", 12)).remaining.isEmpty())
        val failed = good.copy(app = AppUpdateStatus.ChannelEmpty(channel), runtime = RuntimeUpdateStatus.Unknown,
            pack = PackUpdateStatus.Error("offline"))
        assertEquals(0, failed.actionableCount)
        assertEquals(3, failed.remaining.size)
        assertTrue(failed.remaining.last().contains("offline"))
        assertFalse(good.copy(pack = PackUpdateStatus.NoRepository).remaining.isEmpty())
    }

    @Test fun portableBackupRestoresOnlyTheVerifiedPairAndProtectsInstalledSigner() {
        fun generate() = File.createTempFile("eris-test", ".p12").let {
            try { ApkSigningService.loadSigningMaterial(ApkSigningService.generatePkcs12Keystore(it, "password")) }
            finally { it.delete() }
        }
        val key = generate()
        val other = generate()
        val folder = object : RecoveryFolder {
            val files = mutableMapOf<String, ByteArray>()
            override fun read(name: String) = files[name]
            override fun publish(name: String, bytes: ByteArray, expected: ByteArray?) {
                check(files[name].contentEquals(expected))
                files[name] = bytes
            }
        }
        val cert = key.primaryCertSha256
        assertNull(SigningRecovery.match(folder, cert))
        assertTrue(SigningRecovery.save(folder, key) { null })
        val original = folder.read(SigningRecovery.KEY)
        assertTrue(folder.read(SigningRecovery.META)!!.decodeToString().contains(cert))
        assertEquals(cert, SigningRecovery.match(folder, cert.uppercase())?.primaryCertSha256)
        assertNull(SigningRecovery.match(folder, other.primaryCertSha256))
        assertTrue(SigningRecovery.save(folder, key) { cert })
        assertFalse(SigningRecovery.save(folder, other) { cert })
        assertSame(original, folder.read(SigningRecovery.KEY))
        assertTrue(runCatching { SigningRecovery.verify(key.copy(privateKey = other.privateKey)) }.isFailure)
        folder.files[SigningRecovery.KEY] = byteArrayOf(0)
        assertTrue(runCatching { SigningRecovery.save(folder, other) { null } }.isFailure)
        assertArrayEquals(byteArrayOf(0), folder.read(SigningRecovery.KEY))
    }
}
