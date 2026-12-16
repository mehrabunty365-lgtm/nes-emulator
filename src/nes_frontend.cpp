// nes_frontend.cpp — windowed frontend: GLFW/OpenGL video, miniaudio sound.
//
// Build modes (chosen by build.sh):
//   - NES_HAVE_GLFW:  link against the GLFW dev package (pkg-config glfw3).
//   - default:        dlopen the GLFW runtime library (libglfw.so.3 /
//                     libglfw.3.dylib / glfw3.dll) — only the runtime
//                     library is needed, no dev headers.
// OpenGL is used through a tiny hand-written loader (a handful of GL 1.x
// entry points fetched with glfwGetProcAddress), so no GL headers are
// required either. Rendering: one GL_RGB texture with GL_NEAREST scaling,
// letterboxed integer scaling into the window.
//
// Controls: arrows = D-pad, Z = B, X = A, Enter = Start, Right Shift = Select
//           F1 = save state  F2 = load state  F6 = cheat  R = reset
//           Escape = quit.   FPS is shown in the window title.
// SPDX-License-Identifier: MIT
#include "nes_core.h"
#include "nes_cheat.h"

using namespace nes;

#include <chrono>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#if defined(_WIN32)
#include <windows.h>
#include <commdlg.h>
#endif
#if !defined(NES_HAVE_GLFW)
#include <dlfcn.h>
#endif

#ifdef NES_HAVE_GLFW
#include <GLFW/glfw3.h>
#define GLFW_OK 1
#else
#define GLFW_OK 0
#endif

#if GLFW_OK == 0
// -----------------------------------------------------------------------
// Runtime GLFW: minimal declarations (ABI-stable constants since GLFW 3)
// -----------------------------------------------------------------------
extern "C" {
typedef struct GLFWwindow GLFWwindow;
typedef void (*GLFWkeyfun)(GLFWwindow*, int, int, int, int);
}
#define GLFW_RESIZABLE        0x00020003
#define GLFW_VISIBLE          0x00020004
#define GLFW_DOUBLEBUFFER     0x00021010
#define GLFW_CLIENT_API       0x00022001
#define GLFW_OPENGL_API       0x00030001
#define GLFW_CONTEXT_VERSION_MAJOR 0x00022002
#define GLFW_CONTEXT_VERSION_MINOR 0x00022003
#define GLFW_SCALE_TO_MONITOR 0x0002200C

#define GLFW_KEY_ESCAPE       256
#define GLFW_KEY_ENTER        257
#define GLFW_KEY_RIGHT        262
#define GLFW_KEY_LEFT         261
#define GLFW_KEY_DOWN         264
#define GLFW_KEY_UP           265
#define GLFW_KEY_F1           290
#define GLFW_KEY_F2           291
#define GLFW_KEY_F6           295
#define GLFW_KEY_RIGHT_SHIFT  344
#define GLFW_KEY_R            82 // GLFW uses ASCII for printable keys
#define GLFW_KEY_Z            90
#define GLFW_KEY_X            88

static struct GlfwApi {
    int  (*init)(void);
    void (*terminate)(void);
    void (*window_hint)(int, int);
    GLFWwindow* (*create_window)(int, int, const char*, void*, void*);
    void (*make_context_current)(GLFWwindow*);
    void (*swap_buffers)(GLFWwindow*);
    void (*swap_interval)(int);
    void (*poll_events)(void);
    int  (*window_should_close)(GLFWwindow*);
    void (*get_framebuffer_size)(GLFWwindow*, int*, int*);
    void* (*get_proc_address)(const char*);
    void (*set_key_callback)(GLFWwindow*, GLFWkeyfun);
    void (*set_window_title)(GLFWwindow*, const char*);
    void (*destroy_window)(GLFWwindow*);
    double (*get_time)(void);
} g_glfw;

