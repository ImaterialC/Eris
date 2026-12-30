package dev.imaterial.cornelia.eris.bridge;

import java.io.File;
import java.io.IOException;
import java.util.*;
import java.util.concurrent.*;

public final class ErisAssetFetcher {
    private static final ThreadPoolExecutor POOL = new ThreadPoolExecutor(
        3, 3, 30, TimeUnit.SECONDS, new ArrayBlockingQueue<Runnable>(128));
    private static final Set<String> ACTIVE = new HashSet<>();
    private static long retryAt;
    private static native void nativeReady(String sha);
    private ErisAssetFetcher() {}

    // JNI entry. No filesystem access, waiting for a worker or DNS on this thread.
    public static synchronized boolean request(final String dir, final String prefix,
            final String path, final String sha, final int size) {
        if (ACTIVE.contains(sha)) return true;
        if (retryAt != 0 && System.nanoTime() - retryAt < 0) return false;
        ACTIVE.add(sha);
        try {
            POOL.execute(new Runnable() {
                @Override public void run() {
                    boolean ready = false;
                    try {
                        synchronized (ErisAssetFetcher.class) {
                            if (retryAt != 0 && System.nanoTime() - retryAt < 0) return;
                        }
                        File root = new File(dir).getCanonicalFile();
                        File cache = new File(root, "textures/Cache");
                        if (!cache.equals(cache.getCanonicalFile())) throw new IOException("Unsafe cache");
                        TextureDownload.ensure(cache, prefix, path, sha, size);
                        ready = true;
                    } catch (IOException | RuntimeException e) {
                        synchronized (ErisAssetFetcher.class) {
                            retryAt = System.nanoTime() + TimeUnit.SECONDS.toNanos(30);
                        }
                    } finally {
                        synchronized (ErisAssetFetcher.class) { ACTIVE.remove(sha); }
                        if (ready) nativeReady(sha);
                    }
                }
            });
            return true;
        } catch (RejectedExecutionException full) {
            ACTIVE.remove(sha);
            return false;
        }
    }
}
