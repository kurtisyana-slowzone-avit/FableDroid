package org.fable2.recomp;

import android.view.KeyEvent;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.Executor;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.concurrent.atomic.AtomicReference;
import org.junit.After;
import org.junit.Test;
import static org.junit.Assert.*;

public class LauncherOptimizationTest {

    @After
    public void tearDown() {
        GpuDetector.resetForTest();
    }

    @Test
    public void gpuDetectorRendererAsyncProbesOffCallingThreadAndCachesResult() throws Exception {
        AtomicInteger probeCalls = new AtomicInteger();
        AtomicReference<String> probeThreadName = new AtomicReference<>();
        GpuDetector.setProbeForTest(() -> {
            probeCalls.incrementAndGet();
            probeThreadName.set(Thread.currentThread().getName());
            return "Adreno (TM) 740";
        });

        assertNull(GpuDetector.cachedRenderer());

        CountDownLatch latch = new CountDownLatch(1);
        AtomicReference<String> asyncResult = new AtomicReference<>();
        AtomicReference<Thread> callbackThread = new AtomicReference<>();
        Thread caller = Thread.currentThread();

        GpuDetector.rendererAsync(LauncherIo.executor(), renderer -> {
            asyncResult.set(renderer);
            callbackThread.set(Thread.currentThread());
            latch.countDown();
        });

        assertTrue("rendererAsync did not complete in time", latch.await(5, TimeUnit.SECONDS));
        assertEquals("Adreno (TM) 740", asyncResult.get());
        assertNotSame("Async probe must run off the calling thread", caller, callbackThread.get());
        assertEquals("GpuDetect", probeThreadName.get());
        assertEquals(1, probeCalls.get());
        assertEquals("Adreno (TM) 740", GpuDetector.cachedRenderer());

        // Subsequent rendererAsync must deliver the cached renderer immediately without using the executor.
        AtomicInteger executorCalls = new AtomicInteger();
        Executor countingExecutor = cmd -> {
            executorCalls.incrementAndGet();
            cmd.run();
        };
        AtomicReference<String> cachedResult = new AtomicReference<>();
        GpuDetector.rendererAsync(countingExecutor, cachedResult::set);
        assertEquals("Adreno (TM) 740", cachedResult.get());
        assertEquals(0, executorCalls.get());
        assertEquals(1, probeCalls.get());
    }

    @Test
    public void launcherIoSerializesTasksInOrderOffCallingThread() throws Exception {
        List<Integer> order = Collections.synchronizedList(new ArrayList<>());
        CountDownLatch done = new CountDownLatch(3);
        AtomicReference<String> workerThreadName = new AtomicReference<>();

        LauncherIo.executor().execute(() -> {
            workerThreadName.set(Thread.currentThread().getName());
            try { Thread.sleep(20); } catch (InterruptedException ignored) {}
            order.add(1);
            done.countDown();
        });
        LauncherIo.executor().execute(() -> {
            order.add(2);
            done.countDown();
        });
        LauncherIo.executor().execute(() -> {
            order.add(3);
            done.countDown();
        });

        assertTrue("LauncherIo tasks did not finish in time", done.await(5, TimeUnit.SECONDS));
        assertEquals("LauncherIo", workerThreadName.get());
        assertEquals(List.of(1, 2, 3), order);
    }

    @Test
    public void gameActivityMappedButtonShortCircuitsUnmappedKeys() {
        assertEquals(0, GameActivity.mappedButton(KeyEvent.KEYCODE_VOLUME_UP));
        assertEquals(0, GameActivity.mappedButton(KeyEvent.KEYCODE_VOLUME_DOWN));
        assertEquals(0, GameActivity.mappedButton(KeyEvent.KEYCODE_BACK));
        assertEquals(0, GameActivity.mappedButton(KeyEvent.KEYCODE_Z));
        assertEquals(0, GameActivity.mappedButton(KeyEvent.KEYCODE_MENU));

        assertEquals(KeyEvent.KEYCODE_BUTTON_A, GameActivity.mappedButton(KeyEvent.KEYCODE_ENTER));
        assertEquals(KeyEvent.KEYCODE_BUTTON_A, GameActivity.mappedButton(KeyEvent.KEYCODE_A));
        assertEquals(KeyEvent.KEYCODE_BUTTON_B, GameActivity.mappedButton(KeyEvent.KEYCODE_ESCAPE));
        assertEquals(KeyEvent.KEYCODE_BUTTON_B, GameActivity.mappedButton(KeyEvent.KEYCODE_B));
        assertEquals(KeyEvent.KEYCODE_BUTTON_X, GameActivity.mappedButton(KeyEvent.KEYCODE_X));
        assertEquals(KeyEvent.KEYCODE_BUTTON_Y, GameActivity.mappedButton(KeyEvent.KEYCODE_Y));
        assertEquals(KeyEvent.KEYCODE_BUTTON_START, GameActivity.mappedButton(KeyEvent.KEYCODE_SPACE));
        assertEquals(KeyEvent.KEYCODE_DPAD_UP, GameActivity.mappedButton(KeyEvent.KEYCODE_DPAD_UP));
        assertEquals(KeyEvent.KEYCODE_DPAD_DOWN, GameActivity.mappedButton(KeyEvent.KEYCODE_DPAD_DOWN));
        assertEquals(KeyEvent.KEYCODE_DPAD_LEFT, GameActivity.mappedButton(KeyEvent.KEYCODE_DPAD_LEFT));
        assertEquals(KeyEvent.KEYCODE_DPAD_RIGHT, GameActivity.mappedButton(KeyEvent.KEYCODE_DPAD_RIGHT));
    }
}
