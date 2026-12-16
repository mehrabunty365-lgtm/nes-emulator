// probe_ppu.cpp — inspect PPU state after running a ROM N frames.
#include "../src/nes_core.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
using namespace nes;
int main(int argc, char** argv) {
    FILE* f = fopen(argv[1], "rb");
    std::vector<u8> file; u8 buf[8192]; size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) file.insert(file.end(), buf, buf + n);
    fclose(f);
    NES nes; nes.load_rom(file, "probe"); nes.power_up();
    int frames = argc > 2 ? atoi(argv[2]) : 3;
    for (int i = 0; i < frames; ++i) nes.run_frame();
    PPU& p = nes.ppu();
    printf("mask=%02X v=%04X\n", p.debug_mask(), p.debug_v());
    printf("NT $2000 row0: ");
    for (int x = 0; x < 16; ++x) printf("%02X ", p.debug_nt_byte(0x2000 + x));
    printf("\nNT $2000 row2: ");
    for (int x = 0; x < 16; ++x) printf("%02X ", p.debug_nt_byte(0x2040 + x));
    printf("\npal: ");
    for (int i = 0; i < 8; ++i) printf("%02X ", p.read_vram_direct(0x3F00 + i));
    printf("\nframe row0 pix: ");
    Frame& fr = nes.frame();
    for (int x = 0; x < 16; ++x) printf("%02X ", fr.pix[0 * FRAME_W + x]);
    printf("\nframe row8 pix: ");
    for (int x = 0; x < 16; ++x) printf("%02X ", fr.pix[8 * FRAME_W + x]);
    printf("\n");
    // Scan the nametable for ANY non-blank tiles
    for (int row = 0; row < 30; ++row) {
        for (int col = 0; col < 32; ++col) {
            u8 t = p.read_vram_direct(0x2000 + row * 32 + col);
            if (t != 0x00)
                printf("tile %02X at row %d col %d (addr $%04X)\n",
                       t, row, col, 0x2000 + row * 32 + col);
        }
    }
    // Sprite rows sanity: unique palette indices in rows 41-48
    {
        int nonzero = 0;
        for (int y = 41; y < 49; ++y)
            for (int x = 0; x < 256; ++x)
                if (fr.pix[y * FRAME_W + x] != 0x0F) nonzero++;
        printf("sprite-band non-backdrop pixels: %d\n", nonzero);
        printf("OAM[0..7]: ");
        for (int i = 0; i < 8; ++i) printf("%02X ", p.oam()[i]);
        printf("\n");
    }
    // Optional: --read ADDR (hex) prints CPU bus reads after the run.
    for (int i = 3; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--read" && i + 1 < argc) {
            u16 addr = (u16)strtoul(argv[++i], nullptr, 16);
            printf("cpu_read $%04X = %02X\n", addr, nes.bus().cpu_read(addr));
        }
    }
    return 0;
}
