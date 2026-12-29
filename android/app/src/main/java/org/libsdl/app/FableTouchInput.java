package org.libsdl.app;

import android.view.InputDevice;
import android.view.MotionEvent;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashSet;
import java.util.List;

/**
 * Shares SDL's existing handheld controller instead of creating player two.
 * Phones without one (e.g. OnePlus Open) get a virtual pad registered
 * straight with SDL's Android joystick driver; it isn't an InputDevice, so
 * SDLJoystickHandler's hot-plug poll never sees or removes it.
 */
public final class FableTouchInput {
    // Far above real InputDevice ids. Axes: 0 LX, 1 LY, 2 RX, 3 RY, 4 LT,
    // 5 RT, matching SDL's generated Android mapping for axis_mask 0x3f.
    static final int VIRTUAL_ID = 0x0F2B7001;
    private static final int FAST_AXIS_TABLE_SIZE = 64;
    private static final int[] VIRTUAL_AXES = {
        MotionEvent.AXIS_X, MotionEvent.AXIS_Y, MotionEvent.AXIS_RX, MotionEvent.AXIS_RY,
        MotionEvent.AXIS_LTRIGGER, MotionEvent.AXIS_RTRIGGER };

    private static final Object LOCK = new Object();
    private static volatile boolean virtualAdded;
    private static final boolean[] triggerHeld = new boolean[2];
    private static volatile ControllerSnapshot cachedSnapshot;
    private static volatile Backend backend = new AndroidBackend();

    static final class AxisInfo {
        final int axis;
        final int source;
        AxisInfo(int axis, int source) {
            this.axis = axis;
            this.source = source;
        }
    }

    static final class DeviceInfo {
        final boolean virtual;
        final boolean hasRxRy;
        final boolean hasLTrigger;
        final boolean hasRTrigger;
        final List<AxisInfo> motionRanges;

        DeviceInfo(boolean virtual, boolean hasRxRy, boolean hasLTrigger, boolean hasRTrigger,
                List<AxisInfo> motionRanges) {
            this.virtual = virtual;
            this.hasRxRy = hasRxRy;
            this.hasLTrigger = hasLTrigger;
            this.hasRTrigger = hasRTrigger;
            this.motionRanges = motionRanges;
        }
    }

    interface Backend {
        int[] getDeviceIds();
        boolean isDeviceSDLJoystick(int deviceId);
        DeviceInfo getDevice(int deviceId);
        void pollInputDevices();
        void nativeAddJoystick(int deviceId, String name, String desc, int vendorId, int productId,
            int buttonMask, int naxes, int axisMask, int nhats, boolean canRumble,
            boolean hasRgbLed, boolean hasAccelerometer, boolean hasGyroscope);
        void onNativePadDown(int deviceId, int keycode, int value);
        void onNativePadUp(int deviceId, int keycode, int value);
        void onNativeJoy(int deviceId, int axis, float value);
    }