static bool load_glfw() {
    const char* names[] = { "libglfw.so.3", "libglfw.so", "libglfw.3.dylib",
                            "glfw3.dll", nullptr };
    void* h = nullptr;
    for (int i = 0; names[i] && !h; ++i) h = dlopen(names[i], RTLD_NOW | RTLD_LOCAL);
    if (!h) return false;
    auto sym = [&](const char* n) { return dlsym(h, n); };
    #define L(f) g_glfw.f = reinterpret_cast<decltype(g_glfw.f)>(sym("glfw" #f))
    L(init); L(terminate); L(window_hint); L(create_window);
    L(make_context_current); L(swap_buffers); L(swap_interval); L(poll_events);
    L(window_should_close); L(get_framebuffer_size); L(get_proc_address);
    L(set_key_callback); L(set_window_title); L(destroy_window); L(get_time);
    #undef L
    return g_glfw.init && g_glfw.create_window && g_glfw.get_proc_address;
}
#define glfwInit              g_glfw.init
#define glfwTerminate         g_glfw.terminate
#define glfwWindowHint        g_glfw.window_hint
#define glfwCreateWindow      g_glfw.create_window
#define glfwMakeContextCurrent g_glfw.make_context_current
#define glfwSwapBuffers       g_glfw.swap_buffers
#define glfwSwapInterval      g_glfw.swap_interval
#define glfwPollEvents        g_glfw.poll_events
#define glfwWindowShouldClose g_glfw.window_should_close
#define glfwGetFramebufferSize g_glfw.get_framebuffer_size
#define glfwGetProcAddress    g_glfw.get_proc_address
#define glfwSetKeyCallback    g_glfw.set_key_callback
#define glfwSetWindowTitle    g_glfw.set_window_title
#define glfwDestroyWindow     g_glfw.destroy_window
#define glfwGetTime           g_glfw.get_time
#else
#define GLFW_INCLUDE_NONE
#endif // GLFW_OK

// -----------------------------------------------------------------------
// Minimal GL loader (fixed-function pipeline, GL 1.1-2.1 entry points)
// -----------------------------------------------------------------------
#define GL_TEXTURE_2D           0x0DE1
#define GL_RGB                  0x1907
#define GL_UNSIGNED_BYTE        0x1401
#define GL_NEAREST              0x2600
#define GL_CLAMP_TO_EDGE        0x812F
#define GL_LINEAR               0x2601
#define GL_UNPACK_ALIGNMENT     0x0CF5
#define GL_COLOR_BUFFER_BIT     0x00004000
#define GL_BLEND                0x0BE2

typedef unsigned int GLenumX;
typedef int GLintX;
typedef unsigned int GLuintX;

static struct GlApi {
    void (*glGenTextures)(GLintX, GLuintX*);
    void (*glBindTexture)(GLenumX, GLuintX);
    void (*glTexImage2D)(GLenumX, GLintX, GLintX, GLintX, GLintX, GLintX, GLenumX, GLenumX, const void*);
    void (*glTexParameteri)(GLenumX, GLenumX, GLintX);
    void (*glPixelStorei)(GLenumX, GLintX);
    void (*glEnable)(GLenumX);
    void (*glDisable)(GLenumX);
    void (*glClear)(unsigned);
    void (*glClearColor)(float, float, float, float);
    void (*glViewport)(GLintX, GLintX, GLintX, GLintX);
    void (*glBegin)(GLenumX);
    void (*glEnd)(void);
    void (*glTexCoord2f)(float, float);
    void (*glVertex2i)(GLintX, GLintX);
} gl;

static bool load_gl(void* (*proc)(const char*)) {
    auto s = [&](const char* n) { return proc(n); };
    #define G(f, t) gl.f = reinterpret_cast<t>(s(#f))
    G(glGenTextures, void(*)(GLintX, GLuintX*));
    G(glBindTexture, void(*)(GLenumX, GLuintX));
    G(glTexImage2D, void(*)(GLenumX, GLintX, GLintX, GLintX, GLintX, GLintX, GLenumX, GLenumX, const void*));
    G(glTexParameteri, void(*)(GLenumX, GLenumX, GLintX));
    G(glPixelStorei, void(*)(GLenumX, GLintX));
    G(glEnable, void(*)(GLenumX));
    G(glDisable, void(*)(GLenumX));
    G(glClear, void(*)(unsigned));
    G(glClearColor, void(*)(float, float, float, float));
    G(glViewport, void(*)(GLintX, GLintX, GLintX, GLintX));
    G(glBegin, void(*)(GLenumX));
    G(glEnd, void(*)(void));
    G(glTexCoord2f, void(*)(float, float));
    G(glVertex2i, void(*)(GLintX, GLintX));
    #undef G
    return gl.glGenTextures && gl.glBindTexture && gl.glTexImage2D &&
           gl.glTexParameteri && gl.glPixelStorei && gl.glEnable &&
           gl.glClear && gl.glClearColor && gl.glViewport &&
           gl.glBegin && gl.glEnd && gl.glTexCoord2f && gl.glVertex2i;
}

