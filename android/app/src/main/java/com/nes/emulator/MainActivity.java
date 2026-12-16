package com.nes.emulator;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.os.Bundle;
import android.provider.OpenableColumns;
import android.view.Gravity;
import android.view.View;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.Toast;

import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;

public class MainActivity extends Activity {

    private static final int PICK_ROM = 1;

    private android.opengl.GLSurfaceView glView;
    private Thread audioThread;
    private volatile boolean audioRunning;
    private String romName = "rom.nes";
    private View topBar;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);

        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        View decor = getWindow().getDecorView();
        decor.setSystemUiVisibility(
            View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
            | View.SYSTEM_UI_FLAG_FULLSCREEN
            | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
            | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
            | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
            | View.SYSTEM_UI_FLAG_LAYOUT_STABLE);

        FrameLayout root = new FrameLayout(this);

        glView = new android.opengl.GLSurfaceView(this);
        glView.setEGLContextClientVersion(2);
        glView.setRenderer(new NESRenderer());
        glView.setRenderMode(android.opengl.GLSurfaceView.RENDERMODE_CONTINUOUSLY);
        root.addView(glView, new FrameLayout.LayoutParams(
            FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT));

        GamepadView pad = new GamepadView(this);
        root.addView(pad, new FrameLayout.LayoutParams(
            FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT));

        root.addView(buildTopBar(), new FrameLayout.LayoutParams(
            FrameLayout.LayoutParams.MATCH_PARENT,
            FrameLayout.LayoutParams.WRAP_CONTENT,
            Gravity.TOP));

        setContentView(root);
        startAudio();
    }

    private View buildTopBar() {
        LinearLayout bar = new LinearLayout(this);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setBackgroundColor(0x66000000);
        bar.setPadding(4, 4, 4, 4);

        bar.addView(barButton("Open", v -> pickRom()));
        bar.addView(barButton("Save", v -> {
            String p = statePath();
            boolean ok = NesLib.saveState(p);
            toast(ok ? "State saved" : "Save failed (load a ROM first)");
        }));
        bar.addView(barButton("Load", v -> {
            String p = statePath();
            boolean ok = NesLib.loadState(p);
            toast(ok ? "State loaded" : "No save state found");
        }));
        bar.addView(barButton("+Cheat", v -> showCheatDialog()));
        bar.addView(barButton("Cheat", v -> {
            NesLib.toggleCheat();
            toast("Active cheats: " + NesLib.activeCheats());
        }));
        bar.addView(barButton("Reset", v -> NesLib.reset()));

        topBar = bar;
        return bar;
    }

    private Button barButton(String label, View.OnClickListener l) {
        Button b = new Button(this);
        b.setText(label);
        b.setTextSize(11);
        b.setAllCaps(false);
        b.setPadding(10, 2, 10, 2);
        b.getBackground().setAlpha(96);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.WRAP_CONTENT,
            LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.setMargins(2, 0, 2, 0);
        b.setLayoutParams(lp);
        b.setOnClickListener(l);
        return b;
    }

    private void showCheatDialog() {
        if (!NesLib.isLoaded()) { toast("Load a ROM first"); return; }
        final EditText input = new EditText(this);
        input.setHint("SXIOPO  or  ram:00E0=FF");
        new AlertDialog.Builder(this)
            .setTitle("Add cheat (Game Genie / RAM)")
            .setView(input)
            .setPositiveButton("Add", (d, w) -> {
                String code = input.getText().toString().trim();
                if (!code.isEmpty() && NesLib.addCheat(code))
                    toast("Cheat added (" + NesLib.activeCheats() + " active)");
                else
                    toast("Could not parse cheat");
            })
            .setNegativeButton("Cancel", null)
            .show();
    }

    private void pickRom() {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType("*/*");
        startActivityForResult(i, PICK_ROM);
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode != PICK_ROM || resultCode != RESULT_OK || data == null
                || data.getData() == null) return;
        try {
            File dst = new File(getFilesDir(), "rom.nes");
            copy(data.getData(), dst);
            byte[] bytes = readAll(dst);
            if (!NesLib.init(bytes)) {
                toast("Not a supported iNES ROM (mappers 0,1,2,3,4,7,9,10,11,66)");
                return;
            }
            romName = displayName(data.getData());
            NesLib.loadBattery(new File(getFilesDir(), romName + ".sav").getAbsolutePath());
            toast("Loaded " + romName);
        } catch (Exception e) {
            toast("Failed to read ROM: " + e.getMessage());
        }
    }

    private String statePath() {
        return new File(getFilesDir(), romName + ".state1").getAbsolutePath();
    }

    private String displayName(Uri uri) {
        try (Cursor c = getContentResolver().query(uri, null, null, null, null)) {
            if (c != null && c.moveToFirst()) {
                int idx = c.getColumnIndex(OpenableColumns.DISPLAY_NAME);
                if (idx >= 0) {
                    String n = c.getString(idx);
                    if (n != null && !n.isEmpty()) return n;
                }
            }
        } catch (Exception ignored) {}
        return "rom.nes";
    }

    private void copy(Uri from, File to) throws Exception {
        try (InputStream in = getContentResolver().openInputStream(from);
             OutputStream out = new FileOutputStream(to)) {
            byte[] buf = new byte[16384];
            int n;
            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
        }
    }

    private static byte[] readAll(File f) throws Exception {
        byte[] all = new byte[(int) f.length()];
        try (java.io.FileInputStream in = new java.io.FileInputStream(f)) {
            int off = 0, n;
            while (off < all.length && (n = in.read(all, off, all.length - off)) > 0) off += n;
        }
        return all;
    }

    private void toast(String msg) {
        Toast.makeText(this, msg, Toast.LENGTH_SHORT).show();
    }

    // ---- audio --------------------------------------------------------

    private void startAudio() {
        if (audioThread != null) return;
        audioRunning = true;
        audioThread = new Thread(() -> {
            android.media.AudioTrack track = new android.media.AudioTrack(
                android.media.AudioManager.STREAM_MUSIC,
                NesLib.SAMPLE_RATE,
                android.media.AudioFormat.CHANNEL_OUT_MONO,
                android.media.AudioFormat.ENCODING_PCM_16BIT,
                NesLib.SAMPLE_RATE / 4, // 250 ms buffer
                android.media.AudioTrack.MODE_STREAM);
            track.play();
            short[] buf = new short[NesLib.SAMPLE_RATE / 30];
            while (audioRunning) {
                int n = NesLib.audioSamples(buf, buf.length);
                if (n > 0) {
                    track.write(buf, 0, n, android.media.AudioTrack.WRITE_BLOCKING);
                } else {
                    try { Thread.sleep(2); } catch (InterruptedException e) { break; }
                }
            }
            track.stop();
            track.release();
        }, "nes-audio");
        audioThread.start();
    }

    private void stopAudio() {
        audioRunning = false;
        if (audioThread != null) {
            try { audioThread.join(500); } catch (InterruptedException ignored) {}
            audioThread = null;
        }
    }

    // ---- lifecycle ----------------------------------------------------

    @Override
    protected void onPause() {
        super.onPause();
        if (NesLib.isLoaded()) {
            NesLib.saveBattery(new File(getFilesDir(), romName + ".sav").getAbsolutePath());
        }
        stopAudio();
        if (glView != null) glView.onPause();
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (glView != null) glView.onResume();
        startAudio();
    }
}
