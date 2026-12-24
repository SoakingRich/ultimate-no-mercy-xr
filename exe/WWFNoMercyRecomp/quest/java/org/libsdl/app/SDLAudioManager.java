package org.libsdl.app;

// (the sound goes out through AAudio, from native code: nothing here plays anything)
public class SDLAudioManager {
    public static native int nativeSetupJNI();
    public static native void addAudioDevice(boolean capture, int id);
    public static native void removeAudioDevice(boolean capture, int id);
    public static int[] getAudioOutputDevices() { return new int[0]; }
    public static int[] getAudioInputDevices() { return new int[0]; }
    public static int[] audioOpen(int rate, int format, int channels, int frames, int device) { return null; }
    public static void audioWriteByteBuffer(byte[] b) { }
    public static void audioWriteShortBuffer(short[] b) { }
    public static void audioWriteFloatBuffer(float[] b) { }
    public static void audioClose() { }
    public static int[] captureOpen(int rate, int format, int channels, int frames, int device) { return null; }
    public static int captureReadByteBuffer(byte[] b, boolean block) { return -1; }
    public static int captureReadShortBuffer(short[] b, boolean block) { return -1; }
    public static int captureReadFloatBuffer(float[] b, boolean block) { return -1; }
    public static void captureClose() { }
    public static void audioSetThreadPriority(boolean capture, int device) { }
}
