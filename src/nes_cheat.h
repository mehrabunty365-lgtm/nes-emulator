// nes_cheat.h — cheat support: Game Genie ROM patches and RAM pokes.
//
// Game Genie codes use the 16-letter alphabet APZLGITYEOXUKSVN. Decoding
// nibbles n0..n(n-1) (n0 = first letter, most significant):
//   deconvolute:  d[i] = (n[i] & 8) | (n[(i+1) % len] & 7)
//   address:      0x8000 | d[2]<<12 | d[4]<<8 | d[1]<<4 | d[3]
//   6-letter:     value = d[0]<<4 | d[5]
//   8-letter:     value = d[0]<<4 | d[7];  compare = d[6]<<4 | d[5]
// (Verified against the reference codes GOSSIP -> $D1DD/$14 and
//  ZEXPYGLA -> $94A7/$02/$03 from the TuxNES technical notes.)
// SPDX-License-Identifier: MIT
#pragma once

#include "nes_types.h"
#include <functional>
#include <optional>

namespace nes {

struct Cheat {
    enum Kind { GG_ROM, RAM_POKE } kind = GG_ROM;
    bool enabled = true;
    std::string code;       // original text
    u16 address = 0;        // GG: $8000-$FFFF; RAM: $0000-$7FFF
    u8 value = 0;
    bool has_compare = false;
    u8 compare = 0;
};

class CheatEngine {
public:
    // Parse a single code. Accepts Game Genie (6/8 letters, optional
    // separators) and RAM cheats of the form "ram:ADDR=VAL" (hex),
    // optionally with compare "ram:ADDR=VAL?CMP".
    static std::optional<Cheat> parse(const std::string& code);

    // Parse a whole file: one code per line, '#' comments, '-name labels'.
    static std::vector<Cheat> parse_file(const std::string& path);

    void add(const Cheat& c) { m_cheats.push_back(c); }
    void clear() { m_cheats.clear(); }
    bool empty() const { return active_rom_cheats() == 0 && active_ram_cheats() == 0; }
    std::vector<Cheat>& cheats() { return m_cheats; }

    // Toggle cheats by cycling (F6 in the frontend).
    void toggle_next();

    size_t active_rom_cheats() const;
    size_t active_ram_cheats() const;

    // Apply ROM (Game Genie) cheats to a CPU read of $8000-$FFFF.
    // raw_reader fetches the unmodified cartridge byte for compares.
    u8 apply_rom_read(u16 addr, u8 raw, const std::function<u8(u16)>& raw_reader) const;

    // Apply RAM cheats to a CPU read of $0000-$7FFF; returns the patched
    // value or the original.
    u8 apply_ram_read(u16 addr, u8 raw) const;

    void serialize(Serializer& s) const;
    void deserialize(Serializer& s);

private:
    std::vector<Cheat> m_cheats;
    int m_toggle_index = -1;
};

} // namespace nes