    private static final class AndroidBackend implements Backend {
        @Override public int[] getDeviceIds() { return InputDevice.getDeviceIds(); }
        @Override public boolean isDeviceSDLJoystick(int deviceId) { return SDLControllerManager.isDeviceSDLJoystick(deviceId); }
        @Override public DeviceInfo getDevice(int deviceId) {
            InputDevice pad = InputDevice.getDevice(deviceId);
            if (pad == null) return null;
            boolean hasRxRy = pad.getMotionRange(MotionEvent.AXIS_RX, InputDevice.SOURCE_JOYSTICK) != null
                && pad.getMotionRange(MotionEvent.AXIS_RY, InputDevice.SOURCE_JOYSTICK) != null;
            boolean hasLTrigger = pad.getMotionRange(MotionEvent.AXIS_LTRIGGER, InputDevice.SOURCE_JOYSTICK) != null;
            boolean hasRTrigger = pad.getMotionRange(MotionEvent.AXIS_RTRIGGER, InputDevice.SOURCE_JOYSTICK) != null;
            List<InputDevice.MotionRange> rawRanges = pad.getMotionRanges();
            List<AxisInfo> ranges = new ArrayList<>(rawRanges.size());
            for (InputDevice.MotionRange range : rawRanges) {
                ranges.add(new AxisInfo(range.getAxis(), range.getSource()));
            }
            return new DeviceInfo(pad.isVirtual(), hasRxRy, hasLTrigger, hasRTrigger, ranges);
        }
        @Override public void pollInputDevices() { SDLControllerManager.pollInputDevices(); }
        @Override public void nativeAddJoystick(int deviceId, String name, String desc, int vendorId, int productId,
                int buttonMask, int naxes, int axisMask, int nhats, boolean canRumble,
                boolean hasRgbLed, boolean hasAccelerometer, boolean hasGyroscope) {
            SDLControllerManager.nativeAddJoystick(deviceId, name, desc, vendorId, productId,
                buttonMask, naxes, axisMask, nhats, canRumble, hasRgbLed, hasAccelerometer, hasGyroscope);
        }
        @Override public void onNativePadDown(int deviceId, int keycode, int value) {
            SDLControllerManager.onNativePadDown(deviceId, keycode, value);
        }
        @Override public void onNativePadUp(int deviceId, int keycode, int value) {
            SDLControllerManager.onNativePadUp(deviceId, keycode, value);
        }
        @Override public void onNativeJoy(int deviceId, int axis, float value) {
            SDLControllerManager.onNativeJoy(deviceId, axis, value);
        }
    }

    private static final class ControllerSnapshot {
        final int physicalDeviceId;
        final int nonVirtualDeviceId;
        final int rightStickXAxis;
        final int rightStickYAxis;
        final int leftTriggerAxis;
        final int rightTriggerAxis;
        final int[] axisToSdlIndex;
        final int[] extraAxes;
        final int[] extraIndices;

        ControllerSnapshot(int physicalDeviceId, int nonVirtualDeviceId,
                int rightStickXAxis, int rightStickYAxis,
                int leftTriggerAxis, int rightTriggerAxis,
                int[] axisToSdlIndex, int[] extraAxes, int[] extraIndices) {
            this.physicalDeviceId = physicalDeviceId;
            this.nonVirtualDeviceId = nonVirtualDeviceId;
            this.rightStickXAxis = rightStickXAxis;
            this.rightStickYAxis = rightStickYAxis;
            this.leftTriggerAxis = leftTriggerAxis;
            this.rightTriggerAxis = rightTriggerAxis;
            this.axisToSdlIndex = axisToSdlIndex;
            this.extraAxes = extraAxes;
            this.extraIndices = extraIndices;
        }

        int sdlAxisIndex(int androidAxis) {
            if (androidAxis >= 0 && androidAxis < axisToSdlIndex.length) {
                return axisToSdlIndex[androidAxis];
            }
            if (extraAxes != null) {
                for (int i = 0; i < extraAxes.length; ++i) {
                    if (extraAxes[i] == androidAxis) return extraIndices[i];
                }
            }
            return -1;
        }
    }

    private static final ControllerSnapshot VIRTUAL_SNAPSHOT = buildVirtualSnapshot();

    private static ControllerSnapshot buildVirtualSnapshot() {
        int[] table = new int[FAST_AXIS_TABLE_SIZE];
        Arrays.fill(table, -1);
        for (int i = 0; i < VIRTUAL_AXES.length; ++i) {
            table[VIRTUAL_AXES[i]] = i;
        }
        return new ControllerSnapshot(
            VIRTUAL_ID, -1,
            MotionEvent.AXIS_RX, MotionEvent.AXIS_RY,
            MotionEvent.AXIS_LTRIGGER, MotionEvent.AXIS_RTRIGGER,
            table, null, null);
    }

