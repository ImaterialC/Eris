package dev.imaterial.cornelia.eris.bridge;

import android.app.Application;
import android.content.Context;
import android.os.Build;
import android.util.Log;

import java.io.File;
import java.io.FileInputStream;
import java.io.InputStream;
import java.lang.reflect.Field;
import java.nio.charset.StandardCharsets;

/**
 * Clean-sheet replacement Application for patched Princess Connect! Re:Dive JP installs.
 *
 * IMPORTANT: Must extend android.app.Application directly — NEVER util001.notification.ErrApplication
 * or jp.co.cygames.princessconnectredive.EntryApplication, because EntryApplication.attachBaseContext()
 * invokes util001.framework.load.entry() which loads the deleted lib__<hash>__.so packer stub.
 */
public class ErisApplication extends Application {
    private static final String TAG = "ErisApplication";
    private static final String INTERNAL_MODE_ASSET = "eris_internal_storage";

    private boolean mainProcess;
    private boolean runtimeLoaded;

    @Override
    protected void attachBaseContext(Context base) {
        super.attachBaseContext(base);

        // 1. Preserve EntryApplication.mContext for any game code reading it.
        //    Verified safe on stock 327: EntryApplication.<clinit> is empty and does not touch
        //    util001.framework.load.
        try {
            Class<?> entryCls = Class.forName("jp.co.cygames.princessconnectredive.EntryApplication");
            Field mContext = entryCls.getField("mContext");
            mContext.set(null, this);
        } catch (Throwable t) {
            Log.w(TAG, "EntryApplication.mContext reflection skipped: " + t.getMessage());
        }

        // 2. Main-process guard: never load liberis.so or rotate eris.log in helper processes.
        if (!isMainProcess(base)) {
            Log.i(TAG, "Skipping liberis.so in secondary process");
            return;
        }

        mainProcess = true;

        // 3. Populate ErisBootstrap paths BEFORE System.loadLibrary("eris") (zero-race JNI_OnLoad).
        String mediaDir = resolveExternalMediaErisDir(base);
        String internalDir = new File(base.getFilesDir(), "Eris").getAbsolutePath();
        boolean preferInternal = hasAsset(base, INTERNAL_MODE_ASSET);

        if (preferInternal) {
            ErisBootstrap.sPrimaryDir = internalDir;
            ErisBootstrap.sFallbackDir = mediaDir;
        } else {
            ErisBootstrap.sPrimaryDir = mediaDir.isEmpty() ? internalDir : mediaDir;
            ErisBootstrap.sFallbackDir = internalDir;
        }

        // 4. Load liberis.so synchronously; JNI_OnLoad reads sPrimaryDir / sFallbackDir immediately.
        try {
            System.loadLibrary("eris");
            runtimeLoaded = true;
            Log.i(TAG, "liberis.so loaded (primary=" + ErisBootstrap.sPrimaryDir + ")");
        } catch (Throwable t) {
            Log.e(TAG, "Failed to load liberis.so", t);
        }
    }

    @Override
    public void onCreate() {
        super.onCreate();
        if (!mainProcess) return;
        try {
            ErisBootToast.schedule(this, runtimeLoaded, ErisBootstrap.sPrimaryDir);
        } catch (Throwable ignored) {
            Log.w(TAG, "Boot confirmation unavailable");
        }
    }

    private static boolean isMainProcess(Context base) {
        String pkg = base.getPackageName();
        String proc = null;
        if (Build.VERSION.SDK_INT >= 28) {
            proc = Application.getProcessName();
        } else {
            try (FileInputStream fis = new FileInputStream("/proc/self/cmdline")) {
                byte[] buf = new byte[256];
                int n = fis.read(buf);
                if (n > 0) {
                    int end = 0;
                    while (end < n && buf[end] != 0) {
                        end++;
                    }
                    proc = new String(buf, 0, end, StandardCharsets.UTF_8);
                }
            } catch (Throwable ignored) {
                // Fall back to allowing load if cmdline cannot be read.
            }
        }
        return proc == null || proc.isEmpty() || proc.equals(pkg);
    }

    @SuppressWarnings("deprecation")
    private static String resolveExternalMediaErisDir(Context base) {
        try {
            File[] dirs = base.getExternalMediaDirs();
            if (dirs != null) {
                for (File d : dirs) {
                    if (d != null) {
                        return new File(d, "Eris").getAbsolutePath();
                    }
                }
            }
        } catch (Throwable t) {
            Log.w(TAG, "getExternalMediaDirs failed: " + t.getMessage());
        }
        return "";
    }

    private static boolean hasAsset(Context base, String assetName) {
        try (InputStream ignored = base.getAssets().open(assetName)) {
            return true;
        } catch (Throwable ignored) {
            return false;
        }
    }
}
