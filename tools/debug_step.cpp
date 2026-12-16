// debug_step.cpp — quick stepping debugger for bring-up.
#include "../src/nes_core.h"
#include "../src/nes_cart.h"
#include <cstdio>
#include <vector>
using namespace nes;

int main(int argc, char** argv) {
    FILE* f = fopen(argv[1], "rb");
    std::vector<u8> file;
    u8 buf[8192]; size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) file.insert(file.end(), buf, buf + n);
    fclose(f);
    NES nes;
    nes.load_rom(file, "test");
    nes.power_up();
    long steps = argc > 2 ? atol(argv[2]) : 20;
    long every = argc > 3 ? atol(argv[3]) : 1;
    for (long i = 0; i < steps; ++i) {
        const CPU& c = nes.cpu();
        if (i % every == 0)
            printf("PC=%04X A=%02X X=%02X Y=%02X P=%02X S=%02X irq=%d frame=%d dmc=%d\n",
                   c.PC, c.A, c.X, c.Y, c.P, c.S,
                   (int)nes.bus().irq_line(), (int)nes.apu().irq_line_for_debug(),
                   (int)nes.bus().irq_line());
        nes.cpu().step();
    }
    // read some RAM
    for (u16 a = 0x20; a < 0x24; ++a)
        printf("$%04X = %02X\n", a, nes.bus().cpu_read(a));
    return 0;
}
