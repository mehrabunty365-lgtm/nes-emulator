// nes_headless.cpp — headless runner: runs a ROM without a window, dumps
// screenshots (BMP), audio (WAV), RAM dumps and CPU traces. This is the
// test harness driver and also works for scripted usage (CI, bots).
//
// Usage: nes-headless game.nes [options]
//   --frames N          run N frames (default 60)
//   --screenshot FILE   write the final frame as 24-bit BMP
//   --wav FILE          dump all generated audio as 16-bit PCM WAV
//   --dump-ram FILE     dump CPU RAM ($0000-$07FF) after the run
//   --stats             print test-result RAM area ($0000-$00FF) summary
//   --cheat CODE        add a cheat code (Game Genie or ram:ADDR=VAL)
//   --cheat-file FILE   load cheats from a file
//   --save-state FILE   save state after the run
//   --load-state FILE   load state before the run
//   --state-test        run a determinism check (save, advance, reload)
//   --hash              print SHA-256 of the final frame RGB
//   --trace FILE        write a CPU trace (PC/A/X/Y/P/S/cycle per op)
//   --buttons LIST      hold buttons for the whole run, e.g. "A,UP"
//   --seed N            (reserved) future random input scripts
// SPDX-License-Identifier: MIT
#include "nes_core.h"
#include <map>
#include <cstdlib>
#include "nes_cart.h"
#include "nes_cpu.h"
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <fstream>

using namespace nes;

static void write_bmp(const char* path, const u8* rgb, int w, int h) {
    FILE* f = fopen(path, "wb");
    if (!f) { fprintf(stderr, "cannot open %s\n", path); return; }
    int row_bytes = (w * 3 + 3) & ~3;
    u32 data_size = u32(row_bytes * h);
    u32 file_size = 54 + data_size;
    u8 hdr[54] = {0};
    hdr[0] = 'B'; hdr[1] = 'M';
    auto put32 = [&](int off, u32 v) {
        hdr[off] = u8(v); hdr[off+1] = u8(v >> 8);
        hdr[off+2] = u8(v >> 16); hdr[off+3] = u8(v >> 24);
    };
    put32(2, file_size); put32(10, 54); put32(14, 40);
    put32(18, u32(w)); put32(22, u32(h));
    hdr[26] = 1; hdr[28] = 24;
    put32(34, data_size);
    put32(38, 2835); put32(42, 2835);
    fwrite(hdr, 1, 54, f);
    std::vector<u8> row(row_bytes, 0);
    for (int y = h - 1; y >= 0; --y) {
        for (int x = 0; x < w; ++x) {
            row[x*3+0] = rgb[(size_t)y * w * 3 + x * 3 + 2]; // B
            row[x*3+1] = rgb[(size_t)y * w * 3 + x * 3 + 1]; // G
            row[x*3+2] = rgb[(size_t)y * w * 3 + x * 3 + 0]; // R
        }
        fwrite(row.data(), 1, row_bytes, f);
    }
    fclose(f);
}

static void write_wav(const char* path, const std::vector<float>& samples) {
    FILE* f = fopen(path, "wb");
    if (!f) { fprintf(stderr, "cannot open %s\n", path); return; }
    u32 data_size = u32(samples.size() * 2);
    u8 hdr[44] = {0};
    hdr[0]='R'; hdr[1]='I'; hdr[2]='F'; hdr[3]='F';
    u32 file_size = 36 + data_size;
    auto put32 = [&](int off, u32 v) {
        hdr[off] = u8(v); hdr[off+1] = u8(v >> 8);
        hdr[off+2] = u8(v >> 16); hdr[off+3] = u8(v >> 24);
    };
    auto put16 = [&](int off, u16 v) { hdr[off] = u8(v); hdr[off+1] = u8(v >> 8); };
    put32(4, file_size);
    hdr[8]='W'; hdr[9]='A'; hdr[10]='V'; hdr[11]='E';
    hdr[12]='f'; hdr[13]='m'; hdr[14]='t'; hdr[15]=' ';
    put32(16, 16); put16(20, 1); put16(22, 1);
    put32(24, SAMPLE_RATE); put32(28, SAMPLE_RATE * 2);
    put16(32, 2); put16(34, 16);
    hdr[36]='d'; hdr[37]='a'; hdr[38]='t'; hdr[39]='a';
    put32(40, data_size);
    fwrite(hdr, 1, 44, f);
    for (float s : samples) {
        if (s > 1) s = 1;
        if (s < -1) s = -1;
        s16 v = s16(s * 32767);
        u8 b[2] = { u8(v & 0xFF), u8((u16(v) >> 8) & 0xFF) };
        fwrite(b, 1, 2, f);
    }
    fclose(f);
}

