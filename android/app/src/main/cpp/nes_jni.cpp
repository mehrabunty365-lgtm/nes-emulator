// nes_jni.cpp — JNI bridge between the Android frontend (Java) and the
// portable emulator core (nes_core.h). No Android NDK-specific code beyond
// the JNI itself; all rendering/audio/input lives on the Java side.
//
// Threading: the GL render thread calls frame(); a dedicated audio thread
// calls audioSamples(); UI-thread actions (save/load/cheat/key) may arrive
// at any time. Every emulator access takes g_mutex. Frame-generated audio
// is drained into a mutex-protected ring that the audio thread consumes,
// so the core is only ever touched by one thread at a time.
//
// Button indices mirror nes::ControllerButton exactly:
//   0=A 1=B 2=SELECT 3=START 4=UP 5=DOWN 6=LEFT 7=RIGHT
#include "../../../../../src/nes_core.h"

#include <android/log.h>
#include <jni.h>

#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

using namespace nes;

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "nes", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "nes", __VA_ARGS__)

namespace {

std::unique_ptr<nes::NES> g_nes;
std::mutex g_mutex;          // guards g_nes

std::deque<short> g_ring;    // converted 16-bit samples for the audio thread
std::mutex g_ring_mutex;

std::string jstr(JNIEnv* env, jstring s) {
    if (!s) return std::string();
    const char* p = env->GetStringUTFChars(s, nullptr);
    std::string out(p ? p : "");
    if (p) env->ReleaseStringUTFChars(s, p);
    return out;
}

} // namespace

extern "C" {

JNIEXPORT jboolean JNICALL
Java_com_nes_emulator_NesLib_init(JNIEnv* env, jclass, jbyteArray rom) {
    std::lock_guard<std::mutex> lk(g_mutex);
    jsize len = env->GetArrayLength(rom);
    std::vector<u8> file((size_t)len);
    env->GetByteArrayRegion(rom, 0, len, reinterpret_cast<jbyte*>(file.data()));
    try {
        g_nes = std::make_unique<nes::NES>();
        g_nes->load_rom(file, "rom.nes");
        g_nes->power_up();
        return JNI_TRUE;
    } catch (const nes::EmuError& e) {
        LOGE("load failed: %s", e.what());
        g_nes.reset();
        return JNI_FALSE;
    }
}

JNIEXPORT jboolean JNICALL
Java_com_nes_emulator_NesLib_isLoaded(JNIEnv*, jclass) {
    std::lock_guard<std::mutex> lk(g_mutex);
    return g_nes ? JNI_TRUE : JNI_FALSE;
}

// Runs one video frame and writes FRAME_W*FRAME_H*3 RGB bytes into the
// direct ByteBuffer supplied by the renderer.
JNIEXPORT void JNICALL
Java_com_nes_emulator_NesLib_frame(JNIEnv* env, jclass, jobject rgb_buffer) {
    auto* dst = static_cast<u8*>(env->GetDirectBufferAddress(rgb_buffer));
    if (!dst) return;
    std::lock_guard<std::mutex> lk(g_mutex);
    if (!g_nes) return;
    g_nes->run_frame();
    frame_to_rgb(g_nes->frame(), dst);

    // Hand the generated audio to the consumer ring (float -> 16-bit).
    std::vector<float> samples;
    g_nes->drain_audio(samples);
    std::lock_guard<std::mutex> rl(g_ring_mutex);
    for (float s : samples) {
        if (s > 1) s = 1;
        if (s < -1) s = -1;
        g_ring.push_back((short)(s * 32767.0f));
    }
    while (g_ring.size() > SAMPLE_RATE / 4) g_ring.pop_front(); // cap 250 ms
}

// Audio thread: fills out[] with up to max samples; returns how many.
JNIEXPORT jint JNICALL
Java_com_nes_emulator_NesLib_audioSamples(JNIEnv* env, jclass,
                                          jshortArray out, jint max) {
    if (max <= 0) return 0;
    std::vector<short> tmp((size_t)max);
    jint n = 0;
    {
        std::lock_guard<std::mutex> rl(g_ring_mutex);
        n = (jint)std::min<size_t>((size_t)max, g_ring.size());
        for (jint i = 0; i < n; ++i) {
            tmp[(size_t)i] = g_ring.front();
            g_ring.pop_front();
        }
    }
    if (n > 0)
        env->SetShortArrayRegion(out, 0, n, reinterpret_cast<const jshort*>(tmp.data()));
    return n;
}

JNIEXPORT void JNICALL
Java_com_nes_emulator_NesLib_key(JNIEnv*, jclass, jint button, jboolean down) {
    if (button < 0 || button >= BTN_COUNT) return;
    std::lock_guard<std::mutex> lk(g_mutex);
    if (!g_nes) return;
    g_nes->set_button(0, (nes::ControllerButton)button, down != JNI_FALSE);
}

JNIEXPORT jboolean JNICALL
Java_com_nes_emulator_NesLib_saveState(JNIEnv* env, jclass, jstring path) {
    std::lock_guard<std::mutex> lk(g_mutex);
    if (!g_nes) return JNI_FALSE;
    std::string err;
    return g_nes->save_state(jstr(env, path), err) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_com_nes_emulator_NesLib_loadState(JNIEnv* env, jclass, jstring path) {
    std::lock_guard<std::mutex> lk(g_mutex);
    if (!g_nes) return JNI_FALSE;
    std::string err;
    return g_nes->load_state(jstr(env, path), err) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_com_nes_emulator_NesLib_saveBattery(JNIEnv* env, jclass, jstring path) {
    std::lock_guard<std::mutex> lk(g_mutex);
    if (!g_nes) return JNI_FALSE;
    g_nes->save_battery_ram(jstr(env, path));
    return JNI_TRUE;
}

JNIEXPORT void JNICALL
Java_com_nes_emulator_NesLib_loadBattery(JNIEnv* env, jclass, jstring path) {
    std::lock_guard<std::mutex> lk(g_mutex);
    if (!g_nes) return;
    g_nes->load_battery_ram(jstr(env, path));
}

JNIEXPORT jboolean JNICALL
Java_com_nes_emulator_NesLib_addCheat(JNIEnv* env, jclass, jstring code) {
    std::lock_guard<std::mutex> lk(g_mutex);
    if (!g_nes) return JNI_FALSE;
    auto c = nes::CheatEngine::parse(jstr(env, code));
    if (!c) return JNI_FALSE;
    g_nes->cheats().add(*c);
    return JNI_TRUE;
}

JNIEXPORT jint JNICALL
Java_com_nes_emulator_NesLib_activeCheats(JNIEnv*, jclass) {
    std::lock_guard<std::mutex> lk(g_mutex);
    if (!g_nes) return 0;
    return (jint)(g_nes->cheats().active_rom_cheats() + g_nes->cheats().active_ram_cheats());
}

JNIEXPORT void JNICALL
Java_com_nes_emulator_NesLib_toggleCheat(JNIEnv*, jclass) {
    std::lock_guard<std::mutex> lk(g_mutex);
    if (!g_nes) return;
    g_nes->cheats().toggle_next();
}

JNIEXPORT void JNICALL
Java_com_nes_emulator_NesLib_reset(JNIEnv*, jclass) {
    std::lock_guard<std::mutex> lk(g_mutex);
    if (!g_nes) return;
    g_nes->reset();
}

} // extern "C"
