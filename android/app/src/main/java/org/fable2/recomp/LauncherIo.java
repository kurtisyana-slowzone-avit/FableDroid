package org.fable2.recomp;

import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * Shared serialized background executor for launcher and driver disk I/O and GPU probing.
 * Using a single queue guarantees launch config writes never race with concurrent reads.
 */
final class LauncherIo {
    private static final ExecutorService EXECUTOR = Executors.newSingleThreadExecutor(r -> {
        Thread t = new Thread(r, "LauncherIo");
        t.setDaemon(true);
        return t;
    });

    private LauncherIo() {}

    static ExecutorService executor() {
        return EXECUTOR;
    }
}