static bool parse_button(const std::string& name, ControllerButton& out) {
    static const struct { const char* n; ControllerButton b; } map[] = {
        {"A", BTN_A}, {"B", BTN_B}, {"SELECT", BTN_SELECT}, {"START", BTN_START},
        {"UP", BTN_UP}, {"DOWN", BTN_DOWN}, {"LEFT", BTN_LEFT}, {"RIGHT", BTN_RIGHT},
    };
    for (auto& m : map)
        if (name == m.n) { out = m.b; return true; }
    return false;
}

// Expose CPU RAM for the dump/stats options (test harness helper).
std::vector<u8> nes_read_ram(NES& nes);
std::vector<u8> nes_read_vram(NES& nes);
std::vector<u8> nes_render_nt_bottom(NES& nes);

static void print_usage() {
    fprintf(stderr, "usage: nes-headless game.nes [options]\n"
                    "  try --frames 120 --screenshot out.bmp --wav out.wav --stats\n");
}

int main(int argc, char** argv) {
    if (argc < 2) { print_usage(); return 2; }
    std::string rom_path;
    int frames = 60;
    std::string screenshot, wav_path, dump_ram, stats_flag, save_state_path,
                load_state_path, trace_path, hash_flag, buttons, cheat_file, press,
                shot_dir, dump_vram, dump_nt, dump_wram, dump_chr;
    int shot_every = 0;
    std::vector<std::string> cheat_codes;
    bool state_test = false;

    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&]() -> std::string {
            if (i + 1 >= argc) { fprintf(stderr, "missing value for %s\n", a.c_str()); exit(2); }
            return argv[++i];
        };
        if (a == "--frames") frames = std::atoi(next().c_str());
        else if (a == "--press") press = next();
        else if (a == "--shot-every") shot_every = std::atoi(next().c_str());
        else if (a == "--shot-dir") shot_dir = next();
        else if (a == "--screenshot") screenshot = next();
        else if (a == "--wav") wav_path = next();
        else if (a == "--dump-ram") dump_ram = next();
        else if (a == "--dump-vram") dump_vram = next();
        else if (a == "--dump-nt") dump_nt = next();     // raw PPU VRAM $2000-$2FFF
        else if (a == "--dump-wram") dump_wram = next(); // cart WRAM $6000-$7FFF
        else if (a == "--dump-chr") dump_chr = next();   // current 8K pattern table
        else if (a == "--stats") stats_flag = "1";
        else if (a == "--cheat") cheat_codes.push_back(next());
        else if (a == "--cheat-file") cheat_file = next();
        else if (a == "--save-state") save_state_path = next();
        else if (a == "--load-state") load_state_path = next();
        else if (a == "--state-test") state_test = true;
        else if (a == "--hash") hash_flag = "1";
        else if (a == "--trace") trace_path = next();
        else if (a == "--buttons") buttons = next();
        else if (!rom_path.empty()) { fprintf(stderr, "unexpected argument %s\n", a.c_str()); return 2; }
        else rom_path = a;
    }
    if (rom_path.empty()) { print_usage(); return 2; }

    // Read ROM file.
    FILE* f = fopen(rom_path.c_str(), "rb");
    if (!f) { fprintf(stderr, "cannot open ROM %s\n", rom_path.c_str()); return 1; }
    std::vector<u8> file;
    u8 buf[8192];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) file.insert(file.end(), buf, buf + n);
    fclose(f);

    NES nes;
    try {
        nes.load_rom(file, rom_path);
    } catch (const EmuError& e) {
        fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }

    for (const auto& c : cheat_codes) {
        if (auto ch = CheatEngine::parse(c)) nes.cheats().add(*ch);
        else fprintf(stderr, "warning: cannot parse cheat '%s'\n", c.c_str());
    }
    if (!cheat_file.empty())
        for (const auto& ch : CheatEngine::parse_file(cheat_file))
            nes.cheats().add(ch);

    // Optional held buttons.
    std::vector<ControllerButton> held;
    {
        std::string item;
        for (size_t i = 0; i <= buttons.size(); ++i) {
            if (i == buttons.size() || buttons[i] == ',') {
                ControllerButton b;
                if (!item.empty() && parse_button(item, b)) held.push_back(b);
                item.clear();
            } else item += buttons[i];
        }
        for (auto b : held) nes.set_button(0, b, true);
    }

    nes.power_up();
    if (!load_state_path.empty()) {
        std::string err;
        if (!nes.load_state(load_state_path, err)) {
            fprintf(stderr, "error: %s\n", err.c_str());
            return 1;
        }
    }

    // Battery RAM (if the cart has it).
    {
        std::string base = rom_path.substr(0, rom_path.find_last_of('.'));
        nes.load_battery_ram(base + ".sav");
    }

    std::ofstream trace;
    if (!trace_path.empty()) trace.open(trace_path);

    for (int fi = 0; fi < frames; ++fi) {
        // --press "START@300_10,A@600_5": hold BTN for dur frames from start.
        // Multiple windows for the same button OR together (a later token
        // must not clear an earlier one's press on frames outside its own
        // window).
        if (!press.empty()) {
            unsigned pressed_mask = 0;
            size_t p = 0;
            while (p <= press.size()) {
                size_t comma = press.find(',', p);
                std::string tok = press.substr(p, comma == std::string::npos ? std::string::npos : comma - p);
                size_t at = tok.find('@'), us = tok.find('_', at);
                if (at != std::string::npos) {
                    int start = std::atoi(tok.c_str() + at + 1);
                    int dur = us == std::string::npos ? 1 : std::atoi(tok.c_str() + us + 1);
                    static const std::map<std::string, int> bm = {
                        {"A",0},{"B",1},{"SELECT",2},{"START",3},
                        {"UP",4},{"DOWN",5},{"LEFT",6},{"RIGHT",7}};
                    auto it = bm.find(tok.substr(0, at));
                    if (it != bm.end() && fi >= start && fi < start + dur)
                        pressed_mask |= 1u << it->second;
                }
                if (comma == std::string::npos) break;
                p = comma + 1;
            }
            for (int b = 0; b < 8; ++b)
                nes.set_button(0, ControllerButton(b), (pressed_mask >> b) & 1);
        }
        nes.run_frame();
        if (shot_every > 0 && !shot_dir.empty() && fi % shot_every == 0) {
            char pth[256];
            snprintf(pth, sizeof pth, "%s/f%06d.bmp", shot_dir.c_str(), fi);
            Frame fr = nes.frame();
            u8 rgb2[FRAME_W * FRAME_H * 3];
            frame_to_rgb(fr, rgb2);
            write_bmp(pth, rgb2, FRAME_W, FRAME_H);
        }
        if (getenv("NES_PC_DEBUG") && fi % 30 == 0) {
            const CPU& c = nes.cpu();
            fprintf(stderr, "f%d PC=$%04X A=%02X X=%02X Y=%02X\n", fi, c.PC, c.A, c.X, c.Y);
        }
        if (trace.is_open()) {
            const CPU& c = nes.cpu();
            trace << c.PC << " A:" << std::hex << int(c.A) << " X:" << int(c.X)
                  << " Y:" << int(c.Y) << " P:" << int(c.P) << " S:" << int(c.S)
                  << " cyc:" << std::dec << c.total_cycles << "\n";
        }
    }

    if (state_test) {
        // Determinism check: save, advance 30 frames, hash; reload, run the
        // same 30 frames, hash. Both must match.
        std::vector<u8> st = nes.save_state_bytes();
        for (int i = 0; i < 30; ++i) nes.run_frame();
        Frame fA = nes.frame();
        nes.load_state_bytes(st);
        for (int i = 0; i < 30; ++i) nes.run_frame();
        Frame fB = nes.frame();
        u8 rgbA[FRAME_W * FRAME_H * 3], rgbB[FRAME_W * FRAME_H * 3];
        frame_to_rgb(fA, rgbA);
        frame_to_rgb(fB, rgbB);
        std::string hA = sha256_hex_buf(rgbA, sizeof(rgbA));
        std::string hB = sha256_hex_buf(rgbB, sizeof(rgbB));
        printf("state-test: %s\n  A %s\n  B %s\n", (hA == hB) ? "PASS" : "FAIL",
               hA.c_str(), hB.c_str());
        return hA == hB ? 0 : 1;
    }

    u8 rgb[FRAME_W * FRAME_H * 3];
    frame_to_rgb(nes.frame(), rgb);

    if (!screenshot.empty()) write_bmp(screenshot.c_str(), rgb, FRAME_W, FRAME_H);

    if (!wav_path.empty()) {
        std::vector<float> samples;
        nes.drain_audio(samples);
        write_wav(wav_path.c_str(), samples);
        printf("audio: %zu samples (%.2f s)\n", samples.size(),
               samples.size() / double(SAMPLE_RATE));
    }

    if (!hash_flag.empty())
        printf("frame-hash: %s\n", sha256_hex_buf(rgb, sizeof(rgb)).c_str());

    if (!dump_ram.empty()) {
        FILE* rf = fopen(dump_ram.c_str(), "wb");
        if (rf) {
            std::vector<u8> ram = nes_read_ram(nes);
            fwrite(ram.data(), 1, ram.size(), rf);
            fclose(rf);
        }
    }

    if (!dump_vram.empty()) {
        FILE* rf = fopen(dump_vram.c_str(), "wb");
        if (rf) {
            std::vector<u8> vram = nes_render_nt_bottom(nes);
            fwrite(vram.data(), 1, vram.size(), rf);
            fclose(rf);
        }
    }

    if (!dump_nt.empty()) {
        FILE* rf = fopen(dump_nt.c_str(), "wb");
        if (rf) {
            // raw 4KB: physical pages 0-3, 1KB each (bypasses mirroring)
            const auto& raw = nes.ppu().nametables_raw();
            fwrite(raw.data(), 1, raw.size(), rf);
            fclose(rf);
        }
    }

    if (!dump_wram.empty()) {
        FILE* rf = fopen(dump_wram.c_str(), "wb");
        if (rf) {
            const std::vector<u8>& w = nes.cart().prg_ram_ref();
            fwrite(w.data(), 1, w.size(), rf);
            fclose(rf);
        }
    }

    if (!dump_chr.empty()) {
        FILE* rf = fopen(dump_chr.c_str(), "wb");
        if (rf) {
            for (u32 a = 0; a < 0x2000; ++a)
                fputc(nes.cart().chr_read(u16(a)), rf);
            fclose(rf);
        }
    }

    if (!stats_flag.empty()) {
        std::vector<u8> ram = nes_read_ram(nes);
        printf("mapper: %u  frames: %d  cpu cycles: %llu\n",
               nes.rom().mapper, frames,
               (unsigned long long)nes.cpu().total_cycles);
        printf("ram $0000-$00FF:\n");
        for (int row = 0; row < 16; ++row) {
            printf("  %02X:", row * 16);
            for (int col = 0; col < 16; ++col)
                printf(" %02X", ram[row * 16 + col]);
            printf("\n");
        }
    }

    if (!save_state_path.empty()) {
        std::string err;
        if (!nes.save_state(save_state_path, err)) {
            fprintf(stderr, "error: %s\n", err.c_str());
            return 1;
        }
    }

    {
        std::string base = rom_path.substr(0, rom_path.find_last_of('.'));
        nes.save_battery_ram(base + ".sav");
    }
    return 0;
}

