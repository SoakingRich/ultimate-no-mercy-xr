package org.libsdl.app;

// (the Touch controllers come through OpenXR, from native code: no other pads are looked for)
public class SDLControllerManager {
    public static native int nativeSetupJNI();
    public static native int nativeAddJoystick(int id, String name, String desc, int vendor, int product, boolean accelerometer, int buttons, int axes, int axisMask, int hats, int balls);
    public static native int nativeRemoveJoystick(int id);
    public static native int nativeAddHaptic(int id, String name);
    public static native int nativeRemoveHaptic(int id);
    public static native int onNativePadDown(int id, int key);
    public static native int onNativePadUp(int id, int key);
    public static native void onNativeJoy(int id, int axis, float value);
    public static native void onNativeHat(int id, int hat, int x, int y);
    public static void pollInputDevices() { }
    public static void pollHapticDevices() { }
    public static void hapticRun(int id, float intensity, int length) { }
    public static void hapticStop(int id) { }
}
