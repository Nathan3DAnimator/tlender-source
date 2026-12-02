// Tlender Mobile: the activity. The app itself is native (libtlender.so through NativeActivity); this class only does
// what needs Java: the on-screen keyboard's text, the system file pickers, the clipboard and the full-screen mode.
// The native side calls these methods through JNI (android/glfw_android.c, android/platform_android.c).
package com.tlender.mobile;

import android.app.NativeActivity;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.FileObserver;
import android.provider.OpenableColumns;
import android.text.InputType;
import android.util.DisplayMetrics;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.view.inputmethod.BaseInputConnection;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;
import android.view.inputmethod.InputMethodManager;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.ArrayList;
import java.util.HashMap;

public class TlenderActivity extends NativeActivity {
    // Registered by the native side (RegisterNatives in android_main)
    static native void nativeText(String text);
    static native void nativeKey(int keyCode);
    static native void nativeFilesPicked(int request, String[] paths);

    private static final int REQ_OPEN = 7001, REQ_SAVE = 7002;
    private TextSink sink;
    private int pendingRequest;
    private String pendingSaveName;
    private final HashMap<String, FileObserver> exports = new HashMap<>();

    // An invisible view that takes the on-screen keyboard's text: every character is committed at once (no word
    // suggestions or composing), sent to the app as GLFW characters; backspace and enter come as key events.
    private class TextSink extends View {
        TextSink(Context c) {
            super(c);
            setFocusable(true);
            setFocusableInTouchMode(true);
        }

        @Override
        public boolean onCheckIsTextEditor() { return true; }

        @Override
        public InputConnection onCreateInputConnection(EditorInfo info) {
            info.inputType = InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD
                           | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS;
            info.imeOptions = EditorInfo.IME_FLAG_NO_FULLSCREEN | EditorInfo.IME_FLAG_NO_EXTRACT_UI
                            | EditorInfo.IME_ACTION_DONE;
            return new BaseInputConnection(this, false) {
                @Override
                public boolean commitText(CharSequence text, int newCursorPosition) {
                    if (text != null && text.length() > 0) nativeText(text.toString());
                    return true;
                }

                @Override
                public boolean deleteSurroundingText(int before, int after) {
                    for (int i = 0; i < Math.max(before, 1); i++) nativeKey(KeyEvent.KEYCODE_DEL);
                    return true;
                }

                @Override
                public boolean performEditorAction(int action) {
                    nativeKey(KeyEvent.KEYCODE_ENTER);
                    return true;
                }
            };
        }
    }

    // The native side (android_main, glfw_android.c) runs once per process: its state is global. Set when this process
    // started it; a second activity in the same process restarts the app clean instead (RestartActivity, #170).
    private static boolean sNativeStarted;