// Expose CPU RAM for the dump/stats options above (test harness helper).
std::vector<u8> nes_read_ram(NES& nes) {
    std::vector<u8> out;
    out.reserve(0x800);
    for (u16 a = 0; a < 0x800; ++a) out.push_back(nes.bus().cpu_read(a));
    return out;
}

std::vector<u8> nes_read_vram(NES& nes) {
    std::vector<u8> out;
    out.reserve(0x1000);
    for (u16 a = 0; a < 0x1000; ++a) out.push_back(nes.ppu().read_vram_direct(a));
    return out;
}

// Decode tile rows 24-31 of nametable page 0 ($2000, through mirroring)
// using the live CHR banks (debug harness helper for split diagnosis).
std::vector<u8> nes_render_nt_bottom(NES& nes) {
    std::vector<u8> img(256 * 64, 0);
    PPU& ppu = nes.ppu();
    for (int row = 24; row < 32; ++row)
        for (int col = 0; col < 32; ++col) {
            u8 tile = ppu.read_vram_direct(u16(0x2000 + row * 32 + col));
            for (int py = 0; py < 8; ++py) {
                u8 lo = nes.cart().chr_read(tile * 16 + py);
                u8 hi = nes.cart().chr_read(tile * 16 + py + 8);
                int y = (row - 24) * 8 + py;
                u8* out = &img[y * 256];
                for (int px = 0; px < 8; ++px) {
                    int bit = 7 - px;
                    u8 v = (u8)(((lo >> bit) & 1) | (((hi >> bit) & 1) << 1));
                    out[col * 8 + px] = u8(v * 85);
                }
            }
        }
    return img;
}