// -----------------------------------------------------------------------
// Audio ring buffer (miniaudio callback pulls, main loop pushes)
// -----------------------------------------------------------------------
static std::mutex g_audio_mutex;
static std::deque<float> g_audio_ring;
static bool g_audio_ok = false;

#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"

static void audio_callback(ma_device*, void* out, const void*, ma_uint32 frames) {
    float* dst = (float*)out;
    std::lock_guard<std::mutex> lk(g_audio_mutex);
    for (ma_uint32 i = 0; i < frames; ++i) {
        if (!g_audio_ring.empty()) {
            dst[i] = g_audio_ring.front();
            g_audio_ring.pop_front();
        } else {
            dst[i] = 0.0f; // underrun: silence
        }
    }
}

static void push_audio(NES& nes) {
    std::vector<float> samples;
    nes.drain_audio(samples);
    std::lock_guard<std::mutex> lk(g_audio_mutex);
    for (float s : samples) g_audio_ring.push_back(s);
    while (g_audio_ring.size() > SAMPLE_RATE / 8) g_audio_ring.pop_front(); // cap 125 ms
}

// -----------------------------------------------------------------------
// Input
// -----------------------------------------------------------------------
static bool g_keys[512] = {};
static int  g_action = -1; // pending special key action
static NES* g_nes = nullptr;

static void key_callback(GLFWwindow*, int key, int, int action, int) {
    if (action == 0 /*GLFW_RELEASE*/) { if (key >= 0 && key < 512) g_keys[key] = false; return; }
    if (key < 0 || key >= 512) return;
    g_keys[key] = (action != 0 /*PRESS or REPEAT*/);
    if (action == 1 /*GLFW_PRESS*/) {
        switch (key) {
            case GLFW_KEY_F1: case GLFW_KEY_F2: case GLFW_KEY_F6:
            case GLFW_KEY_R: // R = soft reset button
                g_action = key;
                break;
        }
    }
}

static void apply_input(NES& nes) {
    auto set = [&](ControllerButton b, int key) { nes.set_button(0, b, g_keys[key]); };
    set(BTN_RIGHT, GLFW_KEY_RIGHT);
    set(BTN_LEFT,  GLFW_KEY_LEFT);
    set(BTN_DOWN,  GLFW_KEY_DOWN);
    set(BTN_UP,    GLFW_KEY_UP);
    set(BTN_B,     GLFW_KEY_Z);
    set(BTN_A,     GLFW_KEY_X);
    set(BTN_START, GLFW_KEY_ENTER);
    set(BTN_SELECT, GLFW_KEY_RIGHT_SHIFT);
}

static std::string state_path_for(const std::string& rom, int slot) {
    std::string base = rom.substr(0, rom.find_last_of('.'));
    return base + ".state" + std::to_string(slot);
}

