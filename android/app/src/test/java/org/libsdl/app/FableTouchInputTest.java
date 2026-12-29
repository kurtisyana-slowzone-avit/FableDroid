package org.libsdl.app;

import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import org.junit.After;
import org.junit.Test;
import static org.junit.Assert.*;

public class FableTouchInputTest {

    private static final class JoyEvent {
        final int deviceId;
        final int axis;
        final float value;
        JoyEvent(int deviceId, int axis, float value) {
            this.deviceId = deviceId;
            this.axis = axis;
            this.value = value;
        }
    }

    private static final class PadEvent {
        final int deviceId;
        final int keycode;
        final boolean down;
        PadEvent(int deviceId, int keycode, boolean down) {
            this.deviceId = deviceId;
            this.keycode = keycode;
            this.down = down;
        }
    }

    private static final class FakeBackend implements FableTouchInput.Backend {
        int[] deviceIds = new int[0];
        final Map<Integer, Boolean> sdlJoysticks = new HashMap<>();
        final Map<Integer, FableTouchInput.DeviceInfo> devices = new HashMap<>();

        int getDeviceIdsCalls;
        int getDeviceCalls;
        int pollInputDevicesCalls;
        int nativeAddJoystickCalls;
        final List<JoyEvent> joyEvents = new ArrayList<>();
        final List<PadEvent> padEvents = new ArrayList<>();

        void resetCounters() {
            getDeviceIdsCalls = 0;
            getDeviceCalls = 0;
            pollInputDevicesCalls = 0;
            nativeAddJoystickCalls = 0;
            joyEvents.clear();
            padEvents.clear();
        }

        @Override public int[] getDeviceIds() {
            ++getDeviceIdsCalls;
            return deviceIds;
        }

        @Override public boolean isDeviceSDLJoystick(int deviceId) {
            return Boolean.TRUE.equals(sdlJoysticks.get(deviceId));
        }

        @Override public FableTouchInput.DeviceInfo getDevice(int deviceId) {
            ++getDeviceCalls;
            return devices.get(deviceId);
        }

        @Override public void pollInputDevices() {
            ++pollInputDevicesCalls;
        }

        @Override public void nativeAddJoystick(int deviceId, String name, String desc, int vendorId, int productId,
                int buttonMask, int naxes, int axisMask, int nhats, boolean canRumble,
                boolean hasRgbLed, boolean hasAccelerometer, boolean hasGyroscope) {
            ++nativeAddJoystickCalls;
        }

        @Override public void onNativePadDown(int deviceId, int keycode, int value) {
            padEvents.add(new PadEvent(deviceId, keycode, true));
        }

        @Override public void onNativePadUp(int deviceId, int keycode, int value) {
            padEvents.add(new PadEvent(deviceId, keycode, false));
        }

        @Override public void onNativeJoy(int deviceId, int axis, float value) {
            joyEvents.add(new JoyEvent(deviceId, axis, value));
        }
    }

    @After
    public void tearDown() {
        FableTouchInput.resetForTest(null);
    }

