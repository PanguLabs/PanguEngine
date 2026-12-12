package org.panguengine.presentationcheck;

import android.app.NativeActivity;
import android.content.Intent;
import android.content.pm.ApplicationInfo;
import android.graphics.Bitmap;
import android.os.Handler;
import android.os.Looper;
import android.os.Process;
import android.util.Log;
import android.view.PixelCopy;
import android.view.SurfaceHolder;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;

public final class PresentationProbeActivity extends NativeActivity {
    private static final String ACTION = "org.panguengine.presentationcheck.CAPTURE";
    private static final String TAG = "PanguPresentationProbe";
    private final Handler mainHandler = new Handler(Looper.getMainLooper());
    private SurfaceHolder activeHolder;
    private int generation;
    private int surfaceVersion;
    private int width;
    private int height;
    private File lastCapture;

    @Override public void surfaceCreated(SurfaceHolder holder) {
        super.surfaceCreated(holder);
        activeHolder = holder;
        ++generation;
        ++surfaceVersion;
    }

    @Override public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
        super.surfaceChanged(holder, format, width, height);
        if (holder == activeHolder) {
            this.width = width;
            this.height = height;
            ++surfaceVersion;
        }
    }

    @Override public void surfaceDestroyed(SurfaceHolder holder) {
        if (holder == activeHolder) {
            activeHolder = null;
            width = 0;
            height = 0;
            ++surfaceVersion;
        }
        super.surfaceDestroyed(holder);
    }

    @Override protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        if (!ACTION.equals(intent.getAction()) ||
                (getApplicationInfo().flags & ApplicationInfo.FLAG_DEBUGGABLE) == 0) {
            return;
        }
        String nonce = intent.getStringExtra("capture");
        if (nonce == null || !nonce.matches("[0-9a-f]{32}")) {
            return;
        }
        SurfaceHolder holder = activeHolder;
        if (holder == null || width <= 0 || height <= 0 || !holder.getSurface().isValid()) {
            report(nonce, "no-surface", 0, 0);
            return;
        }
        int version = surfaceVersion;
        Bitmap image = Bitmap.createBitmap(width, height, Bitmap.Config.ARGB_8888);
        try {
            PixelCopy.request(holder.getSurface(), image, result -> {
                try {
                    if (version != surfaceVersion || holder != activeHolder) {
                        report(nonce, "retired", 0, 0);
                    } else if (result != PixelCopy.SUCCESS) {
                        report(nonce, "copy-" + result, 0, 0);
                    } else {
                        save(nonce, image);
                    }
                } finally {
                    image.recycle();
                }
            }, mainHandler);
        } catch (IllegalArgumentException failure) {
            image.recycle();
            report(nonce, "invalid-surface", 0, 0);
        }
    }

    private void save(String nonce, Bitmap image) {
        File output = new File(getFilesDir(), "pangu-frame-" + nonce + ".png");
        try (FileOutputStream stream = new FileOutputStream(output)) {
            if (!image.compress(Bitmap.CompressFormat.PNG, 100, stream)) {
                throw new IOException("PNG encoding failed");
            }
        } catch (IOException failure) {
            output.delete();
            report(nonce, "write-failed", 0, 0);
            return;
        }
        if (lastCapture != null) {
            lastCapture.delete();
        }
        lastCapture = output;
        report(nonce, "ok", image.getWidth(), image.getHeight());
    }

    private void report(String nonce, String status, int width, int height) {
        Log.i(TAG, "capture=" + nonce + " status=" + status + " pid=" + Process.myPid() +
                " generation=" + generation + " width=" + width + " height=" + height);
    }
}