    @Override
    protected void onCreate(Bundle state) {
        if (sNativeStarted) {
            // Android made this activity while the native main of the last one still runs in this process (an update,
            // a configuration change): a second main next to it crashed on the first one's Vulkan objects. A small
            // process of its own ends this one and opens the app again (super.onCreate would start the second main).
            Intent again = new Intent(getIntent());
            again.setClass(this, TlenderActivity.class);
            Intent r = new Intent(this, RestartActivity.class);
            r.putExtra(RestartActivity.EXTRA_PID, android.os.Process.myPid());
            r.putExtra(RestartActivity.EXTRA_INTENT, again);
            r.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
            startActivity(r);
            Runtime.getRuntime().exit(0);
            return;
        }
        sNativeStarted = true;
        super.onCreate(state);
        sink = new TextSink(this);
        addContentView(sink, new ViewGroup.LayoutParams(1, 1));
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON); // a long render does not lock the screen
        if (Build.VERSION.SDK_INT >= 28)
            getWindow().getAttributes().layoutInDisplayCutoutMode =
                WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
        immersive();
        keepLink(getIntent());
    }

    // Mocap by video (MC11): the QR code of the PC's Mocap tab is the link tlender://mocap?h=<address>&p=<port>; the
    // phone's camera opens it here, and the native side takes it (takeLink) and becomes a camera of that PC.
    private volatile String mocapLink;

    private void keepLink(Intent it) {
        Uri u = it != null ? it.getData() : null;
        if (u != null && "tlender".equals(u.getScheme())) mocapLink = u.toString();
    }

    @Override
    protected void onNewIntent(Intent it) {
        super.onNewIntent(it);
        setIntent(it);
        keepLink(it);
    }

    // Called from native code: the link that opened the app (once), "" when none
    public String takeLink() {
        String s = mocapLink;
        mocapLink = null;
        return s != null ? s : "";
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) immersive();
    }

    // Full screen: the system bars hide and come back with a swipe from the edge.
    private void immersive() {
        View decor = getWindow().getDecorView();
        if (Build.VERSION.SDK_INT >= 30) {
            WindowInsetsController c = decor.getWindowInsetsController();
            if (c != null) {
                c.hide(WindowInsets.Type.statusBars() | WindowInsets.Type.navigationBars());
                c.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
            }
        } else {
            decor.setSystemUiVisibility(View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY | View.SYSTEM_UI_FLAG_FULLSCREEN
                | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN);
        }
    }

    // --- The opening animation (src/intro.c on Android) ----------------------------------------------------------
    // The native thread draws each frame (premultiplied R, G, B, A, w x h) and hands it over in introFrame; this window
    // over the app (not focusable: the app keeps the keys and the full screen) shows it centered on the app's dark
    // background, scaled up to the screen, both fading with the mark. A touch skips (nativeIntroSkip).
    static native void nativeIntroSkip();

    private android.app.Dialog introDialog;
    private volatile IntroView introView;

    private class IntroView extends View {
        final android.graphics.Bitmap[] bm = new android.graphics.Bitmap[2];
        int front = -1;
        float bgAlpha = 1, ds = 1;
        final android.graphics.Paint paint = new android.graphics.Paint(android.graphics.Paint.FILTER_BITMAP_FLAG);
        final android.graphics.Rect dst = new android.graphics.Rect();

        IntroView(Context c, int w, int h, float ds) {
            super(c);
            this.ds = ds;
            for (int i = 0; i < 2; i++) bm[i] = android.graphics.Bitmap.createBitmap(w, h, android.graphics.Bitmap.Config.ARGB_8888);
        }

        @Override
        public boolean onTouchEvent(android.view.MotionEvent e) {
            if (e.getActionMasked() == android.view.MotionEvent.ACTION_DOWN) nativeIntroSkip();
            return true;
        }

        @Override
        protected void onDraw(android.graphics.Canvas c) {
            synchronized (this) {
                c.drawARGB(Math.round(255 * Math.max(0, Math.min(1, bgAlpha))), 0x1d, 0x1d, 0x1d);
                if (front < 0) return;
                android.graphics.Bitmap b = bm[front];
                int vw = getWidth(), vh = getHeight();
                // the mark as big as on the PC (360 dp) but never past the screen
                float s = Math.min(Math.min(vw, vh) * 1.0f / b.getWidth(), getResources().getDisplayMetrics().density / ds);
                int w = Math.round(b.getWidth() * s), h = Math.round(b.getHeight() * s);
                dst.set((vw - w) / 2, (vh - h) / 2, (vw + w) / 2, (vh + h) / 2);
                c.drawBitmap(b, null, dst, paint);
            }
        }
    }

    public void introShow(final int w, final int h, final float ds) {
        runOnUiThread(() -> {
            try {
                introView = new IntroView(this, w, h, ds);
                android.app.Dialog d = new android.app.Dialog(this, android.R.style.Theme_Translucent_NoTitleBar_Fullscreen);
                d.setContentView(introView);
                d.setCancelable(false);
                android.view.Window win = d.getWindow();
                if (win != null) {
                    win.addFlags(WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE | WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN
                                 | WindowManager.LayoutParams.FLAG_FULLSCREEN);
                    win.clearFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND);
                    win.setLayout(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT);
                    if (Build.VERSION.SDK_INT >= 28)
                        win.getAttributes().layoutInDisplayCutoutMode =
                            WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
                }
                d.show();
                introDialog = d;
            } catch (Exception e) {
                android.util.Log.w("Tlender", "introShow: " + e);
                introView = null;
            }
        });
    }

    // the native thread: copies the frame into the back bitmap and swaps
    public void introFrame(java.nio.ByteBuffer px, float bgAlpha) {
        IntroView v = introView;
        if (v == null) return;
        synchronized (v) {
            int back = v.front == 0 ? 1 : 0;
            px.rewind();
            v.bm[back].copyPixelsFromBuffer(px);
            v.front = back;
            v.bgAlpha = bgAlpha;
        }
        v.postInvalidateOnAnimation();
    }

    public void introHide() {
        runOnUiThread(() -> {
            try {
                if (introDialog != null) introDialog.dismiss();
            } catch (Exception ignored) {
            }
            introDialog = null;
            introView = null;
        });
    }

    // a stage's name: capitals, letter-spaced, white on nothing; the coverage (alpha) of each pixel, w x h
    public byte[] introCaption(String text, int w, int h, float sizePx, float spacingPx) {
        try {
            android.graphics.Bitmap b = android.graphics.Bitmap.createBitmap(w, h, android.graphics.Bitmap.Config.ALPHA_8);
            android.graphics.Canvas c = new android.graphics.Canvas(b);
            android.graphics.Paint p = new android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG);
            p.setColor(0xffffffff);
            p.setTextSize(sizePx);
            p.setTypeface(android.graphics.Typeface.create(android.graphics.Typeface.SANS_SERIF, android.graphics.Typeface.BOLD));
            p.setTextAlign(android.graphics.Paint.Align.CENTER);
            if (Build.VERSION.SDK_INT >= 21) p.setLetterSpacing(spacingPx / sizePx);
            android.graphics.Paint.FontMetrics fm = p.getFontMetrics();
            c.drawText(text.toUpperCase(java.util.Locale.ROOT), w * 0.5f, h * 0.5f - (fm.ascent + fm.descent) * 0.5f, p);
            int stride = b.getRowBytes();
            byte[] all = new byte[stride * h], out = new byte[w * h];
            b.copyPixelsToBuffer(java.nio.ByteBuffer.wrap(all));
            for (int y = 0; y < h; y++) System.arraycopy(all, y * stride, out, y * w, w);
            b.recycle();
            return out;
        } catch (Exception e) {
            return null;
        }
    }

    // --- Called from native code ------------------------------------------------------------------------------
    public String filesDir() { return getFilesDir().getAbsolutePath(); }
    public String cacheDirPath() { return getCacheDir().getAbsolutePath(); }

    public String documentsDir() {
        File base = getExternalFilesDir(null);
        if (base == null) base = getFilesDir();
        File d = new File(base, "Projetos");
        d.mkdirs();
        return d.getAbsolutePath();
    }

    // Mocap by video (MC1): whether the app may use the camera; asks the user when not (the next try sees the answer)
    public boolean cameraPermission(final boolean ask) {
        if (checkSelfPermission(android.Manifest.permission.CAMERA) == android.content.pm.PackageManager.PERMISSION_GRANTED)
            return true;
        if (ask) runOnUiThread(() -> requestPermissions(new String[] { android.Manifest.permission.CAMERA }, 7101));
        return false;
    }

    public String screenInches() {
        DisplayMetrics m = getResources().getDisplayMetrics();
        double w = m.widthPixels / (double) m.xdpi, h = m.heightPixels / (double) m.ydpi;
        return String.valueOf(Math.sqrt(w * w + h * h));
    }

    public void showKeyboard(final boolean show) {
        runOnUiThread(() -> {
            InputMethodManager imm = (InputMethodManager) getSystemService(Context.INPUT_METHOD_SERVICE);
            if (imm == null) return;
            if (show) {
                sink.requestFocus();
                imm.showSoftInput(sink, 0);
            } else {
                imm.hideSoftInputFromWindow(sink.getWindowToken(), 0);
                immersive();
            }
        });
    }

    // --- HTTP for the native side (src/net_http.c on Android: the reports, the suggestions and the updater) -------------
    // Called on the native worker threads (attached to the VM). Follows redirects (GitHub's assets go to its storage);
    // the body goes to outPath (written as .part, then renamed) or comes back in bodyOut[0]. Returns the HTTP status,
    // 0 with errOut[0] when there was no answer. Progress goes to nativeHttpProgress(ctx, done, total) (false cancels).
    static native boolean nativeHttpProgress(long ctx, long done, long total);

    public int httpRequest(String method, String url, String headers, byte[] body, String outPath, int timeoutMs, long ctx,
                           byte[][] bodyOut, String[] errOut) {
        java.net.HttpURLConnection c = null;
        try {
            java.net.URL u = new java.net.URL(url);
            for (int redirects = 0;; redirects++) {
                c = (java.net.HttpURLConnection) u.openConnection();
                c.setConnectTimeout(timeoutMs);
                c.setReadTimeout(timeoutMs);
                c.setInstanceFollowRedirects(false);
                c.setRequestMethod(method);
                if (headers != null)
                    for (String line : headers.split("\r\n")) {
                        int k = line.indexOf(':');
                        if (k > 0) c.setRequestProperty(line.substring(0, k).trim(), line.substring(k + 1).trim());
                    }
                if (body != null && body.length > 0) {
                    c.setDoOutput(true);
                    c.setFixedLengthStreamingMode(body.length);
                    try (OutputStream os = c.getOutputStream()) {
                        os.write(body);
                    }
                }
                int code = c.getResponseCode();
                boolean redirect = code == 301 || code == 302 || code == 303 || code == 307 || code == 308;
                if (redirect && redirects < 10) {
                    String loc = c.getHeaderField("Location");
                    c.disconnect();
                    c = null;
                    if (loc == null) return code;
                    u = new java.net.URL(u, loc);
                    if (code == 303) {
                        method = "GET";
                        body = null;
                    }
                    continue;
                }
                InputStream in = code >= 400 ? c.getErrorStream() : c.getInputStream();
                long total = c.getContentLengthLong();
                byte[] buf = new byte[65536];
                long done = 0;
                if (outPath != null) {
                    File part = new File(outPath + ".part");
                    try (FileOutputStream fo = new FileOutputStream(part)) {
                        int n;
                        while (in != null && (n = in.read(buf)) > 0) {
                            fo.write(buf, 0, n);
                            done += n;
                            if (ctx != 0 && !nativeHttpProgress(ctx, done, total)) {
                                errOut[0] = "cancelado";
                                part.delete();
                                return 0;
                            }
                        }
                    }
                    File dst = new File(outPath);
                    dst.delete();
                    if (!part.renameTo(dst)) {
                        errOut[0] = "não foi possível gravar " + outPath;
                        return 0;
                    }
                    return code;
                }
                java.io.ByteArrayOutputStream bo = new java.io.ByteArrayOutputStream();
                int n;
                while (in != null && (n = in.read(buf)) > 0) {
                    bo.write(buf, 0, n);
                    done += n;
                    if (ctx != 0 && !nativeHttpProgress(ctx, done, total)) {
                        errOut[0] = "cancelado";
                        return 0;
                    }
                }
                bodyOut[0] = bo.toByteArray();
                return code;
            }
        } catch (Exception e) {
            errOut[0] = e.getClass().getSimpleName() + ": " + e.getMessage();
            return 0;
        } finally {
            if (c != null) c.disconnect();
        }
    }

    // --- The updater's signature check (src/tl_crypto.c tl_p256_verify on Android) -----------------------------------
    // ECDSA P-256 over the package's SHA-256: the public key X || Y and the signature r || s (CNG's raw format, as
    // tlender_updater --sign writes it), checked by the system's provider (NONEwithECDSA: the hash as it is). The curve
    // from its constants (FIPS 186-4), so no "EC" AlgorithmParameters is needed. Any thread.
    private static java.security.spec.ECParameterSpec s_p256;

    private static synchronized java.security.spec.ECParameterSpec p256() {
        if (s_p256 == null) {
            java.math.BigInteger p = new java.math.BigInteger("ffffffff00000001000000000000000000000000ffffffffffffffffffffffff", 16);
            java.math.BigInteger a = new java.math.BigInteger("ffffffff00000001000000000000000000000000fffffffffffffffffffffffc", 16);
            java.math.BigInteger b = new java.math.BigInteger("5ac635d8aa3a93e7b3ebbd55769886bc651d06b0cc53b0f63bce3c3e27d2604b", 16);
            java.math.BigInteger gx = new java.math.BigInteger("6b17d1f2e12c4247f8bce6e563a440f277037d812deb33a0f4a13945d898c296", 16);
            java.math.BigInteger gy = new java.math.BigInteger("4fe342e2fe1a7f9b8ee7eb4a7c0f9e162bce33576b315ececbb6406837bf51f5", 16);
            java.math.BigInteger n = new java.math.BigInteger("ffffffff00000000ffffffffffffffffbce6faada7179e84f3b9cac2fc632551", 16);
            java.security.spec.EllipticCurve curve = new java.security.spec.EllipticCurve(new java.security.spec.ECFieldFp(p), a, b);
            s_p256 = new java.security.spec.ECParameterSpec(curve, new java.security.spec.ECPoint(gx, gy), n, 1);
        }
        return s_p256;
    }

    // a DER INTEGER of 32 big-endian bytes: no leading zeros, a 0 in front when the top bit is set
    private static void derInt(java.io.ByteArrayOutputStream o, byte[] v, int at) {
        int i = at, end = at + 32;
        while (i < end - 1 && v[i] == 0) i++;
        boolean pad = (v[i] & 0x80) != 0;
        o.write(0x02);
        o.write(end - i + (pad ? 1 : 0));
        if (pad) o.write(0);
        o.write(v, i, end - i);
    }

    public boolean p256Verify(byte[] pub, byte[] hash, byte[] sig) {
        try {
            java.security.spec.ECPoint w = new java.security.spec.ECPoint(
                new java.math.BigInteger(1, java.util.Arrays.copyOfRange(pub, 0, 32)),
                new java.math.BigInteger(1, java.util.Arrays.copyOfRange(pub, 32, 64)));
            java.security.PublicKey key = java.security.KeyFactory.getInstance("EC").generatePublic(
                new java.security.spec.ECPublicKeySpec(w, p256()));
            java.io.ByteArrayOutputStream rs = new java.io.ByteArrayOutputStream();
            derInt(rs, sig, 0);
            derInt(rs, sig, 32);
            java.io.ByteArrayOutputStream der = new java.io.ByteArrayOutputStream();
            der.write(0x30);
            der.write(rs.size());
            der.write(rs.toByteArray(), 0, rs.size());
            java.security.Signature s = java.security.Signature.getInstance("NONEwithECDSA");
            s.initVerify(key);
            s.update(hash);
            return s.verify(der.toByteArray());
        } catch (Exception e) {
            android.util.Log.w("Tlender", "p256Verify: " + e);
            return false;
        }
    }

    // --- The updater's install (src/updater.c update_launch_installer on Android) ----------------------------------------
    // The downloaded, checked APK (under the cache) opened by the system's package installer through ApkProvider. Without
    // the "install unknown apps" permission the settings page opens first; installing again after allowing it works.
    public void installApk(final String path) {
        runOnUiThread(() -> {
            try {
                if (Build.VERSION.SDK_INT >= 26 && !getPackageManager().canRequestPackageInstalls()) {
                    startActivity(new Intent(android.provider.Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES,
                                             Uri.parse("package:" + getPackageName())));
                    return;
                }
                Uri uri = ApkProvider.uriFor(this, new File(path));
                if (uri == null) return;
                Intent i = new Intent(Intent.ACTION_VIEW);
                i.setDataAndType(uri, "application/vnd.android.package-archive");
                i.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_ACTIVITY_NEW_TASK);
                startActivity(i);
            } catch (Exception ignored) {
            }
        });
    }

    public boolean canInstallApks() {
        return Build.VERSION.SDK_INT < 26 || getPackageManager().canRequestPackageInstalls();
    }

    public void openUrl(final String url) {
        runOnUiThread(() -> {
            try {
                startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(url)));
            } catch (Exception ignored) {
            }
        });
    }

    public void setClipboard(final String text) {
        runOnUiThread(() -> {
            ClipboardManager cm = (ClipboardManager) getSystemService(Context.CLIPBOARD_SERVICE);
            if (cm != null) cm.setPrimaryClip(ClipData.newPlainText("Tlender", text));
        });
    }

    public String getClipboard() {
        ClipboardManager cm = (ClipboardManager) getSystemService(Context.CLIPBOARD_SERVICE);
        if (cm == null || !cm.hasPrimaryClip()) return "";
        ClipData c = cm.getPrimaryClip();
        if (c == null || c.getItemCount() == 0) return "";
        CharSequence t = c.getItemAt(0).coerceToText(this);
        return t == null ? "" : t.toString();
    }

    private static String mimeFor(String extensions) {
        String e = extensions == null ? "" : extensions.toLowerCase();
        if (e.equals("png")) return "image/png";
        if (e.equals("jpg") || e.equals("jpeg")) return "image/jpeg";
        if (e.equals("mp4")) return "video/mp4";
        return "application/octet-stream";
    }

    public void pickOpen(final int request, final String extensions, final boolean multiple) {
        runOnUiThread(() -> {
            pendingRequest = request;
            Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
            i.addCategory(Intent.CATEGORY_OPENABLE);
            i.setType("*/*");
            i.putExtra(Intent.EXTRA_ALLOW_MULTIPLE, multiple);
            try {
                startActivityForResult(i, REQ_OPEN);
            } catch (Exception ex) {
                nativeFilesPicked(request, new String[0]);
            }
        });
    }

    public void pickSave(final int request, final String suggested, final String extensions) {
        runOnUiThread(() -> {
            pendingRequest = request;
            pendingSaveName = suggested;
            String first = extensions == null ? "" : extensions.split(";")[0];
            Intent i = new Intent(Intent.ACTION_CREATE_DOCUMENT);
            i.addCategory(Intent.CATEGORY_OPENABLE);
            i.setType(mimeFor(first));
            i.putExtra(Intent.EXTRA_TITLE, suggested);
            try {
                startActivityForResult(i, REQ_SAVE);
            } catch (Exception ex) {
                nativeFilesPicked(request, new String[0]);
            }
        });
    }

    private String displayName(Uri uri) {
        String name = null;
        try (Cursor c = getContentResolver().query(uri, new String[] { OpenableColumns.DISPLAY_NAME }, null, null, null)) {
            if (c != null && c.moveToFirst()) name = c.getString(0);
        } catch (Exception ignored) {
        }
        if (name == null) name = uri.getLastPathSegment();
        if (name == null) name = "arquivo";
        return name.replace('/', '_').replace('\\', '_');
    }

    private static void copy(InputStream in, OutputStream out) throws Exception {
        byte[] buf = new byte[1 << 16];
        int n;
        while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        final int request = pendingRequest;
        if (resultCode != RESULT_OK || data == null) {
            nativeFilesPicked(request, new String[0]);
            return;
        }
        if (requestCode == REQ_OPEN) {
            final ArrayList<Uri> uris = new ArrayList<>();
            if (data.getClipData() != null) {
                for (int k = 0; k < data.getClipData().getItemCount(); k++) uris.add(data.getClipData().getItemAt(k).getUri());
            } else if (data.getData() != null) {
                uris.add(data.getData());
            }
            // the documents are copied into the cache: the app opens plain files (a .tlend next to its textures is
            // opened alone: the textures come from the documents folder or are packed)
            new Thread(() -> {
                File dir = new File(getCacheDir(), "abrir/" + System.currentTimeMillis());
                dir.mkdirs();
                ArrayList<String> paths = new ArrayList<>();
                for (Uri u : uris) {
                    File f = new File(dir, displayName(u));
                    try (InputStream in = getContentResolver().openInputStream(u); OutputStream out = new FileOutputStream(f)) {
                        if (in != null) {
                            copy(in, out);
                            paths.add(f.getAbsolutePath());
                        }
                    } catch (Exception ignored) {
                    }
                }
                nativeFilesPicked(request, paths.toArray(new String[0]));
            }).start();
        } else if (requestCode == REQ_SAVE) {
            final Uri target = data.getData();
            String name = target != null ? displayName(target) : pendingSaveName;
            final File dir = new File(getCacheDir(), "salvar");
            dir.mkdirs();
            final File temp = new File(dir, name);
            temp.delete();
            // each time the app finishes writing the file (or moves a temporary file over it), it goes to the document
            FileObserver old = exports.remove(temp.getAbsolutePath());
            if (old != null) old.stopWatching();
            FileObserver obs = new FileObserver(dir, FileObserver.CLOSE_WRITE | FileObserver.MOVED_TO) {
                @Override
                public void onEvent(int event, String path) {
                    if (path == null || !path.equals(temp.getName()) || target == null) return;
                    try (InputStream in = new FileInputStream(temp);
                         OutputStream out = getContentResolver().openOutputStream(target, "wt")) {
                        if (out != null) copy(in, out);
                    } catch (Exception ignored) {
                    }
                }
            };
            obs.startWatching();
            exports.put(temp.getAbsolutePath(), obs);
            nativeFilesPicked(request, new String[] { temp.getAbsolutePath() });
        }
    }
}
