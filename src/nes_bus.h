// nes_bus.h — memory bus: RAM, controller ports, OAM DMA, cheat hooks.
// SPDX-License-Identifier: MIT
#pragma once

#include "nes_types.h"
#include <functional>

namespace nes {

class Mapper;
class PPU;
class APU;
class CheatEngine;

class Bus {
public:
    Bus();

    // Ownership is set by the NES machine after construction.
    void attach(Mapper* cart, PPU* ppu, APU* apu, CheatEngine* cheats) {
        m_cart = cart; m_ppu = ppu; m_apu = apu; m_cheats = cheats;
    }

    // NMI edge callback (registered by the NES machine → CPU).
    void set_nmi_callback(std::function<void()> cb) { m_nmi_callback = std::move(cb); }

    // CPU-side access. Read/write timing (1 cycle) is applied by the CPU.
    u8  cpu_read(u16 addr);
    void cpu_write(u16 addr, u8 v);

    // DMC fetch: plain read, no cheat interception.
    u8  dmc_read(u16 addr);

    // Called once per CPU cycle by the CPU core; advances PPU (3 dots),
    // APU (1 cycle), detects the NMI edge.
    void tick_one_cycle();

    // Run pending OAM DMA (513-514 CPU cycles of stolen time); the NES
    // machine calls this at instruction boundaries.
    void run_dma();

    // IRQ line to the CPU (APU frame + DMC + mapper).
    bool irq_line() const;
    bool dma_pending() const { return m_dma_pending; }

    // Controllers
    Buttons controller1{}, controller2{};
    void set_button(int port, ControllerButton b, bool pressed);
    void write_controller_strobe(u8 v);

    void serialize(Serializer& s) const;
    void deserialize(Serializer& s);

private:
    Mapper* m_cart = nullptr;
    PPU*    m_ppu = nullptr;
    APU*    m_apu = nullptr;
    CheatEngine* m_cheats = nullptr;

    std::array<u8, 2048> m_ram{};

    // controller shift registers
    u8 m_strobe = 0;
    u8 m_shift1 = 0, m_shift2 = 0;

    // OAM DMA state
    bool m_dma_pending = false;
    bool m_dma_active = false;
    u8  m_dma_page = 0;
    u16 m_dma_offset = 0;   // next byte index 0..255
    u8  m_dma_value = 0;
    bool m_dma_read_phase = false; // false = next cycle is the read
    bool m_dma_align = true;       // dummy alignment cycle first

    // NMI edge
    bool m_nmi_prev = false;
    std::function<void()> m_nmi_callback;
};

} // namespace nes
