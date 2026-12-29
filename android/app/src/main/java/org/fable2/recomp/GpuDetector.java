package org.fable2.recomp;

import android.opengl.*;
import android.util.Log;
import java.util.concurrent.Executor;
import java.util.function.Consumer;
import java.util.function.Supplier;

/** Queries the system GLES driver, before any custom Vulkan driver is loaded. */
final class GpuDetector {
    private static final Object PROBE_LOCK = new Object();
    private static volatile String cached;
    private static volatile Supplier<String> probeSupplier = GpuDetector::probe;

    /** Returns the cached renderer immediately if already probed, or null if not yet probed. */
    static String cachedRenderer() {
        return cached;
    }

    /**
     * Resolves the system GLES renderer asynchronously without blocking the calling thread.
     * If already cached, invokes callback immediately on the calling thread.
     */
    static void rendererAsync(Executor executor, Consumer<String> callback) {
        String value = cached;
        if (value != null) {
            callback.accept(value);
            return;
        }
        executor.execute(() -> callback.accept(renderer()));
    }

    static String renderer() {
        String value = cached;
        if (value != null) return value;
        synchronized (PROBE_LOCK) {
            value = cached;
            if (value != null) return value;
            // EGL state is thread-local. Never disturb SDL's or the UI's context.
            Supplier<String> supplier = probeSupplier;
            String[] result = { "" };
            Thread probe = new Thread(() -> {
                String detected = supplier.get();
                result[0] = detected == null ? "" : detected;
            }, "GpuDetect");
            probe.start();
            try { probe.join(); }
            catch (InterruptedException e) { Thread.currentThread().interrupt(); return ""; }
            cached = result[0];
            try {
                Log.i("FableGpu", "System renderer: " + (cached.isEmpty() ? "unknown" : cached));
            } catch (RuntimeException ignored) {
                // android.util.Log is stubbed in JVM unit tests.
            }
            return cached;
        }
    }

    static void setProbeForTest(Supplier<String> supplier) {
        synchronized (PROBE_LOCK) {
            cached = null;
            probeSupplier = supplier != null ? supplier : GpuDetector::probe;
        }
    }

    static void resetForTest() {
        setProbeForTest(null);
    }

    private static String probe() {
        EGLDisplay display = EGL14.eglGetDisplay(EGL14.EGL_DEFAULT_DISPLAY);
        if (display == EGL14.EGL_NO_DISPLAY) return "";
        EGLContext context = EGL14.EGL_NO_CONTEXT;
        EGLSurface surface = EGL14.EGL_NO_SURFACE;
        boolean initialized = false;
        try {
            int[] version = new int[2];
            if (!EGL14.eglInitialize(display, version, 0, version, 1)) return "";
            initialized = true;
            EGLConfig[] configs = new EGLConfig[1];
            int[] count = new int[1];
            int[] attributes = { EGL14.EGL_SURFACE_TYPE, EGL14.EGL_PBUFFER_BIT,
                EGL14.EGL_RENDERABLE_TYPE, EGL14.EGL_OPENGL_ES2_BIT, EGL14.EGL_NONE };
            if (!EGL14.eglChooseConfig(display, attributes, 0, configs, 0, 1, count, 0)
                    || count[0] == 0) return "";
            context = EGL14.eglCreateContext(display, configs[0], EGL14.EGL_NO_CONTEXT,
                new int[] { EGL14.EGL_CONTEXT_CLIENT_VERSION, 2, EGL14.EGL_NONE }, 0);
            if (context == EGL14.EGL_NO_CONTEXT) return "";
            surface = EGL14.eglCreatePbufferSurface(display, configs[0],
                new int[] { EGL14.EGL_WIDTH, 1, EGL14.EGL_HEIGHT, 1, EGL14.EGL_NONE }, 0);
            if (surface == EGL14.EGL_NO_SURFACE || !EGL14.eglMakeCurrent(display, surface, surface, context)) return "";
            String renderer = GLES20.glGetString(GLES20.GL_RENDERER);
            return renderer == null ? "" : renderer;
        } catch (RuntimeException e) {
            Log.w("FableGpu", "GPU detection failed; using System by default", e);
            return "";
        } finally {
            if (initialized) {
                EGL14.eglMakeCurrent(display, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_CONTEXT);
                if (surface != EGL14.EGL_NO_SURFACE) EGL14.eglDestroySurface(display, surface);
                if (context != EGL14.EGL_NO_CONTEXT) EGL14.eglDestroyContext(display, context);
                EGL14.eglTerminate(display);
            }
            EGL14.eglReleaseThread();
        }
    }
}