    @Test
    public void virtualControllerCachesSnapshotAndResetsTriggersOnlyOnce() {
        FakeBackend fake = new FakeBackend();
        FableTouchInput.resetForTest(fake);

        // First stick call resolves snapshot once, registers virtual joystick once,
        // emits two -1f trigger resets, and emits left-stick X/Y.
        FableTouchInput.stick(false, 0.5f, -0.25f);
        assertEquals(1, fake.getDeviceIdsCalls);
        assertEquals(0, fake.pollInputDevicesCalls);
        assertEquals(1, fake.nativeAddJoystickCalls);
        assertEquals(4, fake.joyEvents.size());
        assertEquals(FableTouchInput.VIRTUAL_ID, fake.joyEvents.get(0).deviceId);
        assertEquals(4, fake.joyEvents.get(0).axis);
        assertEquals(-1f, fake.joyEvents.get(0).value, 0f);
        assertEquals(5, fake.joyEvents.get(1).axis);
        assertEquals(-1f, fake.joyEvents.get(1).value, 0f);
        assertEquals(0, fake.joyEvents.get(2).axis);
        assertEquals(0.5f, fake.joyEvents.get(2).value, 0f);
        assertEquals(1, fake.joyEvents.get(3).axis);
        assertEquals(-0.25f, fake.joyEvents.get(3).value, 0f);

        // Steady-state calls must do zero device scans, zero pollInputDevices, and zero extra trigger resets.
        fake.resetCounters();
        for (int i = 0; i < 100; ++i) {
            FableTouchInput.stick(false, 0.1f, 0.2f);
            FableTouchInput.stick(true, -0.3f, 0.4f);
            FableTouchInput.button(KeyEvent.KEYCODE_BUTTON_A, true);
            FableTouchInput.button(KeyEvent.KEYCODE_BUTTON_A, false);
            FableTouchInput.trigger(false, true);
            FableTouchInput.trigger(false, false);
        }
        assertEquals(0, fake.getDeviceIdsCalls);
        assertEquals(0, fake.getDeviceCalls);
        assertEquals(0, fake.pollInputDevicesCalls);
        assertEquals(0, fake.nativeAddJoystickCalls);
        // Each iteration: 2 left stick + 2 right stick + 2 trigger = 6 joy events (no extra -1f resets).
        assertEquals(600, fake.joyEvents.size());
        assertEquals(200, fake.padEvents.size());
    }

    @Test
    public void physicalControllerCachesSortedAxisTableAndAvoidsPerEventScans() {
        FakeBackend fake = new FakeBackend();
        int padId = 7;
        // 12 motion ranges including unsorted axes, hats, duplicates, and non-joystick sources.
        List<FableTouchInput.AxisInfo> ranges = Arrays.asList(
            new FableTouchInput.AxisInfo(MotionEvent.AXIS_RZ, InputDevice.SOURCE_JOYSTICK),
            new FableTouchInput.AxisInfo(MotionEvent.AXIS_Y, InputDevice.SOURCE_JOYSTICK),
            new FableTouchInput.AxisInfo(MotionEvent.AXIS_HAT_X, InputDevice.SOURCE_JOYSTICK),
            new FableTouchInput.AxisInfo(MotionEvent.AXIS_GAS, InputDevice.SOURCE_JOYSTICK),
            new FableTouchInput.AxisInfo(MotionEvent.AXIS_X, InputDevice.SOURCE_JOYSTICK),
            new FableTouchInput.AxisInfo(MotionEvent.AXIS_X, InputDevice.SOURCE_JOYSTICK), // duplicate
            new FableTouchInput.AxisInfo(MotionEvent.AXIS_Z, InputDevice.SOURCE_JOYSTICK),
            new FableTouchInput.AxisInfo(MotionEvent.AXIS_BRAKE, InputDevice.SOURCE_JOYSTICK),
            new FableTouchInput.AxisInfo(MotionEvent.AXIS_HAT_Y, InputDevice.SOURCE_JOYSTICK),
            new FableTouchInput.AxisInfo(MotionEvent.AXIS_RX, InputDevice.SOURCE_JOYSTICK),
            new FableTouchInput.AxisInfo(MotionEvent.AXIS_RY, InputDevice.SOURCE_JOYSTICK),
            new FableTouchInput.AxisInfo(MotionEvent.AXIS_PRESSURE, InputDevice.SOURCE_TOUCHSCREEN) // non-joystick
        );
        // Expected SDL axis order after RangeComparator:
        // 0: AXIS_X (0)
        // 1: AXIS_Y (1)
        // 2: AXIS_RX (12)
        // 3: AXIS_RY (13)
        // 4: AXIS_Z (11 -> sorted between RY and RZ)
        // 5: AXIS_RZ (14)
        // 6: AXIS_BRAKE (23 -> swapped with GAS=22, so comes first)
        // 7: AXIS_GAS (22 -> swapped with BRAKE=23, so comes second)
        fake.deviceIds = new int[] { padId };
        fake.sdlJoysticks.put(padId, true);
        fake.devices.put(padId, new FableTouchInput.DeviceInfo(
            false, true, false, false, ranges));
        FableTouchInput.resetForTest(fake);

        FableTouchInput.stick(false, 0.75f, -0.5f);
        assertEquals(1, fake.getDeviceIdsCalls);
        assertEquals(1, fake.getDeviceCalls);
        assertEquals(1, fake.pollInputDevicesCalls);
        assertEquals(0, fake.nativeAddJoystickCalls);
        assertEquals(2, fake.joyEvents.size());
        assertEquals(padId, fake.joyEvents.get(0).deviceId);
        assertEquals(0, fake.joyEvents.get(0).axis); // AXIS_X
        assertEquals(1, fake.joyEvents.get(1).axis); // AXIS_Y

        fake.resetCounters();
        FableTouchInput.stick(true, 0.25f, -0.75f);
        FableTouchInput.trigger(false, true);  // falls back to AXIS_BRAKE -> index 6
        FableTouchInput.trigger(true, true);   // falls back to AXIS_GAS -> index 7
        FableTouchInput.button(KeyEvent.KEYCODE_BUTTON_B, true);

        assertEquals(0, fake.getDeviceIdsCalls);
        assertEquals(0, fake.getDeviceCalls);
        assertEquals(0, fake.pollInputDevicesCalls);
        assertEquals(4, fake.joyEvents.size());
        assertEquals(2, fake.joyEvents.get(0).axis); // AXIS_RX
        assertEquals(3, fake.joyEvents.get(1).axis); // AXIS_RY
        assertEquals(6, fake.joyEvents.get(2).axis); // AXIS_BRAKE
        assertEquals(1f, fake.joyEvents.get(2).value, 0f);
        assertEquals(7, fake.joyEvents.get(3).axis); // AXIS_GAS
        assertEquals(1f, fake.joyEvents.get(3).value, 0f);
        assertEquals(1, fake.padEvents.size());
        assertEquals(padId, fake.padEvents.get(0).deviceId);
    }

