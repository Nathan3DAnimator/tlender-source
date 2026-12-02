// Tlender Mobile: hands the updater's downloaded APK to the system's package installer (content:// with a read grant,
// as androidx's FileProvider does, without androidx). Only files under the app's cache folder are served.
package com.tlender.mobile;

import android.content.ContentProvider;
import android.content.ContentValues;
import android.content.Context;
import android.database.Cursor;
import android.database.MatrixCursor;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.provider.OpenableColumns;

import java.io.File;
import java.io.FileNotFoundException;
import java.io.IOException;

public class ApkProvider extends ContentProvider {
    static final String AUTHORITY = "com.tlender.mobile.apk";

    // content://com.tlender.mobile.apk/<path under the cache folder>, null when the file is elsewhere
    static Uri uriFor(Context ctx, File f) {
        try {
            String cache = ctx.getCacheDir().getCanonicalPath(), p = f.getCanonicalPath();
            if (!p.startsWith(cache + File.separator)) return null;
            return new Uri.Builder().scheme("content").authority(AUTHORITY).path(p.substring(cache.length() + 1)).build();
        } catch (IOException e) {
            return null;
        }
    }

    private File fileOf(Uri uri) throws FileNotFoundException {
        try {
            File cache = getContext().getCacheDir().getCanonicalFile();
            File f = new File(cache, uri.getPath()).getCanonicalFile();
            if (!f.getPath().startsWith(cache.getPath() + File.separator) || !f.isFile()) throw new FileNotFoundException();
            return f;
        } catch (IOException e) {
            throw new FileNotFoundException();
        }
    }

    @Override
    public boolean onCreate() { return true; }

    @Override
    public String getType(Uri uri) { return "application/vnd.android.package-archive"; }

    @Override
    public ParcelFileDescriptor openFile(Uri uri, String mode) throws FileNotFoundException {
        return ParcelFileDescriptor.open(fileOf(uri), ParcelFileDescriptor.MODE_READ_ONLY);
    }

    @Override
    public Cursor query(Uri uri, String[] proj, String sel, String[] args, String order) {
        try {
            File f = fileOf(uri);
            MatrixCursor c = new MatrixCursor(new String[] { OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE });
            c.addRow(new Object[] { f.getName(), f.length() });
            return c;
        } catch (FileNotFoundException e) {
            return null;
        }
    }

    @Override
    public Uri insert(Uri uri, ContentValues v) { return null; }

    @Override
    public int delete(Uri uri, String sel, String[] args) { return 0; }

    @Override
    public int update(Uri uri, ContentValues v, String sel, String[] args) { return 0; }
}
