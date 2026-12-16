// nes_ppu.cpp — 2C02 PPU implementation.
// SPDX-License-Identifier: MIT
#include "nes_ppu.h"
#include <cstdlib>
#include <cstdio>
#include "nes_bus.h"
#include "nes_cart.h"

namespace nes {

void PPU::power_up() {
    m_ctrl = 0; m_mask = 0; m_status = 0;
    m_oam_addr = 0;
    m_read_buffer = 0;
    m_write_toggle = false;
    m_v = m_t = 0;
    m_fine_x = 0;
    m_scanline = 0; m_dot = 0;
    m_vblank_flag = false;
    m_sprite0_hit = false;
    m_sprite_overflow = false;
    m_nmi_edge_prev = false;
    m_nametables.fill(0);
    m_palette.fill(0);
    m_oam.fill(0xFF);
    m_bg_shift_lo = m_bg_shift_hi = m_at_shift_lo = m_at_shift_hi = 0;
    m_nt_byte = m_at_byte = m_pat_lo = m_pat_hi = 0;
    m_sprites = SpriteRegs{};
    m_sprites_next = SpriteRegs{};
    odd_frame = false;
    frame_count = 0;
}

void PPU::reset() {
    // RESET: $2000/$2001/$2005/$2006 cleared; vblank flag may stay set.
    m_ctrl = 0;
    m_mask = 0;
    m_write_toggle = false;
    m_t = 0;
    // PPUSTATUS vblank, sprite0, overflow cleared per nesdev (some keep vblank).
    m_vblank_flag = false;
    m_sprite0_hit = false;
    m_sprite_overflow = false;
}

// -----------------------------------------------------------------------
// VRAM helpers
// -----------------------------------------------------------------------
u8 PPU::nt_read(u16 addr) {
    addr &= 0x0FFF;
    u8 table = m_cart->nametable_physical(u16(0x2000 | (addr & 0x0FFF)));
    return m_nametables[table * 1024 + (addr & 0x3FF)];
}
void PPU::nt_write(u16 addr, u8 v) {
    addr &= 0x0FFF;
    u8 table = m_cart->nametable_physical(u16(0x2000 | (addr & 0x0FFF)));
    m_nametables[table * 1024 + (addr & 0x3FF)] = v;
}

u8 PPU::palette_read(u8 idx) {
    idx &= 0x1F;
    if ((idx & 7) == 0) idx &= 0x0F; // $3F04/$3F08/$3F0C mirror $3F00
    return m_palette[idx];
}
void PPU::palette_write(u8 idx, u8 v) {
    idx &= 0x1F;
    if ((idx & 7) == 0) idx &= 0x0F;
    if (getenv("NES_PAL_DEBUG")) { // test hook: trace game palette writes
        static int dbg_frame = 0, dbg_last_sl = -1;
        if (m_scanline < dbg_last_sl) ++dbg_frame;
        dbg_last_sl = m_scanline;
        fprintf(stderr, "PAL f%d sl%d $%02X=%02X\n", dbg_frame, m_scanline, idx, v);
    }
    m_palette[idx] = v;
}

u8 PPU::read_vram_direct(u16 addr) {
    if (addr >= 0x3F00) return palette_read(u8(addr));
    if (addr >= 0x2000) return nt_read(addr);
    return m_cart->chr_read(addr & 0x1FFF);
}
void PPU::write_vram_direct(u16 addr, u8 v) {
    if (addr >= 0x3F00) { palette_write(u8(addr), v); return; }
    if (addr >= 0x2000) {
        if (getenv("NES_NT_DEBUG")) { // test hook: nametable/attr writes
            static int dbg_frame = 0, dbg_last_sl = -1;
            if (m_scanline < dbg_last_sl) ++dbg_frame;
            dbg_last_sl = m_scanline;
            fprintf(stderr, "NT f%d sl%d $%04X=%02X\n", dbg_frame, m_scanline, addr, v);
        }
        nt_write(addr, v);
        return;
    }
    m_cart->chr_write(addr & 0x1FFF, v);
}

// -----------------------------------------------------------------------
// CPU register interface
// -----------------------------------------------------------------------
u8 PPU::cpu_read(u16 addr) {
    addr &= 7;
    switch (addr) {
        case 2: {
            // Reading $2002 clears the vblank flag and the write toggle.
            u8 v = u8((m_vblank_flag ? 0x80 : 0) |
                      (m_sprite0_hit ? 0x40 : 0) |
                      (m_sprite_overflow ? 0x20 : 0) |
                      (m_v & 0x1F));
            m_vblank_flag = false;
            m_write_toggle = false;
            m_status = v;
            return v;
        }
        case 4: return m_oam[m_oam_addr]; // OAM data read
        case 7: {
            u16 a = m_v & 0x3FFF;
            u8 out;
            if (a >= 0x3F00) {
                // palette reads are immediate; buffer gets NT underneath
                out = palette_read(u8(a & 0x1F));
                m_read_buffer = nt_read(a & 0x2FFF); // NT mirror at $3F00+
            } else {
                out = m_read_buffer;
                m_read_buffer = read_vram_direct(a);
            }
            increment_vram();
            return out;
        }
        default: return 0; // write-only
    }
}

void PPU::cpu_write(u16 addr, u8 v) {
    addr &= 7;
    switch (addr) {
        case 0:
            {
                static bool dbg_io = getenv("NES_PPU_DEBUG") != nullptr;
                if (dbg_io && m_scanline < 240 && m_scanline > 0)
                    fprintf(stderr, "W0 f%llu sl%d dot%d %02X\n",
                            (unsigned long long)frame_count, m_scanline, m_dot, v);
                extern u16 g_dbg_cpu_pc;
                static bool dbg_w0 = getenv("NES_W0PC_DEBUG") != nullptr;
                if (dbg_w0 && m_scanline < 240 && m_scanline > 0)
                    fprintf(stderr, "W0PC f%llu sl%d dot%d %02X pc=%04X\n",
                            (unsigned long long)frame_count, m_scanline, m_dot,
                            v, g_dbg_cpu_pc);
            }
            m_ctrl = v;
            m_t = u16((m_t & 0x73FF) | ((v & 3) << 10)); // nametable select
            break;
        case 1:
            m_mask = v;
            m_frame.greyscale = (v & 1) != 0;
            m_frame.emphasis = { u8((v >> 5) & 1), u8((v >> 6) & 1), u8((v >> 7) & 1) };
            break;
        case 3: m_oam_addr = v; break;
        case 4:
            m_oam[m_oam_addr] = v;
            m_oam_addr++;
            break;
        case 5: // scroll
            {
                static bool dbg_io = getenv("NES_PPU_DEBUG") != nullptr;
                if (dbg_io && m_scanline < 240)
                    fprintf(stderr, "W5 f%llu sl%d dot%d %02X\n",
                            (unsigned long long)frame_count, m_scanline, m_dot, v);
            }
            if (!m_write_toggle) {
                m_fine_x = u8(v & 7);
                m_t = u16((m_t & 0x7FE0) | (v >> 3));
                m_write_toggle = true;
            } else {
                m_t = u16((m_t & 0x0C1F) | ((v & 7) << 12) | ((v & 0xF8) << 2));
                m_write_toggle = false;
            }
            break;
        case 6: // address
            {
                static bool dbg_io = getenv("NES_PPU_DEBUG") != nullptr;
                if (dbg_io && m_scanline < 240)
                    fprintf(stderr, "W6 f%llu sl%d dot%d %02X\n",
                            (unsigned long long)frame_count, m_scanline, m_dot, v);
            }
            if (!m_write_toggle) {
                m_t = u16((m_t & 0x00FF) | ((v & 0x3F) << 8));
                m_write_toggle = true;
            } else {
                m_t = u16((m_t & 0x7F00) | v);
                m_v = m_t;
                m_write_toggle = false;
            }
            break;
        case 7:
            write_vram_direct(m_v & 0x3FFF, v);
            increment_vram();
            break;
    }
}

void PPU::increment_vram() {
    // During active rendering, $2007 access also nudges the coarse X/Y.
    bool during_render = rendering_enabled() &&
                         ((m_scanline < 240) || m_scanline == 261);
    if (during_render) {
        // Coarse-X increment (same logic as the fetch pipeline).
        if ((m_v & 0x001F) == 31) { m_v &= ~0x001Fu; m_v ^= 0x0400u; }
        else m_v += 1;
    } else {
        m_v = u16(m_v + ((m_ctrl & 4) ? 32 : 1));
    }
}

// -----------------------------------------------------------------------
// Background fetch pipeline
// -----------------------------------------------------------------------
u16 PPU::bg_pattern_addr(u8 tile, u8 fine_y) const {
    return u16(tile * 16 + fine_y + ((m_ctrl & 0x10) ? 0x1000 : 0));
}

void PPU::fetch_nt() {
    m_nt_byte = nt_read(0x2000 | (m_v & 0x0FFF));
}

void PPU::fetch_at() {
    u16 addr = 0x23C0 | (m_v & 0x0C00) | ((m_v >> 4) & 0x38) | ((m_v >> 2) & 0x07);
    u8 b = nt_read(addr);
    u8 shift = u8(((m_v >> 4) & 4) | (m_v & 2));
    m_at_byte = u8((b >> shift) & 3);
}

void PPU::fetch_pattern_lo() {
    static bool dbg_pat = getenv("NES_PAT_DEBUG") != nullptr;
    if (dbg_pat && m_scanline < 40 && (m_dot & 7) == 5)
        fprintf(stderr, "PAT f%llu sl%d tile=%02X v=%04X ctrl=%02X addr=%04X\n",
                (unsigned long long)frame_count, m_scanline, m_nt_byte,
                m_v, m_ctrl, bg_pattern_addr(m_nt_byte, u8(m_v >> 12)));
    m_pat_lo = m_cart->chr_read(bg_pattern_addr(m_nt_byte, u8(m_v >> 12)));
}
void PPU::fetch_pattern_hi() {
    m_pat_hi = m_cart->chr_read(bg_pattern_addr(m_nt_byte, u8(m_v >> 12)) + 8);
}

void PPU::reload_shifters() {
    static bool dbg_rl = getenv("NES_RL_DEBUG") != nullptr;
    if (dbg_rl && m_scanline >= 16 && m_scanline < 40)
        fprintf(stderr, "RL f%llu sl%d dot%d lo=%02X hi=%02X nt=%02X\n",
                (unsigned long long)frame_count, m_scanline, m_dot,
                m_pat_lo, m_pat_hi, m_nt_byte);
    m_bg_shift_lo = u16((m_bg_shift_lo & 0xFF00) | m_pat_lo);
    m_bg_shift_hi = u16((m_bg_shift_hi & 0xFF00) | m_pat_hi);
    m_at_shift_lo = u16((m_at_shift_lo & 0xFF00) | ((m_at_byte & 1) ? 0xFF : 0x00));
    m_at_shift_hi = u16((m_at_shift_hi & 0xFF00) | ((m_at_byte & 2) ? 0xFF : 0x00));
}

void PPU::update_shifters() {
    m_bg_shift_lo <<= 1;
    m_bg_shift_hi <<= 1;
    m_at_shift_lo = u16((m_at_shift_lo << 1) | (m_at_shift_lo >> 15));
    m_at_shift_hi = u16((m_at_shift_hi << 1) | (m_at_shift_hi >> 15));
}

void PPU::increment_x() {
    if ((m_v & 0x001F) == 31) { m_v &= ~0x001Fu; m_v ^= 0x0400u; }
    else m_v += 1;
}

void PPU::increment_y() {
    if ((m_v & 0x7000) != 0x7000) m_v += 0x1000;
    else {
        m_v &= ~0x7000u;
        u8 coarse_y = u8((m_v >> 5) & 0x1F);
        if (coarse_y == 29) { coarse_y = 0; m_v ^= 0x0800u; }
        else if (coarse_y == 31) coarse_y = 0;
        else coarse_y += 1;
        m_v = u16((m_v & ~0x03E0u) | (coarse_y << 5));
    }
}

void PPU::copy_horizontal() { m_v = u16((m_v & ~0x041Fu) | (m_t & 0x041Fu)); }
void PPU::copy_vertical()   { m_v = u16((m_v & ~0x7BE0u) | (m_t & 0x7BE0u)); }

// -----------------------------------------------------------------------
// Sprite evaluation (simplified but functionally faithful)
// -----------------------------------------------------------------------
void PPU::eval_sprites_prepare() {
    // Called around dot 257; evaluates OAM for the NEXT scanline.
    m_sprites_next = SpriteRegs{};
    int line = m_scanline + 1;               // sprite row for next line
    if (line >= 240) line = 0;               // prerender: sprites for line 0
    u8 h = sprite_size_px();
    int count = 0;
    int in_range_total = 0;
    for (u8 i = 0; i < 64; ++i) {
        u8 y = m_oam[i * 4 + 0];
        s16 delta = s16(line) - s16(y);
        if (delta >= 0 && delta < h) {
            in_range_total++;
            if (count < 8) {
                m_sprites_next.y[count] = u8(delta);
                m_sprites_next.tile[count] = m_oam[i * 4 + 1];
                m_sprites_next.attr[count] = m_oam[i * 4 + 2];
                m_sprites_next.x[count] = m_oam[i * 4 + 3];
                if (i == 0) m_sprites_next.zero_in_range = true;
                count++;
            }
        }
    }
    m_sprite_overflow = in_range_total > 8;
    m_sprites_next.count = count;
    (void)m_sprite_eval_state; (void)m_sprite_eval_n; (void)m_sprite_eval_m;
    (void)m_eval_copy_zero;
}

void PPU::fetch_sprite_patterns(int slot) {
    u8 row = m_sprites_next.y[slot];
    u8 tile = m_sprites_next.tile[slot];
    u8 attr = m_sprites_next.attr[slot];
    bool flip_v = (attr & 0x80) != 0;
    u16 addr;
    if (sprite_height_16()) {
        if (flip_v) row = u8(15 - row);
        // Top tile = tile&0xFE, bottom = tile+1: row offset is (row&8)*2
        // bytes (16 bytes per tile), then the row within the tile.
        addr = u16((tile & 1) * 0x1000 + (tile & 0xFE) * 16 + (row & 8) * 2 + (row & 7));
    } else {
        if (flip_v) row = u8(7 - row);
        addr = u16(tile * 16 + row + ((m_ctrl & 0x08) ? 0x1000 : 0));
    }
    u8 lo = m_cart->chr_read(addr);
    u8 hi = m_cart->chr_read(addr + 8);
    // Sprite pixels read bits 15..8 (leftmost pixel = bit 15), so the
    // pattern byte goes into the HIGH byte of the shifter.
    u16 slo = u16(lo) << 8, shi = u16(hi) << 8;
    if (attr & 0x40) { // horizontal flip (OAM attr bit 6): reverse bits
        auto rev = [](u8 b) {
            u8 r = 0;
            for (int i = 0; i < 8; ++i) r = u8(r << 1 | ((b >> i) & 1));
            return r;
        };
        slo = u16(rev(lo)) << 8; shi = u16(rev(hi)) << 8;
    }
    m_sprites_next.shift_lo[slot] = slo;
    m_sprites_next.shift_hi[slot] = shi;
}

// -----------------------------------------------------------------------
// Pixel rendering
// -----------------------------------------------------------------------
void PPU::render_pixel() {
    int x = m_dot - 1;
    int y = m_scanline;
    if (x < 0 || x >= FRAME_W || y < 0 || y >= FRAME_H) return;
    u8& out = m_frame.pix[y * FRAME_W + x];

    if (!rendering_enabled()) {
        // "Colour wash" of the backdrop palette entry.
        out = palette_read(0);
        return;
    }

    bool bg_clipped = (m_mask & 0x02) == 0 && x < 8;
    bool sp_clipped = (m_mask & 0x04) == 0 && x < 8;

    // Background pixel from shifters.
    u8 bg_pix = 0, bg_pal = 0;
    if (!bg_clipped) {
        static bool dbg_px = getenv("NES_PX_DEBUG") != nullptr;
        if (dbg_px && y >= 24 && y < 32 && x >= 152 && x <= 158)
            fprintf(stderr, "PX y%d x%d lo=%04X hi=%04X fx=%d pix=%d\n",
                    y, x, m_bg_shift_lo, m_bg_shift_hi, m_fine_x_latched,
                    u8(((m_bg_shift_lo & (0x8000 >> m_fine_x_latched)) ? 1 : 0) |
                       ((m_bg_shift_hi & (0x8000 >> m_fine_x_latched)) ? 2 : 0)));
        u16 bit = u16(0x8000 >> (m_fine_x_latched + x % 8));
        // Standard 16-bit shifter: take bit 15 - fine_x.
        u16 mask = u16(0x8000 >> m_fine_x_latched);
        bg_pix = u8(((m_bg_shift_lo & mask) ? 1 : 0) | ((m_bg_shift_hi & mask) ? 2 : 0));
        bg_pal = u8(((m_at_shift_lo & mask) ? 1 : 0) | ((m_at_shift_hi & mask) ? 2 : 0));
        (void)bit;
    }

    // Sprite pixel from active registers.
    u8 sp_pix = 0, sp_pal = 0;
    bool sp_priority_front = false;
    bool zero_sprite_pixel = false;
    for (int i = 0; i < m_sprites.count; ++i) {
        int dx = x - m_sprites.x[i];
        if (dx < 0 || dx > 7) continue;
        u16 mask = u16(0x8000 >> dx);
        u8 p = u8(((m_sprites.shift_lo[i] & mask) ? 1 : 0) |
                  ((m_sprites.shift_hi[i] & mask) ? 2 : 0));
        if (p != 0) {
            sp_pix = p;
            sp_pal = m_sprites.attr[i] & 3;
            sp_priority_front = (m_sprites.attr[i] & 0x20) == 0;
            zero_sprite_pixel = (i == 0) && m_sprites.zero_in_range;
            break;
        }
    }

    // Sprite 0 hit: opaque sprite-0 pixel overlapping opaque bg pixel,
    // not on x==255, not in clipped columns.
    if (zero_sprite_pixel && sp_pix != 0 && bg_pix != 0 && x != 255 &&
        !sp_clipped && !bg_clipped) {
        static bool dbg_s0 = getenv("NES_PPU_DEBUG") != nullptr;
        if (!m_sprite0_hit && dbg_s0)
            fprintf(stderr, "S0H f%llu sl%d x%d\n",
                    (unsigned long long)frame_count, m_scanline, x);
        m_sprite0_hit = true;
    }

    bool sp_opaque = sp_pix != 0 && !sp_clipped;
    bool bg_opaque = bg_pix != 0 && !bg_clipped;

    // nesdev rule: sprite pixel shows when it is opaque and (it is in
    // front of the BG  [attr bit5 == 0]  or the BG pixel is transparent).
    // sp_priority_front already encodes "attr bit5 == 0".
    u8 pal_idx;
    if (sp_opaque && (sp_priority_front || !bg_opaque))
        pal_idx = u8(0x10 | sp_pal << 2 | sp_pix);
    else if (bg_opaque)
        pal_idx = u8(0x00 | bg_pal << 2 | bg_pix);
    else
        pal_idx = 0; // backdrop

    out = palette_read(pal_idx);
}

// -----------------------------------------------------------------------
// Tick: one PPU dot
// -----------------------------------------------------------------------
void PPU::tick() {
    m_dot_total++;

    // --- VBlank flag and NMI -------------------------------------------
    if (m_scanline == 241 && m_dot == 1) {
        m_vblank_flag = true;
        m_nmi_fired_this_vblank = false;
    }
    if (m_scanline == 261 && m_dot == 1) {
        m_vblank_flag = false;
        m_sprite0_hit = false;
        m_sprite_overflow = false;
    }

    // --- visible / prerender work ---------------------------------------
    bool visible_line = m_scanline < 240;
    bool prerender = m_scanline == 261;
    bool render_line = visible_line || prerender;

    if (render_line) {
        bool rend = rendering_enabled();

        // Latch fine-X once per line: $2005 writes during the line (the
        // 64-in-1 SMB1 NMI handler updates the scroll mid-frame) affect
        // only the next line, like real hardware.
        if (m_dot == 1) m_fine_x_latched = m_fine_x;

        // Background pipeline. Shifters advance at dots 2-257 and 321-337;
        // the pixel at x = dot-1 reads the POST-shift state (so pixel 0 at
        // dot 1 shows bit 7 of the first tile preloaded during the previous
        // line's dots 321-337). Reload + NT fetch at (dot-1)%8==0, AT/lo/hi
        // at phases 2/4/6, coarse-X increment at dot%8==0.
        if (rend && ((m_dot >= 2 && m_dot <= 257) || (m_dot >= 321 && m_dot <= 337))) {
            update_shifters();
            if ((m_dot & 7) == 0) increment_x();
        }

        // Pixel output at x = dot - 1, after this dot's shift.
        if (visible_line && rend && m_dot >= 1 && m_dot <= 256) {
            render_pixel();
        }

        if (rend && ((m_dot >= 2 && m_dot <= 257) || (m_dot >= 321 && m_dot <= 337))) {
            switch ((m_dot - 1) & 7) {
                case 0: reload_shifters(); fetch_nt(); break;
                case 2: fetch_at(); break;
                case 4: fetch_pattern_lo(); break;
                case 6: fetch_pattern_hi(); break;
            }
        }

        if (rend && m_dot == 256) increment_y();
        if (rend && m_dot == 257) copy_horizontal();
        if (rend && prerender && m_dot >= 280 && m_dot <= 304) copy_vertical();

        // Sprite evaluation at dot 257 (also on pre-render for line 0).
        if (rend && m_dot == 257) {
            eval_sprites_prepare();
            for (int i = 0; i < m_sprites_next.count; ++i)
                fetch_sprite_patterns(i);
        }

        // Activate the evaluated sprites on the next line.
        if (rend && m_dot == 1 && visible_line) {
            m_sprites = m_sprites_next;
        }

        // MMC scanline hook (MMC3 IRQ) at dot 260.
        if (m_dot == 260) {
            bool irq_before = m_cart->irq_line();
            m_cart->ppu_scanline_tick(rend, prerender);
            static bool dbg_io = getenv("NES_PPU_DEBUG") != nullptr;
            if (dbg_io && !irq_before && m_cart->irq_line())
                fprintf(stderr, "IRQ f%llu sl%d dot%d\n",
                        (unsigned long long)frame_count, m_scanline, m_dot);
            if (dbg_io && m_scanline == 200 && m_dot == 260)
                fprintf(stderr, "VT f%llu sl200 v=%04X t=%04X fx=%d\n",
                        (unsigned long long)frame_count, m_v, m_t, m_fine_x);
            if (dbg_io && m_scanline == 1 && m_dot == 1)
                fprintf(stderr, "VT f%llu sl1 v=%04X t=%04X fx=%d\n",
                        (unsigned long long)frame_count, m_v, m_t, m_fine_x);
            if (dbg_io && m_scanline == 230 && m_dot == 260)
                fprintf(stderr, "VT f%llu sl230 v=%04X t=%04X fx=%d\n",
                        (unsigned long long)frame_count, m_v, m_t, m_fine_x);
        }
    }

    // --- end of scanline ------------------------------------------------
    // Odd-frame dot skip: with rendering enabled, odd frames are one dot
    // shorter — the last dot of the pre-render scanline is skipped.
    int dot_limit = 340;
    if (m_scanline == 261 && odd_frame && rendering_enabled()) dot_limit = 339;
    m_dot++;
    if (m_dot > dot_limit) {
        m_dot = 0;
        end_scanline();
        m_scanline++;
        if (m_scanline > 261) {
            m_scanline = 0;
            odd_frame = !odd_frame;
            frame_count++;
        }
    }
}

void PPU::end_scanline() {
    // nothing extra needed; per-dot logic already handled transitions
}

// -----------------------------------------------------------------------
// Persistence
// -----------------------------------------------------------------------
void PPU::serialize(Serializer& s) const {
    s.write_u8(m_ctrl); s.write_u8(m_mask); s.write_u8(m_status);
    s.write_u8(m_oam_addr); s.write_u8(m_read_buffer);
    s.write_bool(m_write_toggle);
    s.write_u16(m_v); s.write_u16(m_t);
    s.write_u8(m_fine_x);
    s.write_i32(m_scanline); s.write_i32(m_dot);
    s.write_u64(m_dot_total);
    s.write_bool(m_vblank_flag); s.write_bool(m_sprite0_hit);
    s.write_bool(m_sprite_overflow); s.write_bool(m_nmi_edge_prev);
    s.write_u16(m_bg_shift_lo); s.write_u16(m_bg_shift_hi);
    s.write_u16(m_at_shift_lo); s.write_u16(m_at_shift_hi);
    s.write_u8(m_nt_byte); s.write_u8(m_at_byte);
    s.write_u8(m_pat_lo); s.write_u8(m_pat_hi);
    s.write_bytes(m_oam.data(), m_oam.size());
    s.write_bytes(m_nametables.data(), m_nametables.size());
    s.write_bytes(m_palette.data(), m_palette.size());
    s.write_u8(odd_frame ? 1 : 0);
    s.write_u64(frame_count);
    s.write_bytes(m_frame.pix.data(), m_frame.pix.size());
    s.write_bytes(m_frame.emphasis.data(), 3);
    s.write_bool(m_frame.greyscale);
}
void PPU::deserialize(Serializer& s) {
    m_ctrl = s.read_u8(); m_mask = s.read_u8(); m_status = s.read_u8();
    m_oam_addr = s.read_u8(); m_read_buffer = s.read_u8();
    m_write_toggle = s.read_bool();
    m_v = s.read_u16(); m_t = s.read_u16();
    m_fine_x = s.read_u8();
    m_scanline = s.read_i32(); m_dot = s.read_i32();
    m_dot_total = s.read_u64();
    m_vblank_flag = s.read_bool(); m_sprite0_hit = s.read_bool();
    m_sprite_overflow = s.read_bool(); m_nmi_edge_prev = s.read_bool();
    m_bg_shift_lo = s.read_u16(); m_bg_shift_hi = s.read_u16();
    m_at_shift_lo = s.read_u16(); m_at_shift_hi = s.read_u16();
    m_nt_byte = s.read_u8(); m_at_byte = s.read_u8();
    m_pat_lo = s.read_u8(); m_pat_hi = s.read_u8();
    s.read_bytes(m_oam.data(), m_oam.size());
    s.read_bytes(m_nametables.data(), m_nametables.size());
    s.read_bytes(m_palette.data(), m_palette.size());
    odd_frame = s.read_u8() != 0;
    frame_count = s.read_u64();
    s.read_bytes(m_frame.pix.data(), m_frame.pix.size());
    s.read_bytes(m_frame.emphasis.data(), 3);
    m_frame.greyscale = s.read_bool();
}

// -----------------------------------------------------------------------
// RGB conversion with greyscale + emphasis (2C02 colour generation matrix)
// -----------------------------------------------------------------------
void frame_to_rgb(const Frame& f, u8* rgb) {
    static const std::array<std::array<u8,3>, 64>& pal = master_palette();
    for (int i = 0; i < FRAME_W * FRAME_H; ++i) {
        u8 idx = f.pix[i];
        if (f.greyscale) idx &= 0x30;
        std::array<u8,3> c = pal[idx & 63];
        u8 r = c[0], g = c[1], b = c[2];
        const u8* e = f.emphasis.data();
        if (e[0] || e[1] || e[2]) {
            // Emphasis: dim the non-emphasised channels.
            if (!e[0]) r = u8(r * 0.75);
            if (!e[1]) g = u8(g * 0.75);
            if (!e[2]) b = u8(b * 0.75);
            // Slight boost of emphasised channels.
            if (e[0]) r = u8(r * 1.05 + 5);
            if (e[1]) g = u8(g * 1.05 + 5);
            if (e[2]) b = u8(b * 1.05 + 5);
        }
        rgb[i*3+0] = r;
        rgb[i*3+1] = g;
        rgb[i*3+2] = b;
    }
}

} // namespace nes
