package com.nes.emulator;

import java.nio.ByteBuffer;

/**
 * JNI declarations over the portable emulator core (nes_jni.cpp).
 * Button indices mirror nes::ControllerButton:
 *   0=A 1=B 2=SELECT 3=START 4=UP 5=DOWN 6=LEFT 7=RIGHT
 */
public final class NesLib {
    static {
        System.loadLibrary("nes");
    }

    public static final int BTN_A = 0;
    public static final int BTN_B = 1;
    public static final int BTN_SELECT = 2;
    public static final int BTN_START = 3;
    public static final int BTN_UP = 4;
    public static final int BTN_DOWN = 5;
    public static final int BTN_LEFT = 6;
    public static final int BTN_RIGHT = 7;

    public static final int FRAME_W = 256;
    public static final int FRAME_H = 240;
    public static final int SAMPLE_RATE = 48000;

    private NesLib() {}

    /** Loads an iNES image and powers the machine up. Returns false on error. */
    public static native boolean init(byte[] rom);

    public static native boolean isLoaded();

    /** Runs one video frame; fills {@code rgb} (direct buffer, W*H*3 bytes). */
    public static native void frame(ByteBuffer rgb);

    /** Audio thread: fills out[0..max) with 16-bit mono samples at 48 kHz. */
    public static native int audioSamples(short[] out, int max);

    public static native void key(int button, boolean down);

    public static native boolean saveState(String path);
    public static native boolean loadState(String path);
    public static native boolean saveBattery(String path);
    public static native void loadBattery(String path);

    /** Adds a Game Genie code or ram:ADDR=VAL poke; returns false if unparseable. */
    public static native boolean addCheat(String code);
    public static native int activeCheats();
    public static native void toggleCheat();

    public static native void reset();
}
