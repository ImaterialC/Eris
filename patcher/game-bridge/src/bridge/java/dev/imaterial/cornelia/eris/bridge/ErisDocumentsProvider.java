package dev.imaterial.cornelia.eris.bridge;

import android.database.Cursor;
import android.database.MatrixCursor;
import android.os.CancellationSignal;
import android.os.ParcelFileDescriptor;
import android.provider.DocumentsContract.Document;
import android.provider.DocumentsContract.Root;
import android.provider.DocumentsProvider;

import java.io.File;
import java.io.FileNotFoundException;
import java.io.IOException;

/** Stable relative document IDs. No link traversal, including at the Eris boundary. */
public final class ErisDocumentsProvider extends DocumentsProvider {
    private static final String ROOT = "eris_root";
    private static final String[] ROOT_COLUMNS = { Root.COLUMN_ROOT_ID, Root.COLUMN_DOCUMENT_ID,
        Root.COLUMN_TITLE, Root.COLUMN_FLAGS, Root.COLUMN_AVAILABLE_BYTES, Root.COLUMN_ICON };
    private static final String[] DOC_COLUMNS = { Document.COLUMN_DOCUMENT_ID, Document.COLUMN_DISPLAY_NAME,
        Document.COLUMN_MIME_TYPE, Document.COLUMN_FLAGS, Document.COLUMN_SIZE, Document.COLUMN_LAST_MODIFIED };

    @Override public boolean onCreate() { return true; }

    private File resolve(String id) throws FileNotFoundException {
        try {
            File root = new File(getContext().getFilesDir().getCanonicalFile(), "Eris");
            if (!root.equals(root.getCanonicalFile())) throw new SecurityException("Invalid Eris root");
            if (!root.isDirectory() && !root.mkdirs() && !root.isDirectory()) throw new IOException();
            if (ROOT.equals(id)) return root;
            if (id == null || !id.startsWith(ROOT + "/")) throw new SecurityException("Invalid document ID");
            File file = root;
            for (String part : id.substring(ROOT.length() + 1).split("/", -1)) {
                validateName(part);
                file = new File(file, part);
                if (!file.equals(file.getCanonicalFile()) || !file.getPath().startsWith(root.getPath() + "/"))
                    throw new SecurityException("Outside Eris");
            }
            return file;
        } catch (IOException e) {
            throw new FileNotFoundException("Cannot resolve Eris document");
        }
    }

    private static void validateName(String name) {
        if (name == null || name.isEmpty() || name.equals(".") || name.equals("..")
                || name.contains("/") || name.contains("\\") || name.indexOf(0) >= 0)
            throw new SecurityException("Invalid document name");
    }

    @Override public Cursor queryRoots(String[] projection) throws FileNotFoundException {
        File root = resolve(ROOT);
        MatrixCursor cursor = new MatrixCursor(projection == null ? ROOT_COLUMNS : projection);
        cursor.newRow().add(Root.COLUMN_ROOT_ID, ROOT).add(Root.COLUMN_DOCUMENT_ID, ROOT)
            .add(Root.COLUMN_TITLE, "Eris").add(Root.COLUMN_ICON, getContext().getApplicationInfo().icon)
            .add(Root.COLUMN_AVAILABLE_BYTES, root.getUsableSpace())
            .add(Root.COLUMN_FLAGS, Root.FLAG_LOCAL_ONLY | Root.FLAG_SUPPORTS_CREATE | Root.FLAG_SUPPORTS_IS_CHILD);
        return cursor;
    }

    private void append(MatrixCursor cursor, String id) throws FileNotFoundException {
        File file = resolve(id);
        if (!file.exists()) throw new FileNotFoundException(id);
        int flags = file.isDirectory() ? Document.FLAG_DIR_SUPPORTS_CREATE : Document.FLAG_SUPPORTS_WRITE;
        if (!ROOT.equals(id)) flags |= Document.FLAG_SUPPORTS_DELETE | Document.FLAG_SUPPORTS_RENAME;
        cursor.newRow().add(Document.COLUMN_DOCUMENT_ID, id).add(Document.COLUMN_DISPLAY_NAME, file.getName())
            .add(Document.COLUMN_MIME_TYPE, file.isDirectory() ? Document.MIME_TYPE_DIR : "application/octet-stream")
            .add(Document.COLUMN_FLAGS, flags).add(Document.COLUMN_SIZE, file.length())
            .add(Document.COLUMN_LAST_MODIFIED, file.lastModified());
    }

    @Override public Cursor queryDocument(String id, String[] projection) throws FileNotFoundException {
        MatrixCursor cursor = new MatrixCursor(projection == null ? DOC_COLUMNS : projection);
        append(cursor, id);
        return cursor;
    }

    @Override public Cursor queryChildDocuments(String parent, String[] projection, String sortOrder)
            throws FileNotFoundException {
        MatrixCursor cursor = new MatrixCursor(projection == null ? DOC_COLUMNS : projection);
        String[] names = resolve(parent).list();
        if (names == null) throw new FileNotFoundException(parent);
        for (String name : names) append(cursor, parent + "/" + name);
        return cursor;
    }

    @Override public boolean isChildDocument(String parent, String id) {
        try {
            File dir = resolve(parent);
            return dir.isDirectory() && resolve(id).getPath().startsWith(dir.getPath() + "/");
        } catch (FileNotFoundException | SecurityException e) {
            return false;
        }
    }

    @Override public ParcelFileDescriptor openDocument(String id, String mode, CancellationSignal signal)
            throws FileNotFoundException {
        File file = resolve(id);
        if (!file.isFile()) throw new FileNotFoundException(id);
        return ParcelFileDescriptor.open(file, ParcelFileDescriptor.parseMode(mode));
    }

    @Override public String createDocument(String parent, String mime, String name) throws FileNotFoundException {
        validateName(name);
        if (!resolve(parent).isDirectory()) throw new FileNotFoundException(parent);
        String id = parent + "/" + name;
        File file = resolve(id);
        try {
            if (Document.MIME_TYPE_DIR.equals(mime) ? file.mkdir() : file.createNewFile()) return id;
        } catch (IOException e) {
            throw new FileNotFoundException("Cannot create " + id);
        }
        throw new FileNotFoundException("Already exists " + id);
    }

    @Override public void deleteDocument(String id) throws FileNotFoundException {
        File file = resolve(id);
        if (ROOT.equals(id) || !file.delete()) throw new FileNotFoundException("Cannot delete " + id);
    }

    @Override public String renameDocument(String id, String name) throws FileNotFoundException {
        validateName(name);
        File from = resolve(id);
        if (ROOT.equals(id)) throw new SecurityException("Cannot rename root");
        String next = id.substring(0, id.lastIndexOf('/') + 1) + name;
        File to = resolve(next);
        if (to.exists() && !(id.equals(next + ".eris.tmp") && to.isFile() && from.isFile()))
            throw new FileNotFoundException("Destination exists");
        if (!from.renameTo(to)) throw new FileNotFoundException("Rename failed");
        return next;
    }
}