int main(int argc, char** argv) {
    std::string rom_path;
#if defined(_WIN32)
    // No ROM on the command line (e.g. double-click): show a file dialog
    // so the exe is usable without a terminal.
    if (argc < 2) {
        char file[MAX_PATH] = "";
        OPENFILENAMEA ofn;
        ZeroMemory(&ofn, sizeof(ofn));
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = nullptr;
        ofn.lpstrFilter = "NES ROMs (*.nes)\0*.nes\0All files\0*.*\0";
        ofn.lpstrFile = file;
        ofn.nMaxFile = MAX_PATH;
        ofn.lpstrTitle = "Open a .nes ROM";
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
        if (!GetOpenFileNameA(&ofn)) return 0;
        rom_path = file;
        // shift args so the loop below still parses --scale etc. correctly
        argv[1] = argv[0]; // keep argv parseable; rom_path already set
        argc = 1;
    }
#else
    if (argc < 2) {
        fprintf(stderr, "usage: nes game.nes [--scale N] [--mute] [--cheat CODE] [--cheat-file FILE]\n");
        return 2;
    }
#endif
    int scale = 3;
    bool mute = false;
    std::vector<std::string> cheat_codes, cheat_files;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&]() -> std::string { return argv[++i]; };
        if (a == "--scale") scale = atoi(next().c_str());
        else if (a == "--mute") mute = true;
        else if (a == "--cheat") cheat_codes.push_back(next());
        else if (a == "--cheat-file") cheat_files.push_back(next());
        else if (rom_path.empty()) rom_path = a;
        else { fprintf(stderr, "unexpected argument %s\n", a.c_str()); return 2; }
    }

    FILE* f = fopen(rom_path.c_str(), "rb");
    if (!f) {
        fprintf(stderr, "cannot open ROM %s\n", rom_path.c_str());
#if defined(_WIN32)
        MessageBoxA(nullptr, ("Cannot open ROM:\n" + rom_path).c_str(),
                    "NES emulator", MB_ICONERROR);
#endif
        return 1;
    }
    std::vector<u8> file;
    u8 buf[8192]; size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) file.insert(file.end(), buf, buf + n);
    fclose(f);

    NES nes;
    try {
        nes.load_rom(file, rom_path);
    } catch (const EmuError& e) {
        fprintf(stderr, "error: %s\n", e.what());
#if defined(_WIN32)
        MessageBoxA(nullptr, e.what(), "NES emulator — ROM error", MB_ICONERROR);
#endif
        return 1;
    }
    for (const auto& c : cheat_codes) {
        if (auto ch = CheatEngine::parse(c)) nes.cheats().add(*ch);
        else fprintf(stderr, "warning: cannot parse cheat '%s'\n", c.c_str());
    }
    for (const auto& cf : cheat_files)
        for (const auto& ch : CheatEngine::parse_file(cf)) nes.cheats().add(ch);
    g_nes = &nes;

    // Battery RAM
    {
        std::string base = rom_path.substr(0, rom_path.find_last_of('.'));
        nes.load_battery_ram(base + ".sav");
    }

    // ---- window ----
#if GLFW_OK == 0
    if (!load_glfw()) {
        fprintf(stderr, "error: GLFW runtime library not found.\n"
                        "  Linux:   apt install libglfw3 (runtime package)\n"
                        "  macOS:   brew install glfw\n"
                        "  Windows: put glfw3.dll next to the executable\n");
        return 1;
    }
