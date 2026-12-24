// The Java half SDL's Android code asks for, for a program with no window, no touch and no keyboard: the picture goes to the headset
// through OpenXR, the pads come from it too, and the sound goes out through AAudio, all from native code. The names and signatures
// are the ones SDL 2's src/core/android/SDL_android.c looks up. It also unpacks the game's own files from the APK and starts the game.
package org.libsdl.app;

import android.app.Activity;
import android.content.Context;
import android.content.res.AssetManager;
import android.os.Bundle;
import android.util.DisplayMetrics;
import android.util.Log;
import android.view.Surface;
import android.view.WindowManager;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;

public class SDLActivity extends Activity {
    static SDLActivity self;
    static Thread game;

    public static native String nativeGetVersion();
    public static native int nativeSetupJNI();
    public static native int nativeRunMain(String library, String function, Object arguments);
    public static native void onNativeDropFile(String name);
    public static native void nativeSetScreenResolution(int w, int h, int dw, int dh, float rate);
    public static native void onNativeResize();
    public static native void onNativeSurfaceCreated();
    public static native void onNativeSurfaceChanged();
    public static native void onNativeSurfaceDestroyed();
    public static native void onNativeKeyDown(int key);
    public static native void onNativeKeyUp(int key);
    public static native boolean onNativeSoftReturnKey();
    public static native void onNativeKeyboardFocusLost();
    public static native void onNativeTouch(int device, int finger, int action, float x, float y, float p);
    public static native void onNativeMouse(int button, int action, float x, float y, boolean relative);
    public static native void onNativeAccel(float x, float y, float z);
    public static native void onNativeClipboardChanged();
    public static native void nativeLowMemory();
    public static native void onNativeLocaleChanged();
    public static native void nativeSendQuit();
    public static native void nativeQuit();
    public static native void nativePause();
    public static native void nativeResume();
    public static native void nativeFocusChanged(boolean focus);
    public static native String nativeGetHint(String name);
    public static native boolean nativeGetHintBoolean(String name, boolean otherwise);
    public static native void nativeSetenv(String name, String value);
    public static native void onNativeOrientationChanged(int orientation);
    public static native void nativeAddTouch(int device, String name);
    public static native void nativePermissionResult(int code, boolean result);

    public static String clipboardGetText() { return ""; }
    public static boolean clipboardHasText() { return false; }
    public static void clipboardSetText(String text) { }
    public static int createCustomCursor(int[] colors, int w, int h, int x, int y) { return 0; }
    public static void destroyCustomCursor(int id) { }
    public static Context getContext() { return self; }
    public static DisplayMetrics getDisplayDPI() { return self.getResources().getDisplayMetrics(); }
    public static boolean getManifestEnvironmentVariables() { return true; }
    public static Surface getNativeSurface() { return null; }
    public static void initTouch() { }
    public static boolean isAndroidTV() { return false; }
    public static boolean isChromebook() { return false; }
    public static boolean isDeXMode() { return false; }
    public static boolean isScreenKeyboardShown() { return false; }
    public static boolean isTablet() { return false; }
    public static void manualBackButton() { }
    public static void minimizeWindow() { }
    public static int openURL(String url) { return -1; }
    public static void requestPermission(String permission, int code) { nativePermissionResult(code, false); }
    public static int showToast(String message, int duration, int gravity, int x, int y) { Log.i("UNM", message); return 0; }
    public static boolean sendMessage(int command, int parameter) { return true; }
    public static boolean setActivityTitle(String title) { return true; }
    public static boolean setCustomCursor(int id) { return false; }
    public static void setOrientation(int w, int h, boolean resizable, String hint) { }
    public static boolean setRelativeMouseEnabled(boolean on) { return false; }
    public static boolean setSystemCursor(int id) { return false; }
    public static void setWindowStyle(boolean fullscreen) { }
    public static boolean shouldMinimizeOnFocusLoss() { return false; }
    public static boolean showTextInput(int x, int y, int w, int h) { return false; }
    public static boolean supportsRelativeMouse() { return false; }
    // SDL's error box: a panel of its own (Notice), in a process of its own as the game's ends right after it
    public int messageboxShowMessageBox(int flags, String title, String message, int[] buttonFlags, int[] buttonIds, String[] buttonTexts, int[] colors) {
        Log.e("UNM", title + ": " + message);
        startActivity(new android.content.Intent(this, Notice.class).addFlags(android.content.Intent.FLAG_ACTIVITY_NEW_TASK).putExtra("title", title).putExtra("text", message));
        finishAndRemoveTask();
        try { Thread.sleep(1000); } catch (InterruptedException e) { }
        return 0;
    }

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        self = this;
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        if (game != null) return;
        if (!RomSetup.ready(getExternalFilesDir(null))) {      // (no ROM yet: the player picks his)
            startActivity(new android.content.Intent(this, RomSetup.class).addFlags(android.content.Intent.FLAG_ACTIVITY_NEW_TASK));
            finishAndRemoveTask(); return;
        }
        System.loadLibrary("SDL2"); System.loadLibrary("openxr_loader"); System.loadLibrary("NoMercyRecompiled");
        nativeSetupJNI(); SDLAudioManager.nativeSetupJNI(); SDLControllerManager.nativeSetupJNI();
        final File home = getExternalFilesDir(null);        // (/sdcard/Android/data/com.ultimatenomercy.xr/files: the ROM goes in its roms folder)
        game = new Thread(new Runnable() { public void run() {
            try { unpack(home); } catch (IOException e) { Log.e("UNM", "unpacking the game's files", e); }
            nativeSetenv("NM_HOME", home.getAbsolutePath());
            nativeSetenv("HOME", home.getAbsolutePath());
            nativeSetenv("TMPDIR", getCacheDir().getAbsolutePath());
            nativeRunMain(getApplicationInfo().nativeLibraryDir + "/libNoMercyRecompiled.so", "main", new String[0]);
            Log.i("UNM", "the game has ended"); finishAndRemoveTask(); System.exit(0);
        } }, "SDLThread");
        game.start();
    }

    // Quit from the headset's menu: the window goes, and the game has to be told. It writes its saves and ends the process; if it
    // hasn't in 5 seconds, the process is ended here.
    @Override protected void onDestroy() {
        super.onDestroy();
        if (!isFinishing() || game == null) return;
        Log.i("UNM", "quitting"); nativeSendQuit();
        new Thread(new Runnable() { public void run() {
            try { Thread.sleep(5000); } catch (InterruptedException e) { }
            Log.w("UNM", "the game didn't end by itself"); android.os.Process.killProcess(android.os.Process.myPid());
        } }).start();
    }

    // the files in the APK's assets/game go to the game's folder once a version
    private void unpack(File home) throws IOException {
        String now = "" + new File(getPackageCodePath()).lastModified();
        File mark = new File(home, ".unpacked");
        if (mark.exists()) { byte[] b = new byte[(int) mark.length()]; try (InputStream in = new java.io.FileInputStream(mark)) { if (in.read(b) == b.length && new String(b).equals(now)) return; } }
        copy(getAssets(), "game", home);
        try (FileOutputStream out = new FileOutputStream(mark)) { out.write(now.getBytes()); }
    }
    private static void copy(AssetManager from, String path, File to) throws IOException {
        String[] names = from.list(path);
        if (names != null && names.length > 0) { to.mkdirs(); for (String n : names) copy(from, path + "/" + n, new File(to, n)); return; }
        try (InputStream in = from.open(path); FileOutputStream out = new FileOutputStream(to)) { byte[] b = new byte[1 << 16]; for (int n; (n = in.read(b)) > 0; ) out.write(b, 0, n); }
    }
}
