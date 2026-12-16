// nes_bus.cpp — bus implementation.
// SPDX-License-Identifier: MIT
#include "nes_bus.h"
#include <cstdlib>
#include "nes_cart.h"
#include "nes_ppu.h"
#include "nes_apu.h"
#include "nes_cheat.h"

namespace nes {

Bus::Bus() {
    m_ram.fill(0);
}

u8 Bus::cpu_read(u16 addr) {
    addr &= 0xFFFF;
    if (addr < 0x2000) {
        u8 v = m_ram[addr & 0x7FF];
        if (m_cheats && !m_cheats->empty())
            return m_cheats->apply_ram_read(addr, v);
        return v;
    }
    if (addr < 0x4000) return m_ppu->cpu_read(addr & 7);
    if (addr == 0x4015) return m_apu->cpu_read(addr);
    if (addr == 0x4016) { // controller 1
        static bool dbg_pad = getenv("NES_PAD_DEBUG") != nullptr;
        if (dbg_pad) {
            static long n = 0;
            if (++n % 480 == 1) fprintf(stderr, "PAD r shift=%02X strobe=%d\n", m_shift1, m_strobe);
        }
        u8 v = 0x40 | (m_shift1 & 1);
        if (!m_strobe) m_shift1 = u8((m_shift1 >> 1) | 0x80); // shift in 1s: 9th+ reads return 1 like real pads
        return v;
    }
    if (addr == 0x4017) { // controller 2
        u8 v = 0x40 | (m_shift2 & 1);
        if (!m_strobe) m_shift2 = u8((m_shift2 >> 1) | 0x80);
        return v;
    }
    if (addr < 0x4020) {
        if (getenv("NES_IO_DEBUG"))
            fprintf(stderr, "IO r $%04X\n", addr);
        return 0;
    }
    if (addr >= 0x6000 && addr < 0x8000) return m_cart->cpu_read(addr);
    if (addr >= 0x8000) {
        if (addr == 0xD004 && getenv("NES_MAP_DEBUG"))
            fprintf(stderr, "BUS D004 read\n");
        u8 raw = m_cart->cpu_read(addr);
        if (m_cheats && !m_cheats->empty())
            return m_cheats->apply_rom_read(addr, raw,
                [this](u16 a) { return m_cart->cpu_read_raw(a); });
        return raw;
    }
    return 0;
}

void Bus::cpu_write(u16 addr, u8 v) {
    addr &= 0xFFFF;

    if (addr < 0x2000) {
        if (addr == 0x0100 && getenv("NES_S0100_DEBUG")) {
            static FILE* f = nullptr;
            static unsigned long n = 0;
            if (!f) f = fopen("s0100.log", "w");
            if (f) fprintf(f, "W #%lu val=%02X\n", ++n, v);
        }
        m_ram[addr & 0x7FF] = v; return;
    }
    if (addr < 0x4000) {
        u8 r = addr & 7;
        m_ppu->cpu_write(r, v);
        return;
    }
    if (addr == 0x4014) { // OAM DMA: starts at the next instruction boundary
        if (!m_dma_active) { m_dma_pending = true; m_dma_page = v; }
        return;
    }
    if (addr == 0x4016) { write_controller_strobe(v); return; }
    if (addr < 0x4018) { m_apu->cpu_write(addr, v); return; }
    if (addr >= 0x6000) { m_cart->cpu_write(addr, v); return; }
}

u8 Bus::dmc_read(u16 addr) {
    addr &= 0xFFFF;
    if (addr < 0x2000) return m_ram[addr & 0x7FF];
    if (addr >= 0x8000) return m_cart->cpu_read(addr);
    return 0;
}

void Bus::set_button(int port, ControllerButton b, bool pressed) {
    if (port == 0) controller1[b] = pressed;
    else controller2[b] = pressed;
}

void Bus::write_controller_strobe(u8 v) {
    m_strobe = v & 1;
    if (m_strobe) {
        auto load = [](const Buttons& b) {
            u8 r = 0;
            for (int i = 0; i < 8; ++i) r |= u8((b[i] ? 1 : 0) << i);
            return r;
        };
        static bool dbg_pad = getenv("NES_PAD_DEBUG") != nullptr;
        if (dbg_pad) {
            static long n = 0;
            if (++n <= 300 || n % 60 == 0)
                fprintf(stderr, "STROBE shift=%02X\n", load(controller1));
        }
        // While strobed, the shift registers continuously reload.
        m_shift1 = load(controller1);
        m_shift2 = load(controller2);
    }
}

void Bus::tick_one_cycle() {
    // PPU advances 3 dots per CPU cycle, one dot at a time.
    m_ppu->tick();
    m_ppu->tick();
    m_ppu->tick();
    m_apu->tick();

    // NMI edge detection.
    bool nmi = m_ppu->nmi_output();
    static bool dbg_nmi = getenv("NES_NMIEDGE_DEBUG") != nullptr;
    if (dbg_nmi && nmi && !m_nmi_prev)
        fprintf(stderr, "NMIEDGE sl%d dot%d\n", m_ppu->debug_scanline(), m_ppu->debug_dot());
    if (nmi && !m_nmi_prev && m_nmi_callback) {
        m_nmi_callback();
        m_ppu->note_nmi_fired();
    }
    m_nmi_prev = nmi;
}

void Bus::run_dma() {
    if (!m_dma_pending || m_dma_active) return;
    m_dma_pending = false;
    m_dma_active = true;
    m_dma_offset = 0;
    m_dma_align = true;
    m_dma_read_phase = false;

    // 513-514 stolen cycles: 1 dummy (+1 if on an odd cycle), then
    // 256 read/write pairs.
    while (m_dma_active) {
        tick_one_cycle(); // stolen CPU cycle
        if (m_dma_align) {
            m_dma_align = false;
            continue;
        }
        if (!m_dma_read_phase) {
            m_dma_value = cpu_read(u16((m_dma_page << 8) | m_dma_offset));
            m_dma_read_phase = true;
        } else {
            m_ppu->oam()[m_dma_offset] = m_dma_value;
            m_dma_offset++;
            m_dma_read_phase = false;
            if (m_dma_offset == 256) m_dma_active = false;
        }
    }
}

bool Bus::irq_line() const {
    return m_apu->irq_line() || m_cart->irq_line();
}

void Bus::serialize(Serializer& s) const {
    s.write_bytes(m_ram.data(), m_ram.size());
    s.write_u8(m_strobe); s.write_u8(m_shift1); s.write_u8(m_shift2);
    s.write_bool(m_dma_pending); s.write_bool(m_dma_active);
    s.write_u8(m_dma_page); s.write_u16(m_dma_offset);
    s.write_u8(m_dma_value); s.write_bool(m_dma_read_phase);
    s.write_bool(m_dma_align); s.write_bool(m_nmi_prev);
}

void Bus::deserialize(Serializer& s) {
    s.read_bytes(m_ram.data(), m_ram.size());
    m_strobe = s.read_u8(); m_shift1 = s.read_u8(); m_shift2 = s.read_u8();
    m_dma_pending = s.read_bool(); m_dma_active = s.read_bool();
    m_dma_page = s.read_u8(); m_dma_offset = s.read_u16();
    m_dma_value = s.read_u8(); m_dma_read_phase = s.read_bool();
    m_dma_align = s.read_bool(); m_nmi_prev = s.read_bool();
}

} // namespace nes