    /** Matches SDLJoystickHandler.RangeComparator ordering without touching upstream SDL code. */
    static int compareAxes(int arg0Axis, int arg1Axis) {
        if (arg0Axis == MotionEvent.AXIS_GAS) {
            arg0Axis = MotionEvent.AXIS_BRAKE;
        } else if (arg0Axis == MotionEvent.AXIS_BRAKE) {
            arg0Axis = MotionEvent.AXIS_GAS;
        }
        if (arg1Axis == MotionEvent.AXIS_GAS) {
            arg1Axis = MotionEvent.AXIS_BRAKE;
        } else if (arg1Axis == MotionEvent.AXIS_BRAKE) {
            arg1Axis = MotionEvent.AXIS_GAS;
        }

        if (arg0Axis == MotionEvent.AXIS_Z) {
            arg0Axis = MotionEvent.AXIS_RZ - 1;
        } else if (arg0Axis > MotionEvent.AXIS_Z && arg0Axis < MotionEvent.AXIS_RZ) {
            --arg0Axis;
        }
        if (arg1Axis == MotionEvent.AXIS_Z) {
            arg1Axis = MotionEvent.AXIS_RZ - 1;
        } else if (arg1Axis > MotionEvent.AXIS_Z && arg1Axis < MotionEvent.AXIS_RZ) {
            --arg1Axis;
        }

        return arg0Axis - arg1Axis;
    }

    private static ControllerSnapshot buildPhysicalSnapshot(int deviceId, int nonVirtualDeviceId, DeviceInfo pad) {
        int[] table = new int[FAST_AXIS_TABLE_SIZE];
        Arrays.fill(table, -1);
        int[] extraAxes = null;
        int[] extraIndices = null;
        int extraCount = 0;

        if (pad != null && pad.motionRanges != null) {
            ArrayList<AxisInfo> ranges = new ArrayList<>(pad.motionRanges);
            ranges.sort((a, b) -> compareAxes(a.axis, b.axis));
            HashSet<Integer> seen = new HashSet<>();
            int index = 0;
            for (AxisInfo range : ranges) {
                int axis = range.axis;
                if ((range.source & InputDevice.SOURCE_CLASS_JOYSTICK) == 0
                        || !seen.add(axis)
                        || axis == MotionEvent.AXIS_HAT_X
                        || axis == MotionEvent.AXIS_HAT_Y) {
                    continue;
                }
                if (axis >= 0 && axis < table.length) {
                    table[axis] = index;
                } else {
                    if (extraAxes == null) {
                        extraAxes = new int[4];
                        extraIndices = new int[4];
                    } else if (extraCount == extraAxes.length) {
                        extraAxes = Arrays.copyOf(extraAxes, extraAxes.length * 2);
                        extraIndices = Arrays.copyOf(extraIndices, extraIndices.length * 2);
                    }
                    extraAxes[extraCount] = axis;
                    extraIndices[extraCount] = index;
                    ++extraCount;
                }
                ++index;
            }
        }
        if (extraAxes != null && extraCount < extraAxes.length) {
            extraAxes = Arrays.copyOf(extraAxes, extraCount);
            extraIndices = Arrays.copyOf(extraIndices, extraCount);
        }

        boolean rx = pad == null || pad.hasRxRy;
        int leftTrigger = (pad == null || pad.hasLTrigger) ? MotionEvent.AXIS_LTRIGGER : MotionEvent.AXIS_BRAKE;
        int rightTrigger = (pad == null || pad.hasRTrigger) ? MotionEvent.AXIS_RTRIGGER : MotionEvent.AXIS_GAS;

        return new ControllerSnapshot(
            deviceId, nonVirtualDeviceId,
            rx ? MotionEvent.AXIS_RX : MotionEvent.AXIS_Z,
            rx ? MotionEvent.AXIS_RY : MotionEvent.AXIS_RZ,
            leftTrigger, rightTrigger,
            table, extraAxes, extraIndices);
    }

    public static void invalidateDeviceCache() {
        cachedSnapshot = null;
    }

    /** Returns the cached non-virtual SDL joystick device ID, or -1 if none is connected. */
    public static int cachedNonVirtualControllerId() {
        return resolveSnapshot().nonVirtualDeviceId;
    }

