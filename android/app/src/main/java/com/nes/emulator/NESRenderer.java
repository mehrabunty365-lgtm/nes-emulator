package com.nes.emulator;

import android.opengl.GLES20;
import android.opengl.GLSurfaceView;

import java.nio.ByteBuffer;
import java.nio.ByteOrder;

import javax.microedition.khronos.egl.EGLConfig;
import javax.microedition.khronos.opengles.GL10;

/**
 * GLES2 renderer: uploads the emulator frame (RGB, 256x240) into a
 * GL_NEAREST texture and draws it letterboxed with integer scaling.
 */
public class NESRenderer implements GLSurfaceView.Renderer {

    private static final String VERTEX_SHADER =
        "attribute vec2 aPos;\n" +
        "attribute vec2 aUV;\n" +
        "varying vec2 vUV;\n" +
        "void main() {\n" +
        "  vUV = aUV;\n" +
        "  gl_Position = vec4(aPos, 0.0, 1.0);\n" +
        "}\n";

    private static final String FRAGMENT_SHADER =
        "precision mediump float;\n" +
        "varying vec2 vUV;\n" +
        "uniform sampler2D uTex;\n" +
        "void main() {\n" +
        "  gl_FragColor = vec4(texture2D(uTex, vUV).rgb, 1.0);\n" +
        "}\n";

    private final ByteBuffer pixels =
        ByteBuffer.allocateDirect(NesLib.FRAME_W * NesLib.FRAME_H * 3)
                  .order(ByteOrder.nativeOrder());

    private int program;
    private int texture;
    private int aPos;
    private int aUV;
    private int uTex;
    private int surfaceW = 1;
    private int surfaceH = 1;

    private static int compileShader(int type, String src) {
        int sh = GLES20.glCreateShader(type);
        GLES20.glShaderSource(sh, src);
        GLES20.glCompileShader(sh);
        int[] ok = new int[1];
        GLES20.glGetShaderiv(sh, GLES20.GL_COMPILE_STATUS, ok, 0);
        if (ok[0] == 0) {
            String log = GLES20.glGetShaderInfoLog(sh);
            GLES20.glDeleteShader(sh);
            throw new IllegalStateException("shader compile failed: " + log);
        }
        return sh;
    }

    @Override
    public void onSurfaceCreated(GL10 unused, EGLConfig config) {
        int vs = compileShader(GLES20.GL_VERTEX_SHADER, VERTEX_SHADER);
        int fs = compileShader(GLES20.GL_FRAGMENT_SHADER, FRAGMENT_SHADER);
        program = GLES20.glCreateProgram();
        GLES20.glAttachShader(program, vs);
        GLES20.glAttachShader(program, fs);
        GLES20.glLinkProgram(program);
        int[] ok = new int[1];
        GLES20.glGetProgramiv(program, GLES20.GL_LINK_STATUS, ok, 0);
        if (ok[0] == 0) {
            throw new IllegalStateException("program link failed: "
                + GLES20.glGetProgramInfoLog(program));
        }
        aPos = GLES20.glGetAttribLocation(program, "aPos");
        aUV = GLES20.glGetAttribLocation(program, "aUV");
        uTex = GLES20.glGetUniformLocation(program, "uTex");

        int[] tex = new int[1];
        GLES20.glGenTextures(1, tex, 0);
        texture = tex[0];
        GLES20.glBindTexture(GLES20.GL_TEXTURE_2D, texture);
        GLES20.glPixelStorei(GLES20.GL_UNPACK_ALIGNMENT, 1);
        GLES20.glTexParameteri(GLES20.GL_TEXTURE_2D, GLES20.GL_TEXTURE_WRAP_S,
                               GLES20.GL_CLAMP_TO_EDGE);
        GLES20.glTexParameteri(GLES20.GL_TEXTURE_2D, GLES20.GL_TEXTURE_WRAP_T,
                               GLES20.GL_CLAMP_TO_EDGE);
        GLES20.glTexParameteri(GLES20.GL_TEXTURE_2D, GLES20.GL_TEXTURE_MIN_FILTER,
                               GLES20.GL_NEAREST);
        GLES20.glTexParameteri(GLES20.GL_TEXTURE_2D, GLES20.GL_TEXTURE_MAG_FILTER,
                               GLES20.GL_NEAREST);
        GLES20.glClearColor(0f, 0f, 0f, 1f);
    }

    @Override
    public void onSurfaceChanged(GL10 unused, int width, int height) {
        surfaceW = Math.max(1, width);
        surfaceH = Math.max(1, height);
    }

    @Override
    public void onDrawFrame(GL10 unused) {
        if (NesLib.isLoaded()) {
            NesLib.frame(pixels);
        }

        GLES20.glBindTexture(GLES20.GL_TEXTURE_2D, texture);
        GLES20.glTexImage2D(GLES20.GL_TEXTURE_2D, 0, GLES20.GL_RGB,
                            NesLib.FRAME_W, NesLib.FRAME_H, 0,
                            GLES20.GL_RGB, GLES20.GL_UNSIGNED_BYTE, pixels);

        // Integer scale, letterbox, 256:240 aspect.
        int s = Math.min(surfaceW / NesLib.FRAME_W, surfaceH / NesLib.FRAME_H);
        if (s < 1) s = 1;
        int vw = NesLib.FRAME_W * s;
        int vh = NesLib.FRAME_H * s;
        GLES20.glViewport((surfaceW - vw) / 2, (surfaceH - vh) / 2, vw, vh);
        GLES20.glClear(GLES20.GL_COLOR_BUFFER_BIT);
        GLES20.glUseProgram(program);
        GLES20.glActiveTexture(GLES20.GL_TEXTURE0);
        GLES20.glBindTexture(GLES20.GL_TEXTURE_2D, texture);
        GLES20.glUniform1i(uTex, 0);

        // Fullscreen quad: positions then UVs, triangle strip.
        float[] verts = {
            -1f, -1f, 0f, 1f,
             1f, -1f, 1f, 1f,
            -1f,  1f, 0f, 0f,
             1f,  1f, 1f, 0f,
        };
        java.nio.FloatBuffer fb =
            java.nio.FloatBuffer.wrap(verts); // small, per-frame alloc is fine
        GLES20.glEnableVertexAttribArray(aPos);
        GLES20.glVertexAttribPointer(aPos, 2, GLES20.GL_FLOAT, false, 16, fb);
        fb.position(2);
        GLES20.glEnableVertexAttribArray(aUV);
        GLES20.glVertexAttribPointer(aUV, 2, GLES20.GL_FLOAT, false, 16, fb);
        GLES20.glDrawArrays(GLES20.GL_TRIANGLE_STRIP, 0, 4);
        GLES20.glDisableVertexAttribArray(aPos);
        GLES20.glDisableVertexAttribArray(aUV);
    }
}
