// nes_core.cpp — NES machine implementation.
// SPDX-License-Identifier: MIT
#include "nes_core.h"
#include <cstdio>
#include <cstring>

namespace nes {

static const char STATE_MAGIC[4] = { 'N', 'E', 'S', 'S' };
static const u32 STATE_VERSION = 1;

NES::NES() {
    m_ppu = std::make_unique<PPU>();
    m_apu = std::make_unique<APU>(m_bus);
    m_cpu = std::make_unique<CPU>(m_bus);
    m_ppu->set_bus(&m_bus);
    m_bus.attach(nullptr, m_ppu.get(), m_apu.get(), &m_cheats);
    m_bus.set_nmi_callback([this]() { m_cpu->trigger_nmi(); });
}

void NES::load_rom(const std::vector<u8>& file, const std::string& name) {
    ROM rom = parse_ines(file, name);
    m_cart = make_mapper(std::move(rom));
    m_ppu->set_mapper(m_cart.get());
    m_bus.attach(m_cart.get(), m_ppu.get(), m_apu.get(), &m_cheats);
}

void NES::power_up() {
    if (!m_cart) throw EmuError("load a ROM before powering up");
    m_bus.controller1.fill(false);
    m_bus.controller2.fill(false);
    m_ppu->power_up();
    m_apu->power_up();
    m_cpu->power_up();
    // NOTE: cheats are a user setting, deliberately NOT cleared here.
    // Execute the RESET vector so the machine starts at the game's entry.
    m_cpu->reset();
    m_bus.run_dma(); // no-op, keeps ordering explicit
}

void NES::reset() {
    if (!m_cart) return;
    m_ppu->reset();
    m_apu->reset();
    m_cpu->reset();
}

void NES::run_frame() {
    if (!m_cart) throw EmuError("no ROM loaded");
    u64 start_frame = m_ppu->frame_count;
    while (m_ppu->frame_count == start_frame) {
        if (m_bus.dma_pending()) m_bus.run_dma(); // OAM DMA steals 513+ cycles
        m_cpu->step();
    }
}

// -----------------------------------------------------------------------
// Save states
// -----------------------------------------------------------------------
void NES::serialize_all(Serializer& s) {
    s.write_bytes(reinterpret_cast<const u8*>(STATE_MAGIC), 4);
    s.write_u32(STATE_VERSION);
    std::string hash = m_cart ? m_cart->rom().sha256_hex() : std::string(64, '0');
    s.write_u32(u32(hash.size()));
    s.write_bytes(reinterpret_cast<const u8*>(hash.data()), hash.size());
    m_bus.serialize(s);
    m_cpu->serialize(s);
    m_ppu->serialize(s);
    m_apu->serialize(s);
    if (m_cart) m_cart->serialize(s);
    m_cheats.serialize(s);
}

void NES::deserialize_all(Serializer& s) {
    char magic[4];
    s.read_bytes(reinterpret_cast<u8*>(magic), 4);
    if (std::memcmp(magic, STATE_MAGIC, 4) != 0)
        throw EmuError("not a save state file");
    u32 version = s.read_u32();
    if (version != STATE_VERSION)
        throw EmuError("save state version mismatch");
    u32 hash_len = s.read_u32();
    std::vector<u8> hash(hash_len);
    s.read_bytes(hash.data(), hash_len);
    if (m_cart) {
        std::string current = m_cart->rom().sha256_hex();
        if (current != std::string(reinterpret_cast<const char*>(hash.data()), hash_len))
            throw EmuError("save state was made for a different ROM");
    }
    m_bus.deserialize(s);
    m_cpu->deserialize(s);
    m_ppu->deserialize(s);
    m_apu->deserialize(s);
    if (m_cart) m_cart->deserialize(s);
    m_cheats.deserialize(s);
}

std::vector<u8> NES::save_state_bytes() {
    Serializer s;
    serialize_all(s);
    return s.take();
}

bool NES::load_state_bytes(const std::vector<u8>& data) {
    try {
        Serializer s;
        s.set(data);
        deserialize_all(s);
        return true;
    } catch (const EmuError& e) {
        std::fprintf(stderr, "load state failed: %s\n", e.what());
        return false;
    }
}

bool NES::save_state(const std::string& path, std::string& err) {
    try {
        std::vector<u8> data = save_state_bytes();
        FILE* f = std::fopen(path.c_str(), "wb");
        if (!f) { err = "cannot open " + path + " for writing"; return false; }
        size_t n = std::fwrite(data.data(), 1, data.size(), f);
        std::fclose(f);
        if (n != data.size()) { err = "short write to " + path; return false; }
        return true;
    } catch (const EmuError& e) {
        err = e.what();
        return false;
    }
}

bool NES::load_state(const std::string& path, std::string& err) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) { err = "cannot open " + path; return false; }
    std::vector<u8> data;
    u8 buf[4096];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0)
        data.insert(data.end(), buf, buf + n);
    std::fclose(f);
    return load_state_bytes(data);
}

// -----------------------------------------------------------------------
// Battery RAM
// -----------------------------------------------------------------------
void NES::load_battery_ram(const std::string& path) {
    if (!m_cart || !m_cart->has_battery()) return;
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return;
    auto& ram = const_cast<std::vector<u8>&>(m_cart->prg_ram_ref());
    size_t n = std::fread(ram.data(), 1, ram.size(), f);
    (void)n;
    std::fclose(f);
}

void NES::save_battery_ram(const std::string& path) {
    if (!m_cart || !m_cart->has_battery()) return;
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return;
    const auto& ram = m_cart->prg_ram_ref();
    std::fwrite(ram.data(), 1, ram.size(), f);
    std::fclose(f);
}

} // namespace nes
