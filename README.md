# NES Emulator (C++17)

A from-scratch Nintendo Entertainment System emulator with a cycle-counted
CPU, per-dot PPU, full 2A03 APU, ten cartridge mappers, save states, cheat
support, and a self-testing ROM suite — no dependencies beyond a C++
compiler, the GLFW *runtime* library (for the windowed frontend) and the
bundled single-header miniaudio for sound.

```
./build.sh            # builds ./nes (windowed) and ./nes-headless
./build.sh --tests    # also generate and run the full test suite
./nes game.nes        # play (GLFW runtime library required)
./nes-headless game.nes --frames 600 --screenshot shot.bmp --wav out.wav
```

If `pkg-config` finds the GLFW dev package the frontend is linked against
it; otherwise the frontend loads `libglfw.so.3` / `libglfw.3.dylib` /
`glfw3.dll` at runtime, so only the runtime library is needed.

---

## Features

| Area | Implementation |
|---|---|
| CPU | Ricoh 2A03 (6502), cycle-counted: every bus access lands on its natural cycle — page-cross penalties, RMW double-writes, branch penalties, stack dummy reads. All 151 official opcodes plus the stable illegal ones (LAX, SAX, DCP, ISB, SLO, RLA, SRE, RRA, ANC, ALR, ARR, SBX, LAS, SHA, SHX, SHY, TAS, the NOP family, SBC $EB). JAM opcodes hang the CPU like hardware. Decimal mode is deliberately absent — the 2A03 has its BCD logic disabled. |
| PPU | 2C02, per-dot: full NTSC frame (262 scanlines × 341 dots, odd-frame dot skip), loopy v/t scroll registers with mid-frame splits, background fetch pipeline with 16-bit shift registers, sprite evaluation (8/line + overflow flag), sprite 0 hit, $2007 read buffering, palette mirroring, greyscale + emphasis, left-column clipping. |
| APU | Full 2A03: two pulse channels (duty, envelope, sweep with the negate-one quirk on pulse 1), triangle (linear counter gating), noise (15-bit LFSR, both modes), DMC (rate table, delta output unit, memory reader, IRQ), length counters, 4/5-step frame counter at the exact NTSC cycle counts, status register semantics. Mixer: nesdev pulse formula + the standard combined TND table (full scale = 1.0), two hardware high-pass filters (~90 Hz DC blocker, 440 Hz), 48 kHz output. |
| Mappers | 0 NROM, 1 MMC1 (incl. single-screen modes + PRG-RAM control), 2 UxROM, 3 CNROM, 4 MMC3 (scanline IRQ with the Punch-Out!! edge case), 7 AxROM, 9 MMC2 (both CHR latch trigger ranges), 10 MMC4, 11 Color Dreams, 66 GxROM, 225 64-in-1 multicart (address-latch register + protection SRAM). Battery-backed PRG RAM persists to `<rom>.sav`. |
| Save states | Full machine state (CPU/PPU/APU/bus/mapper/cheats) serialized with a magic + version + ROM SHA-256 check; F1 save / F2 load (`<rom>.state1`). |
| Cheats | Game Genie (6/8-letter codes, decode verified against reference codes GOSSIP and ZEXPYGLA) and RAM pokes. Load from CLI or `.cht` files; F6 cycles enable/disable. |
| Video | OpenGL 2.1 fixed pipeline, GL_NEAREST texture, integer-scaled letterboxed viewport. FPS in the window title. |
| Audio | miniaudio output at 48 kHz (bundled `src/miniaudio.h`). |

## Windows

Download `nes-emulator-windows.zip` — portable 64-bit exes (`nes.exe`,
`nes-headless.exe`) with no external DLLs, plus demo ROMs and the full
source. See `README-WINDOWS.txt` inside. Cross-compiled from these exact
sources with mingw-w64 (GLFW statically linked).

## Playing on Android

See [android/README-ANDROID.md](android/README-ANDROID.md) — a complete
Android Studio project (NDK + JNI + GLES2 + AudioTrack + touch gamepad)
that compiles the same core sources into an APK. Java/CMake verified
against the Android SDK headers; the APK itself is built on your machine.

## Controls (windowed)

| Key | Action |
|---|---|
| Arrow keys | D-pad |
| Z / X | B / A |
| Enter / Right Shift | Start / Select |
| F1 / F2 | Save / load state |
| F6 | Toggle next cheat |
| Escape | Quit |

## Cheat formats

```
SXIOPO              Game Genie code (6 or 8 letters, separators ignored)
GG:SXIOPO           explicit Game Genie form
ram:00E0=FF         RAM poke: writes are untouched, reads return FF
ram:0210=99?55      RAM poke with compare (only apply when memory == 55)
```

Codes can be passed via `--cheat "..."` (repeatable) or collected in a
`.cht` file, one code per line, `#` comments:

```
# infinite lives (SMB1)
SXIOPO
```

## Headless runner (testing / scripting)

