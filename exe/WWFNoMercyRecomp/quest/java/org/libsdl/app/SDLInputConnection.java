package org.libsdl.app;

class SDLInputConnection {
    public static native void nativeCommitText(String text, int newCursorPosition);
    public static native void nativeGenerateScancodeForUnichar(char c);
}