#endif
    if (!glfwInit()) { fprintf(stderr, "glfwInit failed\n"); return 1; }
    glfwWindowHint(GLFW_RESIZABLE, 1);
    glfwWindowHint(GLFW_VISIBLE, 1);
    glfwWindowHint(GLFW_DOUBLEBUFFER, 1);
    glfwWindowHint(GLFW_CLIENT_API, GLFW_OPENGL_API);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 2);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 1);
    GLFWwindow* win = glfwCreateWindow(FRAME_W * scale, FRAME_H * scale,
                                       "NES emulator", nullptr, nullptr);
    if (!win) { fprintf(stderr, "window creation failed (need OpenGL 2.1)\n"); return 1; }
    glfwMakeContextCurrent(win);
    glfwSwapInterval(1); // vsync: primary frame pacing
    if (!load_gl((void* (*)(const char*))glfwGetProcAddress)) {
        fprintf(stderr, "OpenGL entry points unavailable\n");
        return 1;
    }

    GLuintX tex = 0;
    gl.glGenTextures(1, &tex);
    gl.glBindTexture(GL_TEXTURE_2D, tex);
    gl.glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    gl.glTexParameteri(GL_TEXTURE_2D, 0x2802 /*WRAP_S*/, GL_CLAMP_TO_EDGE);
    gl.glTexParameteri(GL_TEXTURE_2D, 0x2803 /*WRAP_T*/, GL_CLAMP_TO_EDGE);
    gl.glTexParameteri(GL_TEXTURE_2D, 0x2801 /*MIN_FILTER*/, GL_NEAREST);
    gl.glTexParameteri(GL_TEXTURE_2D, 0x2800 /*MAG_FILTER*/, GL_NEAREST);
    gl.glDisable(GL_BLEND);

    u8 rgb[FRAME_W * FRAME_H * 3];

    // ---- audio ----
    ma_device device;
    if (!mute) {
        ma_device_config cfg = ma_device_config_init(ma_device_type_playback);
        cfg.playback.format = ma_format_f32;
        cfg.playback.channels = 1;
        cfg.sampleRate = SAMPLE_RATE;
        cfg.dataCallback = audio_callback;
        if (ma_device_init(nullptr, &cfg, &device) == MA_SUCCESS) {
            ma_device_start(&device);
            g_audio_ok = true;
        } else {
            fprintf(stderr, "warning: audio device unavailable, running muted\n");
        }
    }

    glfwSetKeyCallback(win, key_callback);

    // Frame pacing: NTSC 60.0988 Hz; vsync handles most of the wait.
    const double frame_dt = 1.0 / 60.0988;
    double last = glfwGetTime();
    double fps_time = last;
    int fps_frames = 0;
    int fps = 0;
    std::string title;

    nes.power_up();

    while (!glfwWindowShouldClose(win)) {
        glfwPollEvents();
        apply_input(nes);

        if (g_action >= 0) {
            if (g_action == GLFW_KEY_F1) {
                std::string err;
                if (nes.save_state(state_path_for(rom_path, 1), err))
                    title = "state saved";
            } else if (g_action == GLFW_KEY_F2) {
                std::string err;
                if (!nes.load_state(state_path_for(rom_path, 1), err))
                    title = "load failed: " + err;
            } else if (g_action == GLFW_KEY_F6) {
                nes.cheats().toggle_next();
                title = "cheat toggled";
            } else if (g_action == GLFW_KEY_R) {
                nes.reset(); // soft reset — same as the console's reset button
                title = "reset";
            }
            g_action = -1;
        }

        nes.run_frame();
        if (g_audio_ok) push_audio(nes);
        frame_to_rgb(nes.frame(), rgb);

        int fw, fh;
        glfwGetFramebufferSize(win, &fw, &fh);
        // integer scale, letterbox, keep 256:240 aspect
        int s = fw / FRAME_W < fh / FRAME_H ? fw / FRAME_W : fh / FRAME_H;
        if (s < 1) s = 1;
        int vw = FRAME_W * s, vh = FRAME_H * s;
        gl.glViewport((fw - vw) / 2, (fh - vh) / 2, vw, vh);
        gl.glClearColor(0, 0, 0, 1);
        gl.glClear(GL_COLOR_BUFFER_BIT);
        gl.glEnable(GL_TEXTURE_2D);
        gl.glBindTexture(GL_TEXTURE_2D, tex);
        gl.glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, FRAME_W, FRAME_H, 0,
                        GL_RGB, GL_UNSIGNED_BYTE, rgb);
        gl.glBegin(7 /*GL_QUADS*/);
        gl.glTexCoord2f(0, 1); gl.glVertex2i(-1, -1);
        gl.glTexCoord2f(1, 1); gl.glVertex2i(1, -1);
        gl.glTexCoord2f(1, 0); gl.glVertex2i(1, 1);
        gl.glTexCoord2f(0, 0); gl.glVertex2i(-1, 1);
        gl.glEnd();

        glfwSwapBuffers(win);

        // FPS in title
        fps_frames++;
        double now = glfwGetTime();
        if (now - fps_time >= 0.5) {
            fps = (int)(fps_frames / (now - fps_time));
            fps_frames = 0;
            fps_time = now;
            char buf[160];
            snprintf(buf, sizeof(buf), "NES — %d fps — %zu cheats%s%s",
                     fps, nes.cheats().active_rom_cheats() + nes.cheats().active_ram_cheats(),
                     title.empty() ? "" : " — ", title.c_str());
            glfwSetWindowTitle(win, buf);
            static double title_shown_at = 0;
            if (!title.empty()) {
                if (title_shown_at == 0) title_shown_at = now;
                else if (now - title_shown_at > 1.5) { title.clear(); title_shown_at = 0; }
            }
        }

        // software pacing fallback when vsync is off
        double spent = glfwGetTime() - last;
        if (spent < frame_dt)
            std::this_thread::sleep_for(std::chrono::duration<double>(frame_dt - spent));
        last += frame_dt;
        if (glfwGetTime() - last > 0.1) last = glfwGetTime(); // resync after stalls
    }

    {
        std::string base = rom_path.substr(0, rom_path.find_last_of('.'));
        nes.save_battery_ram(base + ".sav");
    }
    if (g_audio_ok) ma_device_uninit(&device);
    glfwDestroyWindow(win);
    glfwTerminate();
    return 0;
}