```
nes-headless game.nes [options]
  --frames N          run N frames (default 60)
  --screenshot FILE   final frame as 24-bit BMP
  --wav FILE          generated audio as 16-bit PCM WAV
  --dump-ram FILE     dump CPU RAM $0000-$07FF after the run
  --stats             print mapper, cycles and RAM $0000-$00FF
  --hash              print SHA-256 of the final frame RGB
  --cheat CODE        add a cheat (repeatable)
  --cheat-file FILE   load cheats from a file
  --save-state F      save machine state after the run
  --load-state F      restore state before the run
  --state-test        run the determinism check (see below)
  --trace FILE        one CPU register line per frame
  --buttons A,UP      hold buttons for the whole run
```

`--state-test` saves the machine state, advances 30 frames, reloads the
state, advances the same 30 frames and compares frame hashes — the two
runs must be bit-identical, which exercises the complete serialization of
every component.

## Test suite

`tools/make_test_roms.py` assembles 13 self-testing 6502 ROMs (a small
two-pass assembler included); `tools/run_tests.sh` runs them headlessly
and verifies the RAM result protocol ($02FF=0x99 end marker, $0300=0 error
code), plus the save-state determinism and audio-output checks:

| ROM | What it proves |
|---|---|
| cpu_official | 22 sub-tests: load/store, INC/DEC flags, ADC carry+overflow, SBC borrow, decimal-mode-is-ignored, shifts, compares, BIT, stack, PHP/PLP, JSR/RTS, JMP ($xxxx) page-wrap bug, indexed addressing wrap, TXS/TSX, flag ops |
| cpu_illegal | LAX, SAX, DCP, ISB, SLO, RLA, SRE, RRA, ANC, ALR, ARR, SBX, LAS, NOP byte-lengths, SBC $EB |
| ppu_bg | palette download, nametable fill, VRAM $2007 auto-increment, background pipeline + palette rendering |
| ppu_sprites | OAM DMA, sprite rendering, sprite 0 hit detection firing mid-frame |
| mapper_unrom | bank switching through the $8000 window with a fixed last bank |
| mapper_mmc1 | MMC1 5-bit shift protocol, PRG modes 3 (16K) and 1 (32K), mirroring control |
| mapper_cnrom | CHR bank switching observed through $2007 reads |
| mapper_mmc3_irq | scanline IRQ counter: latch/reload/enable, IRQ handler acknowledgement |
| mapper_axrom | 32K bank switching with per-bank single-screen nametables |
| apu_test | $4015 length-counter status, channel enable/disable, frame IRQ counting, $4017 inhibit |
| nmi_test | NMI enabled → exactly one interrupt per video frame |
| dma_test | OAM DMA transfer + $2004 readback |
| audio_tone | continuous 440 Hz pulse + triangle for WAV verification |

## Project layout

```
src/nes_types.h    shared types, iNES parsing, serializer, palette
src/nes_cpu.*      6502 core
src/nes_ppu.*      2C02 core
src/nes_apu.*      2A03 audio core
src/nes_cart.*     cartridge + the ten mappers + SHA-256
src/nes_bus.*      memory map, controllers, OAM DMA, NMI/IRQ wiring
src/nes_cheat.*    Game Genie + RAM cheat engine
src/nes_core.*     NES machine glue, save states, battery RAM
src/nes_headless.cpp  test/scripting runner (BMP/WAV/RAM dumps)
src/nes_frontend.cpp  GLFW/OpenGL/miniaudio windowed app
src/miniaudio.h    bundled audio library (public domain)
tools/make_test_roms.py  test ROM assembler + generator
tools/run_tests.sh       test runner
tools/debug_step.cpp     instruction stepper (development)
tools/probe_ppu.cpp      PPU state probe (development)
build.sh           one-line build
```

## Accuracy notes and deliberate simplifications

- **CPU/interrupt timing**: interrupts are polled at instruction
  boundaries rather than on the hardware's second-to-last cycle; the
  one-cycle skew is invisible to virtually all commercial software.
  All bus-access *positions inside* instructions are cycle-exact.
- **OAM DMA** starts at an instruction boundary and steals 513 cycles
  (the alignment-cycle count is approximated to 1).
- **DMC fetches** read the bus directly instead of through the 8-byte
  sample buffer, and the 1-4 cycle CPU stall is not emulated.
- **MMC3 IRQ** decrements at PPU dot 260 of each rendering scanline with
  the pre-render edge case; the ACLK/fallback-CYCLE dual behaviour of
  real hardware is approximated by the scanline method.
- **Sprite overflow** sets the flag when more than 8 sprites are in range
  without reproducing the hardware's buggy evaluation walk.
- **MMC1 CHR 1K mode** approximates the $0000-$0FFF behaviour.
- NES 2.0 headers are tolerated for PRG-RAM sizing; everything else is
  treated as iNES 1.0.

## Development

The test suite is the fastest way to validate changes:

```
python3 tools/make_test_roms.py && tools/run_tests.sh
```

`tools/debug_step.cpp` steps instructions with register dumps
(`/tmp/debug_step game.nes 20`), and `tools/probe_ppu.cpp` prints PPU
internals (nametable, palette, OAM, registers) after N frames.
