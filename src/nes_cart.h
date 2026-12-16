// nes_cart.h — cartridge (iNES) with mapper support.
//
// Supported mappers: 0 NROM, 1 MMC1, 2 UxROM, 3 CNROM, 4 MMC3, 7 AxROM,
// 9 MMC2, 10 MMC4, 11 Color Dreams, 66 GxROM, 225 64-in-1 multicart — a
// wide set that covers the majority of the licensed NTSC library.
// SPDX-License-Identifier: MIT
#pragma once

#include "nes_types.h"
#include <memory>

namespace nes {

class Mapper {
public:
    explicit Mapper(ROM rom);
    virtual ~Mapper() = default;

    // CPU side ----------------------------------------------------------
    virtual u8 cpu_read(u16 addr) = 0;
    virtual void cpu_write(u16 addr, u8 v) = 0;
    // Reads the "true" cartridge byte (Game Genie compare uses this).
    virtual u8 cpu_read_raw(u16 addr) { return cpu_read(addr); }

    // PPU side ($0000-$1FFF) ---------------------------------------------
    virtual u8 chr_read(u16 addr) = 0;
    virtual void chr_write(u16 addr, u8 v) {
        if (!m_chr_ram) return;
        m_chr[u32(addr) & 0x1FFF] = v;
    }

    // PPU timing hooks (mapper IRQs) ------------------------------------
    // Called by the PPU at scanline dot 260 of every scanline while
    // rendering is enabled (or unconditionally on pre-render, the mapper
    // decides).
    virtual void ppu_scanline_tick(bool, bool) {}
    virtual void ppu_end_of_frame() {}

    virtual u8 mirroring() const { return m_mirroring; } // 0-H,1-V,2-4scr,3-1scr
    // Physical nametable index (0-3) for a PPU address $2000-$2FFF.
    virtual u8 nametable_physical(u16 addr) const;
    virtual bool has_battery() const { return m_battery; }
    virtual bool irq_line() const { return false; }

    virtual void serialize(Serializer& s) const;
    virtual void deserialize(Serializer& s);

