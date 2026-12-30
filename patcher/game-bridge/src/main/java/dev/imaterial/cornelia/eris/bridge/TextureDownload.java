package dev.imaterial.cornelia.eris.bridge;

import java.io.*;
import java.net.*;
import java.security.*;
import java.util.regex.Pattern;

/** Shared by the game DEX and the patcher. Network calls must run on workers. */
public final class TextureDownload {
    private static final Pattern PREFIX = Pattern.compile(
        "[A-Za-z0-9_-]+/[A-Za-z0-9_-][A-Za-z0-9_.-]*/[0-9a-f]{40}/");
    private static final Pattern SHA = Pattern.compile("[0-9a-f]{64}");
    private TextureDownload() {}

    public static URL url(String prefix, String path, String sha, int size) throws IOException {
        String lower = path.toLowerCase(java.util.Locale.ROOT);
        if (!PREFIX.matcher(prefix).matches() || !SHA.matcher(sha).matches() ||
            size <= 0 || size > (64 << 20) || path.length() > 2048 ||
            !path.startsWith("src/BepInEx/Translation/en/") ||
            !(lower.endsWith(".png") || lower.endsWith(".jpg") || lower.endsWith(".jpeg")))
            throw new IOException("Invalid texture address");
        for (String part : path.split("/", -1))
            if (part.isEmpty() || part.equals(".") || part.equals(".."))
                throw new IOException("Unsafe texture path");
        for (char c : path.toCharArray())
            if (c < 32 || "\\%?#:".indexOf(c) >= 0) throw new IOException("Invalid texture path");
        try {
            return new URL(new URI("https", "raw.githubusercontent.com", "/" + prefix + path, null).toASCIIString());
        } catch (URISyntaxException e) {
            throw new IOException(e);
        }
    }

    private static boolean transfer(InputStream in, OutputStream out, String sha, int size) throws IOException {
        MessageDigest digest;
        try { digest = MessageDigest.getInstance("SHA-256"); }
        catch (NoSuchAlgorithmException e) { throw new IOException(e); }
        byte[] buf = new byte[32768];
        int total = 0;
        for (int n; (n = in.read(buf)) != -1;) {
            if ((total += n) > size) return false;
            digest.update(buf, 0, n);
            if (out != null) out.write(buf, 0, n);
        }
        if (total != size) return false;
        int i = 0;
        for (byte b : digest.digest()) {
            if (Character.digit(sha.charAt(i++), 16) != ((b & 255) >> 4) ||
                Character.digit(sha.charAt(i++), 16) != (b & 15)) return false;
        }
        return true;
    }

    public static boolean valid(InputStream in, String sha, int size) throws IOException {
        return SHA.matcher(sha).matches() && transfer(in, null, sha, size);
    }

    public static File ensure(File cache, String prefix, String path, String sha, int size) throws IOException {
        URL url = url(prefix, path, sha, size);
        if (!cache.isDirectory() && !cache.mkdirs() && !cache.isDirectory())
            throw new IOException("Cannot create texture cache");
        File dest = new File(cache, sha + ".png");
        if (!dest.getCanonicalFile().equals(new File(cache.getCanonicalFile(), dest.getName())))
            throw new IOException("Unsafe cache entry");
        if (dest.isFile() && dest.length() == size) {
            try (InputStream in = new FileInputStream(dest)) {
                if (valid(in, sha, size)) return dest;
            }
        }
        HttpURLConnection conn = (HttpURLConnection) url.openConnection();
        File part = null;
        try {
            conn.setInstanceFollowRedirects(false);
            conn.setConnectTimeout(7000);
            conn.setReadTimeout(15000);
            conn.setRequestProperty("Accept-Encoding", "identity");
            if (conn.getResponseCode() != 200) throw new IOException("Texture HTTP " + conn.getResponseCode());
            part = File.createTempFile("eris-", ".part", cache);
            try (InputStream in = conn.getInputStream(); FileOutputStream out = new FileOutputStream(part)) {
                if (!transfer(in, out, sha, size)) throw new IOException("Texture checksum mismatch");
                out.getFD().sync();
            }
            // Android's same-directory rename(2) replaces corrupt entries atomically, including API 24.
            if (!part.renameTo(dest)) throw new IOException("Cannot publish texture");
            part = null;
            return dest;
        } finally {
            conn.disconnect();
            if (part != null) part.delete();
        }
    }
}