    @Test
    public void physicalControllerRightStickFallsBackToZAndRz() {
        FakeBackend fake = new FakeBackend();
        int padId = 12;
        List<FableTouchInput.AxisInfo> ranges = Arrays.asList(
            new FableTouchInput.AxisInfo(MotionEvent.AXIS_X, InputDevice.SOURCE_JOYSTICK),
            new FableTouchInput.AxisInfo(MotionEvent.AXIS_Y, InputDevice.SOURCE_JOYSTICK),
            new FableTouchInput.AxisInfo(MotionEvent.AXIS_Z, InputDevice.SOURCE_JOYSTICK),
            new FableTouchInput.AxisInfo(MotionEvent.AXIS_RZ, InputDevice.SOURCE_JOYSTICK)
        );
        fake.deviceIds = new int[] { padId };
        fake.sdlJoysticks.put(padId, true);
        fake.devices.put(padId, new FableTouchInput.DeviceInfo(false, false, true, true, ranges));
        FableTouchInput.resetForTest(fake);

        FableTouchInput.stick(true, 0.5f, -0.5f);
        assertEquals(2, fake.joyEvents.size());
        assertEquals(2, fake.joyEvents.get(0).axis); // AXIS_Z
        assertEquals(3, fake.joyEvents.get(1).axis); // AXIS_RZ
    }