    const ROM& rom() const { return m_rom; }
    std::vector<u8>& prg_ram_ref() { return m_prg_ram; }
    const std::vector<u8>& prg_ram_ref() const { return m_prg_ram; }

protected:
    ROM m_rom;
    std::vector<u8> m_chr;      // CHR-ROM image or CHR-RAM buffer
    std::vector<u8> m_prg_ram;  // $6000-$7FFF (8K typical)
    u8  m_mirroring = 0;
    bool m_battery  = false;
    bool m_chr_ram  = false;
    bool m_prg_ram_enabled = true; // $6000 region readable/writable
    bool m_prg_ram_writable = true;
};

std::unique_ptr<Mapper> make_mapper(ROM rom);

// SHA-256 of an arbitrary buffer (used for frame/test hashes).
std::string sha256_hex_buf(const u8* data, size_t len);

// -----------------------------------------------------------------------
// Mapper 0 — NROM (also used as base for small banks)
// -----------------------------------------------------------------------
class Mapper0 : public Mapper {
public:
    using Mapper::Mapper;
    u8 cpu_read(u16 addr) override;
    void cpu_write(u16 addr, u8 v) override;
    u8 chr_read(u16 addr) override;
};

// -----------------------------------------------------------------------
// Mapper 1 — MMC1
// -----------------------------------------------------------------------
class Mapper1 : public Mapper {
public:
    using Mapper::Mapper;
    u8 cpu_read(u16 addr) override;
    void cpu_write(u16 addr, u8 v) override;
    u8 chr_read(u16 addr) override;
    u8 nametable_physical(u16 addr) const override;
    void serialize(Serializer& s) const override;
    void deserialize(Serializer& s) override;
protected:
    u8 m_shift = 0;      // 5-bit shift register
    u8 m_shift_count = 0;
    u8 m_ctrl = 0x1C;    // PRG mode 3, CHR mode 4 on power-up
    u8 m_chr0 = 0, m_chr1 = 0;
    u8 m_prg = 0;
    u8 m_prg_ram_ctrl = 0;
    u8 m_single_page = 0; // single-screen page select (ctrl modes 0/1)
    void apply_ctrl();
};

// -----------------------------------------------------------------------
// Mapper 2 — UxROM (UNROM / UOROM): 16K switchable at $8000, fixed last
// bank at $C000, bus conflicts ignored (most games wire them away).
// -----------------------------------------------------------------------
class Mapper2 : public Mapper {
public:
    using Mapper::Mapper;
    u8 cpu_read(u16 addr) override;
    void cpu_write(u16 addr, u8 v) override;
    u8 chr_read(u16 addr) override;
protected:
    u8 m_bank = 0;
};

// -----------------------------------------------------------------------
// Mapper 3 — CNROM: 8K CHR banks
// -----------------------------------------------------------------------
class Mapper3 : public Mapper {
public:
    using Mapper::Mapper;
    u8 cpu_read(u16 addr) override;
    void cpu_write(u16 addr, u8 v) override;
    u8 chr_read(u16 addr) override;
protected:
    u8 m_bank = 0;
};

// -----------------------------------------------------------------------
// Mapper 4 — MMC3 (TxROM) with scanline IRQ
// -----------------------------------------------------------------------
class Mapper4 : public Mapper {
public:
    using Mapper::Mapper;
    u8 cpu_read(u16 addr) override;
    void cpu_write(u16 addr, u8 v) override;
    u8 chr_read(u16 addr) override;
    void chr_write(u16 addr, u8 v) override;
    void ppu_scanline_tick(bool rendering_enabled, bool prerender) override;
    bool irq_line() const override { return m_irq_pending; }
    void serialize(Serializer& s) const override;
    void deserialize(Serializer& s) override;
    // Test hook: current select register + R0-R7 values.
    void debug_banks(u8& sel, u8 (&out)[8]) const {
        sel = m_bank_select;
        for (int i = 0; i < 8; ++i) out[i] = m_banks[i];
    }
protected:
    u8 m_bank_select = 0;
    // MMC3 power-up bank register defaults (as emulated by reference
    // emulators); games that render before their first bank write rely on
    // these being non-zero.
    std::array<u8, 8> m_banks{0, 2, 4, 5, 6, 7, 0, 1};
    u8 m_mirroring_ctrl = 0;
    bool m_chr_mode_2k = false;  // false: two 2K banks; true: four 1K banks
    u8 m_irq_latch = 0;
    u8 m_irq_counter = 0;
    bool m_irq_enabled = false;
    bool m_irq_pending = false;
    bool m_irq_reload = true;    // next decrement reloads from latch
    // Edge-case support (Punch-Out!!): decrement skipped on pre-render
    // when the counter was disabled right before the scanline.
    bool m_irq_enabled_prev = false;
};

// -----------------------------------------------------------------------
// Mapper 7 — AxROM: 32K switchable, single-screen mirroring selected by
// the two low bits of the bank register.
// -----------------------------------------------------------------------
class Mapper7 : public Mapper {
public:
    using Mapper::Mapper;
    u8 cpu_read(u16 addr) override;
    void cpu_write(u16 addr, u8 v) override;
    u8 chr_read(u16 addr) override;
    u8 nametable_physical(u16 addr) const override;
    u8 mirroring() const override { return 3; }
protected:
    u8 m_bank = 0;
};

// -----------------------------------------------------------------------
// Mapper 9 — MMC2 (PxROM, Punch-Out!!): 4 CHR latches triggered by tile
// fetch ranges $0FD8-$0FDF / $0FE0-$0FEF (latch 0) and $1FD8.. / $1FE0..
// (latch 1).
// -----------------------------------------------------------------------
class Mapper9 : public Mapper {
public:
    using Mapper::Mapper;
    u8 cpu_read(u16 addr) override;
    void cpu_write(u16 addr, u8 v) override;
    u8 chr_read(u16 addr) override;
    void serialize(Serializer& s) const override;
    void deserialize(Serializer& s) override;
protected:
    u8 m_prg_bank = 0;
    std::array<u8, 4> m_chr_banks{}; // [FD0, FE0, FD1, FE1]
    u8 m_latch0 = 0; // selects m_chr_banks[0] or [1]
    u8 m_latch1 = 0; // selects m_chr_banks[2] or [3]
};

// -----------------------------------------------------------------------
// Mapper 10 — MMC4 (FxROM): like MMC2 but latch triggers only match
// $FD8/$FE8 pattern ranges; used by Fire Emblem / Famicom Wars.
// -----------------------------------------------------------------------
class Mapper10 : public Mapper9 {
public:
    using Mapper9::Mapper9;
    u8 chr_read(u16 addr) override;
    void chr_write(u16 addr, u8 v) override;
};

// -----------------------------------------------------------------------
// Mapper 11 — Color Dreams: 32K PRG switch + 8K CHR switch
// -----------------------------------------------------------------------
class Mapper11 : public Mapper {
public:
    using Mapper::Mapper;
    u8 cpu_read(u16 addr) override;
    void cpu_write(u16 addr, u8 v) override;
    u8 chr_read(u16 addr) override;
protected:
    u8 m_bank = 0;
};

// -----------------------------------------------------------------------
// Mapper 66 — GxROM (MHROM): 32K PRG switch + 8K CHR switch
// -----------------------------------------------------------------------
class Mapper66 : public Mapper {
public:
    using Mapper::Mapper;
    u8 cpu_read(u16 addr) override;
    void cpu_write(u16 addr, u8 v) override;
    u8 chr_read(u16 addr) override;
protected:
    u8 m_bank = 0;
};

// -----------------------------------------------------------------------
// Mapper 225 — 64-in-1 / multicart (same hardware as mapper 255). Writes
// anywhere in $8000-$FFFF latch a register encoded in the ADDRESS itself:
//   A14 chip select (bank bit 6), A13 mirroring (1 = horizontal),
//   A12 PRG mode (1 = 16K banks, 0 = 32K pair), A11-A6 PRG bank, A5-A0
//   CHR bank. Some carts also expose a 4-byte protection SRAM at
//   $5800-$5FFF. Inner games are mostly NROM, so 16K mode mirrors one
//   16K bank into both halves.
// -----------------------------------------------------------------------
class Mapper225 : public Mapper {
public:
    using Mapper::Mapper;
    u8 cpu_read(u16 addr) override;
    void cpu_write(u16 addr, u8 v) override;
    u8 chr_read(u16 addr) override;
    u8 nametable_physical(u16 addr) const override;
    void serialize(Serializer& s) const override;
    void deserialize(Serializer& s) override;
    // Test hook: chip/prg16k/prg_bank/chr_bank/mirroring packed for printing.
    void debug_banks(u8& sel, u8 (&out)[8]) const {
        sel = u8(m_chip << 7 | m_prg_16k << 6 | m_horizontal << 5);
        out[0] = m_prg_bank; out[1] = m_chr_bank;
        for (int i = 2; i < 8; ++i) out[i] = 0;
    }
protected:
    u8  m_prg_bank  = 0;
    u8  m_chr_bank  = 0;
    bool m_prg_16k  = false;   // A12
    bool m_chip     = false;   // A14
    bool m_horizontal = false; // A13
    std::array<u8, 4> m_prot{}; // $5800-$5FFF protection SRAM
};

} // namespace nes
