// nes_types.h — shared types, constants and configuration for the NES emulator.
//
// SPDX-License-Identifier: MIT
#pragma once

#include <cstdint>
#include <cstddef>
#include <string>
#include <vector>
#include <array>
#include <stdexcept>

namespace nes {

using  u8  = std::uint8_t;
using  s8  = std::int8_t;
using u16  = std::uint16_t;
using s16  = std::int16_t;
using u32  = std::uint32_t;
using s32  = std::int32_t;
using u64  = std::uint64_t;

// Master clock derived rates (NTSC). The CPU runs at master/12; the PPU at
// master/4; the APU frame counter and channel timers follow the nesdev
// convention where "1 APU cycle" == 1 CPU cycle.
constexpr double CPU_HZ = 1789772.5;
constexpr int    PPU_CLOCKS_PER_CPU = 3;   // dots per CPU cycle
constexpr int    SCANLINE_DOTS      = 341; // 341 dots per scanline
constexpr int    SCANLINES_FRAME    = 262; // 0..261
constexpr int    FRAME_W            = 256;
constexpr int    FRAME_H            = 240;
constexpr int    SAMPLE_RATE        = 48000;

// Raised when the ROM cannot be parsed or uses an unsupported feature.
struct EmuError : std::runtime_error {
    explicit EmuError(const std::string& what) : std::runtime_error(what) {}
};

// -----------------------------------------------------------------------
// iNES ROM
// -----------------------------------------------------------------------
struct ROM {
    std::vector<u8> prg;    // 16K banks
    std::vector<u8> chr;    // 8K banks (empty if CHR-RAM)
    std::vector<u8> prg_ram_init; // optional power-on PRG RAM content
    u8  mapper       = 0;
    u8  mirroring    = 0;   // 0 = horizontal, 1 = vertical (from header)
    bool battery     = false;
    bool chr_ram     = false; // no CHR data in file -> writable CHR
    bool nes2        = false;
    u32  prg_ram_size = 8192; // effective PRG-RAM size in bytes
    std::string rom_name;     // for save/state file naming

    std::string sha256_hex() const;  // implemented in nes_cart.cpp
};

// Parse an iNES 1.0 (and tolerate NES 2.0) file image.
ROM parse_ines(const std::vector<u8>& file, const std::string& name);

// -----------------------------------------------------------------------
// Frame buffer: one 6-bit palette index per pixel + emphasis applied later.
// 0x3F is the "backdrop" colour, already resolved.
// -----------------------------------------------------------------------
struct Frame {
    std::array<u8, FRAME_W * FRAME_H> pix{}; // NES palette indices 0..63
    std::array<u8, 3> emphasis{};            // rgb intensifier from $2001
    bool greyscale = false;
};

// The 64-entry master palette (2C02). Values chosen from the widely used
// Nestopia YUV palette (constant saturation/value), reproduced everywhere.
const std::array<std::array<u8,3>, 64>& master_palette();

// -----------------------------------------------------------------------
// Controller state (discrete buttons)
// -----------------------------------------------------------------------
enum ControllerButton : u8 {
    BTN_A = 0, BTN_B, BTN_SELECT, BTN_START,
    BTN_UP, BTN_DOWN, BTN_LEFT, BTN_RIGHT,
    BTN_COUNT
};
using Buttons = std::array<bool, BTN_COUNT>;

// -----------------------------------------------------------------------
// Serializable: components push/load their state through a byte buffer.
// -----------------------------------------------------------------------
class Serializer {
public:
    void write_u8(u8 v)   { buf.push_back(v); }
    void write_u16(u16 v) { buf.push_back(u8(v)); buf.push_back(u8(v >> 8)); }
    void write_u32(u32 v) { buf.push_back(u8(v)); buf.push_back(u8(v>>8));
                            buf.push_back(u8(v>>16)); buf.push_back(u8(v>>24)); }
    void write_u64(u64 v) { for (int i = 0; i < 8; ++i) buf.push_back(u8(v >> (8*i))); }
    void write_i8(s8 v)   { write_u8(u8(v)); }
    void write_i16(s16 v) { write_u16(u16(v)); }
    void write_i32(s32 v) { write_u32(u32(v)); }
    void write_bool(bool b){ write_u8(b ? 1 : 0); }
    void write_f64(double v) { u64 bits; __builtin_memcpy(&bits, &v, 8); write_u64(bits); }
    void write_bytes(const u8* p, size_t n) { buf.insert(buf.end(), p, p + n); }
    void write_vector(const std::vector<u8>& v) { write_u32(u32(v.size()));
                                                  write_bytes(v.data(), v.size()); }

    void read_bytes(u8* p, size_t n) {
        if (pos + n > buf.size()) throw EmuError("save state truncated");
        for (size_t i = 0; i < n; ++i) p[i] = buf[pos++];
    }
    u8   read_u8()  { u8 v; read_bytes(&v, 1); return v; }
    u16  read_u16() { u8 b[2]; read_bytes(b, 2); return u16(b[0] | b[1]<<8); }
    u32  read_u32() { u8 b[4]; read_bytes(b, 4); return u32(b[0] | b[1]<<8 | b[2]<<16 | u32(b[3])<<24); }
    u64  read_u64() {
        u8 b[8]; read_bytes(b, 8);
        u64 v = 0;
        for (int i = 0; i < 8; ++i) v |= u64(b[i]) << (8*i);
        return v;
    }
    bool read_bool() { return read_u8() != 0; }
    s8   read_i8()  { return s8(read_u8()); }
    s16  read_i16() { return s16(read_u16()); }
    s32  read_i32() { return s32(read_u32()); }
    double read_f64() { u64 bits = read_u64(); double v; __builtin_memcpy(&v, &bits, 8); return v; }
    std::vector<u8> read_vector() { u32 n = read_u32();
        std::vector<u8> v(n); read_bytes(v.data(), n); return v; }
    template <size_t N>
    void read_array(std::array<u8, N>& a) { read_bytes(a.data(), N); }

    size_t position() const { return pos; }
    void   rewind(size_t p) { pos = p; }
    std::vector<u8> take() { std::vector<u8> out; out.swap(buf); pos = 0; return out; }
    void   set(std::vector<u8> b) { buf = std::move(b); pos = 0; }

private:
    std::vector<u8> buf;
    size_t pos = 0;
};

} // namespace nes