    @Test
    public void hotPlugInvalidationSwitchesBetweenVirtualAndPhysicalControllers() {
        FakeBackend fake = new FakeBackend();
        FableTouchInput.resetForTest(fake);

        // Start with no physical controller -> cachedNonVirtualControllerId() must not register virtual pad.
        assertEquals(-1, FableTouchInput.cachedNonVirtualControllerId());
        assertEquals(0, fake.nativeAddJoystickCalls);
        assertEquals(1, fake.getDeviceIdsCalls);
        // Second call uses cache.
        assertEquals(-1, FableTouchInput.cachedNonVirtualControllerId());
        assertEquals(1, fake.getDeviceIdsCalls);

        // Touch input lazily registers virtual pad.
        FableTouchInput.button(KeyEvent.KEYCODE_BUTTON_A, true);
        assertEquals(1, fake.nativeAddJoystickCalls);
        assertEquals(FableTouchInput.VIRTUAL_ID, fake.padEvents.get(0).deviceId);

        // Hot-plug a physical controller and invalidate cache.
        int padId = 42;
        fake.deviceIds = new int[] { padId };
        fake.sdlJoysticks.put(padId, true);
        fake.devices.put(padId, new FableTouchInput.DeviceInfo(
            false, true, true, true, Collections.singletonList(
                new FableTouchInput.AxisInfo(MotionEvent.AXIS_X, InputDevice.SOURCE_JOYSTICK))));
        fake.resetCounters();

        FableTouchInput.invalidateDeviceCache();
        assertEquals(padId, FableTouchInput.cachedNonVirtualControllerId());
        assertEquals(1, fake.getDeviceIdsCalls);
        assertEquals(1, fake.pollInputDevicesCalls);

        FableTouchInput.button(KeyEvent.KEYCODE_BUTTON_X, true);
        assertEquals(padId, fake.padEvents.get(0).deviceId);
        // Still cached: no additional scans.
        assertEquals(1, fake.getDeviceIdsCalls);
        assertEquals(1, fake.pollInputDevicesCalls);

        // Unplug physical controller and invalidate cache -> routes back to VIRTUAL_ID without re-adding it.
        fake.deviceIds = new int[0];
        fake.sdlJoysticks.clear();
        fake.devices.clear();
        fake.resetCounters();

        FableTouchInput.invalidateDeviceCache();
        FableTouchInput.button(KeyEvent.KEYCODE_BUTTON_Y, true);
        assertEquals(1, fake.getDeviceIdsCalls);
        assertEquals(0, fake.nativeAddJoystickCalls);
        assertEquals(FableTouchInput.VIRTUAL_ID, fake.padEvents.get(0).deviceId);
    }

    @Test
    public void microbenchmarkTenThousandStickUpdatesStayFastWithZeroScans() {
        FakeBackend fake = new FakeBackend();
        int padId = 9;
        List<FableTouchInput.AxisInfo> ranges = Arrays.asList(
            new FableTouchInput.AxisInfo(MotionEvent.AXIS_X, InputDevice.SOURCE_JOYSTICK),
            new FableTouchInput.AxisInfo(MotionEvent.AXIS_Y, InputDevice.SOURCE_JOYSTICK),
            new FableTouchInput.AxisInfo(MotionEvent.AXIS_RX, InputDevice.SOURCE_JOYSTICK),
            new FableTouchInput.AxisInfo(MotionEvent.AXIS_RY, InputDevice.SOURCE_JOYSTICK),
            new FableTouchInput.AxisInfo(MotionEvent.AXIS_LTRIGGER, InputDevice.SOURCE_JOYSTICK),
            new FableTouchInput.AxisInfo(MotionEvent.AXIS_RTRIGGER, InputDevice.SOURCE_JOYSTICK)
        );
        fake.deviceIds = new int[] { padId };
        fake.sdlJoysticks.put(padId, true);
        fake.devices.put(padId, new FableTouchInput.DeviceInfo(false, true, true, true, ranges));
        FableTouchInput.resetForTest(fake);

        // Prime cache.
        FableTouchInput.stick(false, 0f, 0f);
        fake.resetCounters();

        final int iterations = 10_000;
        long startNs = System.nanoTime();
        for (int i = 0; i < iterations; ++i) {
            float v = (i & 1) == 0 ? 0.5f : -0.5f;
            FableTouchInput.stick((i & 2) != 0, v, -v);
        }
        long elapsedNs = System.nanoTime() - startNs;

        assertEquals(0, fake.getDeviceIdsCalls);
        assertEquals(0, fake.getDeviceCalls);
        assertEquals(0, fake.pollInputDevicesCalls);
        assertEquals(iterations * 2, fake.joyEvents.size());
        // Average per-event dispatch time should be well under 0.1 ms (100,000 ns).
        double avgNs = (double) elapsedNs / iterations;
        assertTrue("Expected avg dispatch < 100,000 ns, was " + avgNs + " ns", avgNs < 100_000.0);
    }
}