    private static ControllerSnapshot resolveSnapshot() {
        ControllerSnapshot snapshot = cachedSnapshot;
        if (snapshot != null) return snapshot;
        synchronized (LOCK) {
            snapshot = cachedSnapshot;
            if (snapshot != null) return snapshot;

            Backend b = backend;
            int activeId = -1;
            DeviceInfo activeDevice = null;
            int nonVirtualId = -1;

            int[] deviceIds = b.getDeviceIds();
            if (deviceIds != null) {
                for (int id : deviceIds) {
                    if (!b.isDeviceSDLJoystick(id)) continue;
                    DeviceInfo info = b.getDevice(id);
                    if (activeId < 0) {
                        activeId = id;
                        activeDevice = info;
                    }
                    if (nonVirtualId < 0 && info != null && !info.virtual) {
                        nonVirtualId = id;
                    }
                    if (activeId >= 0 && nonVirtualId >= 0) break;
                }
            }

            if (activeId >= 0) {
                b.pollInputDevices();
                snapshot = buildPhysicalSnapshot(activeId, nonVirtualId, activeDevice);
            } else {
                snapshot = new ControllerSnapshot(
                    -1, -1,
                    MotionEvent.AXIS_RX, MotionEvent.AXIS_RY,
                    MotionEvent.AXIS_LTRIGGER, MotionEvent.AXIS_RTRIGGER,
                    VIRTUAL_SNAPSHOT.axisToSdlIndex, null, null);
            }
            cachedSnapshot = snapshot;
            return snapshot;
        }
    }

    private static ControllerSnapshot activeSnapshot() {
        ControllerSnapshot snapshot = resolveSnapshot();
        if (snapshot.physicalDeviceId >= 0) return snapshot;
        ensureVirtualAdded();
        return VIRTUAL_SNAPSHOT;
    }

    private static void ensureVirtualAdded() {
        if (virtualAdded) return;
        synchronized (LOCK) {
            if (virtualAdded) return;
            Backend b = backend;
            // Buttons 0..14: A B X Y Back Guide Start L3 R3 LB RB Up Down Left Right.
            b.nativeAddJoystick(VIRTUAL_ID, "Fable Touch Controller",
                "fable2-touch-controller", 0, 0, 0x7fff, 6, 0x3f, 0,
                false, false, false, false);
            virtualAdded = true;
            // Triggers rest at -1; SDL starts axes at 0, which reads as half-pulled.
            for (int t = 0; t < 2; ++t) {
                if (!triggerHeld[t]) b.onNativeJoy(VIRTUAL_ID, 4 + t, -1f);
            }
        }
    }

    public static void button(int keycode, boolean down) {
        ControllerSnapshot snapshot = activeSnapshot();
        int id = snapshot.physicalDeviceId;
        if (id < 0) return;
        Backend b = backend;
        if (down) b.onNativePadDown(id, keycode, 0);
        else b.onNativePadUp(id, keycode, 0);
    }

    private static void axis(ControllerSnapshot snapshot, int androidAxis, float value) {
        int index = snapshot.sdlAxisIndex(androidAxis);
        if (index < 0) return;
        backend.onNativeJoy(snapshot.physicalDeviceId, index, Math.max(-1f, Math.min(1f, value)));
    }

    public static void stick(boolean right, float x, float y) {
        ControllerSnapshot snapshot = activeSnapshot();
        if (snapshot.physicalDeviceId < 0) return;
        axis(snapshot, right ? snapshot.rightStickXAxis : MotionEvent.AXIS_X, x);
        axis(snapshot, right ? snapshot.rightStickYAxis : MotionEvent.AXIS_Y, y);
    }

    public static void trigger(boolean right, boolean down) {
        triggerHeld[right ? 1 : 0] = down;
        ControllerSnapshot snapshot = activeSnapshot();
        if (snapshot.physicalDeviceId < 0) return;
        axis(snapshot, right ? snapshot.rightTriggerAxis : snapshot.leftTriggerAxis, down ? 1f : -1f);
    }

    /** Test-only hook to inject a fake backend and reset cached state. */
    static void resetForTest(Backend testBackend) {
        synchronized (LOCK) {
            backend = testBackend != null ? testBackend : new AndroidBackend();
            cachedSnapshot = null;
            virtualAdded = false;
            triggerHeld[0] = false;
            triggerHeld[1] = false;
        }
    }
}
