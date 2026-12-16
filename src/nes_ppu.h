// nes_ppu.h — per-dot 2C02 PPU core.
//
// Implements the full NTSC frame timing (262 scanlines x 341 dots, odd-frame
// dot skip), the loopy v/t scroll registers with mid-frame splits, the
// background fetch pipeline with 16-bit shift registers, sprite evaluation
// (8 sprites/line + overflow flag with the hardware quirk), sprite 0 hit,
// $2007 read buffering, palette mirroring, greyscale and emphasis.
// SPDX-License-Identifier: MIT
#pragma once

#include "nes_types.h"

namespace nes {

class Bus;
class Mapper;

class PPU {
public:
    PPU() = default;
    void set_bus(Bus* b) { m_bus = b; }
    void set_mapper(Mapper* m) { m_cart = m; }
    void power_up();
    void reset();

    // Advance exactly one PPU dot. Drives the frame counter, vblank flags,
    // fetches and pixel output.
    void tick();

    // CPU register access ($2000-$2007; bus mirrors to this range).
    u8  cpu_read(u16 addr);        // addr already masked to 0-7
    void cpu_write(u16 addr, u8 v);

    // Current NMI output level (vblank flag AND nmi-enable); the core
    // performs edge detection once per CPU cycle.
    // One NMI per vblank: once the edge has fired, stay low until the
    // vblank flag clears. Games that toggle $2000 bit7 mid-vblank (the
    // 64-in-1 SMB1 NMI handler disables and re-enables NMI around its
    // work) would otherwise trigger a second, spurious NMI while the
    // vblank flag is still set, running the handler mid-frame.
    bool nmi_output() const {
        return m_vblank_flag && (m_ctrl & 0x80) != 0 && !m_nmi_fired_this_vblank;
    }
    void note_nmi_fired() { m_nmi_fired_this_vblank = true; }

    // Accessors
    Frame& frame() { return m_frame; }
    bool odd_frame = false;
    u64 frame_count = 0;

    void serialize(Serializer& s) const;
    void deserialize(Serializer& s);

    // OAM contents (for DMA writes from the bus).
    std::array<u8, 256>& oam() { return m_oam; }

    // Debug/test helpers
    u8  read_vram_direct(u16 addr);      // bypasses $2007 buffering
    void write_vram_direct(u16 addr, u8 v);
    u8  debug_mask() const { return m_mask; }
    u16 debug_v() const { return m_v; }
    int debug_scanline() const { return m_scanline; }
    int debug_dot() const { return m_dot; }
    u8  debug_nt_byte(u16 nt_addr) { return nt_read(nt_addr); }
    const std::array<u8, 4096>& nametables_raw() const { return m_nametables; }

private:
    Bus*    m_bus = nullptr;
    Mapper* m_cart = nullptr;

    // --- registers -----------------------------------------------------
    u8  m_ctrl = 0;      // $2000
    u8  m_mask = 0;      // $2001
    u8  m_status = 0;    // $2002 (last read value)
    u8  m_oam_addr = 0;  // $2003
    u8  m_read_buffer = 0; // $2007 read buffer
    bool m_write_toggle = false; // $2005/$2006 first/second write

    u16 m_v = 0, m_t = 0;
    u8  m_fine_x = 0;
    u8  m_fine_x_latched = 0; // fine-X snapshot taken at each scanline start:
                              // a mid-line $2005 write (scroll update) must
                              // not shift the remaining pixels of the line

    // --- counters ------------------------------------------------------
    int m_scanline = 0;  // 0..261
    int m_dot = 0;       // 0..340
    u64 m_dot_total = 0;

    bool m_vblank_flag = false;
    bool m_sprite0_hit = false;
    bool m_sprite_overflow = false;
    bool m_nmi_edge_prev = false;
    bool m_nmi_fired_this_vblank = false;

    // --- background pipeline -------------------------------------------
    u16 m_bg_shift_lo = 0, m_bg_shift_hi = 0;
    u16 m_at_shift_lo = 0, m_at_shift_hi = 0;
    u8  m_nt_byte = 0, m_at_byte = 0, m_pat_lo = 0, m_pat_hi = 0;
    u16 m_fetch_addr = 0;

    // --- sprites -------------------------------------------------------
    std::array<u8, 256> m_oam{};
    // Secondary sprite registers (up to 8 for the next line).
    struct SpriteRegs {
        u8 y[8]{}, tile[8]{}, attr[8]{}, x[8]{};
        u16 shift_lo[8]{}, shift_hi[8]{};
        int count = 0;
        bool zero_in_range = false;
    };
    SpriteRegs m_sprites;      // active on current scanline
    SpriteRegs m_sprites_next; // evaluated for the next scanline
    int m_sprite_eval_state = 0;
    u8  m_sprite_eval_n = 0, m_sprite_eval_m = 0;
    bool m_eval_copy_zero = false;

    // --- VRAM ----------------------------------------------------------
    std::array<u8, 4096> m_nametables{}; // 4 x 1KB
    std::array<u8, 32>  m_palette{};     // $3F00-$3F1F

    // --- output --------------------------------------------------------
    Frame m_frame;

    // --- helpers -------------------------------------------------------
    bool rendering_enabled() const { return (m_mask & 0x18) != 0; }
    bool sprite_height_16() const { return (m_ctrl & 0x20) != 0; }
    u8   sprite_size_px() const { return sprite_height_16() ? 16 : 8; }

    u8  nt_read(u16 addr);   // nametable read via mirroring + mapper
    void nt_write(u16 addr, u8 v);
    u8  palette_read(u8 idx); // with mirroring
    void palette_write(u8 idx, u8 v);

    void fetch_nt();
    void fetch_at();
    void fetch_pattern_lo();
    void fetch_pattern_hi();
    void reload_shifters();
    void update_shifters();
    void increment_x();
    void increment_y();
    void copy_horizontal();
    void copy_vertical();

    void eval_sprites_prepare(); // dot ~257: pick sprites for next line
    void fetch_sprite_patterns(int slot); // dots 257-320
    void render_pixel();         // dots 1-256 on visible lines
    void increment_vram();       // $2007 address increment (coarse during render)

    void end_scanline();
    u16 bg_pattern_addr(u8 tile, u8 fine_y) const;
};

// Convert a Frame to RGB (applies greyscale + emphasis). rgb must hold
// FRAME_W*FRAME_H*3 bytes.
void frame_to_rgb(const Frame& f, u8* rgb);

} // namespace nes
