// nes_core.h — the complete NES machine: bus + CPU + PPU + APU + mapper.
// SPDX-License-Identifier: MIT
#pragma once

#include "nes_types.h"
#include "nes_bus.h"
#include "nes_cart.h"
#include "nes_cheat.h"
#include "nes_cpu.h"
#include "nes_apu.h"
#include "nes_ppu.h"

namespace nes {

class NES {
public:
    NES();
    ~NES() = default;

    // Load an iNES image; throws EmuError on unsupported mappers.
    void load_rom(const std::vector<u8>& file, const std::string& name);
    bool rom_loaded() const { return m_cart != nullptr; }
    const ROM& rom() const { return m_cart->rom(); }

    void power_up();   // cold boot
    void reset();      // soft reset

    // Run exactly one video frame. Controller inputs are read at call time.
    void run_frame();

    Frame& frame() { return m_ppu->frame(); }

    // Input
    void set_button(int port, ControllerButton b, bool pressed) {
        m_bus.set_button(port, b, pressed);
    }

    // Audio: drain accumulated samples (48 kHz floats).
    void drain_audio(std::vector<float>& out) { m_apu->drain_samples(out); }

    // Cheats
    CheatEngine& cheats() { return m_cheats; }

    // Save states --------------------------------------------------------
    bool save_state(const std::string& path, std::string& err);
    bool load_state(const std::string& path, std::string& err);
    std::vector<u8> save_state_bytes();
    bool load_state_bytes(const std::vector<u8>& data);

    // Battery-backed PRG RAM persistence
    void load_battery_ram(const std::string& path);
    void save_battery_ram(const std::string& path);

    // Accessors for tests / frontends
    CPU&    cpu() { return *m_cpu; }
    PPU&    ppu() { return *m_ppu; }
    APU&    apu() { return *m_apu; }
    Bus&    bus() { return m_bus; }
    Mapper& cart() { return *m_cart; }

private:
    void serialize_all(Serializer& s);
    void deserialize_all(Serializer& s);

    Bus m_bus;
    std::unique_ptr<Mapper> m_cart;
    std::unique_ptr<PPU> m_ppu;
    std::unique_ptr<APU> m_apu;
    std::unique_ptr<CPU> m_cpu;
    CheatEngine m_cheats;
    bool m_battery_dirty = false;
};

} // namespace nes
