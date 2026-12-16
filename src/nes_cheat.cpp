// nes_cheat.cpp — cheat engine implementation.
// SPDX-License-Identifier: MIT
#include "nes_cheat.h"
#include <cctype>
#include <cstring>
#include <fstream>
#include <sstream>

namespace nes {

static const char* GG_ALPHABET = "APZLGITYEOXUKSVN";

static int gg_letter_value(char c) {
    const char* p = std::strchr(GG_ALPHABET, std::toupper(u8(c)));
    return p ? int(p - GG_ALPHABET) : -1;
}

std::optional<Cheat> CheatEngine::parse(const std::string& raw) {
    std::string s;
    for (char c : raw) if (!std::isspace(u8(c)) && c != '-' && c != '+') s += char(std::toupper(u8(c)));

    if (s.size() >= 4 && (s.compare(0, 4, "RAM:") == 0 || s.compare(0, 4, "GG:") == 0)) {
        std::string body = s.substr(4);
        if (s.compare(0, 4, "RAM:") == 0) {
            // ram:ADDR=VAL[:CMP] (hex)
            auto eq = body.find('=');
            if (eq == std::string::npos) return std::nullopt;
            std::string addr_s = body.substr(0, eq);
            std::string rest = body.substr(eq + 1);
            u32 cmp_v = 0;
            bool has_cmp = false;
            auto qm = rest.find('?');
            if (qm != std::string::npos) {
                has_cmp = true;
                cmp_v = u32(std::strtoul(rest.substr(qm + 1).c_str(), nullptr, 16));
                rest = rest.substr(0, qm);
            }
            Cheat c;
            c.kind = Cheat::RAM_POKE;
            c.address = u16(std::strtoul(addr_s.c_str(), nullptr, 16));
            c.value = u8(std::strtoul(rest.c_str(), nullptr, 16));
            c.has_compare = has_cmp;
            c.compare = u8(cmp_v);
            c.code = raw;
            return c;
        }
        s = body; // GG:<code> form
    }

    if (s.size() == 6 || s.size() == 8) {
        bool all_letters = true;
        for (char c : s) if (gg_letter_value(c) < 0) { all_letters = false; break; }
        if (all_letters) {
            int n = int(s.size());
            u8 d[8];
            for (int i = 0; i < n; ++i)
                d[i] = u8((gg_letter_value(s[i]) & 8) | (gg_letter_value(s[(i + 1) % n]) & 7));
            Cheat c;
            c.kind = Cheat::GG_ROM;
            c.address = u16(0x8000 | (d[2] << 12) | (d[4] << 8) | (d[1] << 4) | d[3]);
            if (n == 6) {
                c.value = u8(d[0] << 4 | d[5]);
                c.has_compare = false;
            } else {
                c.value = u8(d[0] << 4 | d[7]);
                c.has_compare = true;
                c.compare = u8(d[6] << 4 | d[5]);
            }
            c.code = raw;
            return c;
        }
    }
    return std::nullopt;
}

std::vector<Cheat> CheatEngine::parse_file(const std::string& path) {
    std::vector<Cheat> out;
    std::ifstream f(path);
    std::string line;
    while (std::getline(f, line)) {
        // strip comments
        auto hash = line.find('#');
        if (hash != std::string::npos) line = line.substr(0, hash);
        while (!line.empty() && (std::isspace(u8(line.back())) || line.back() == ',' || line.back() == ';'))
            line.pop_back();
        while (!line.empty() && std::isspace(u8(line.front()))) line.erase(line.begin());
        if (line.empty()) continue;
        // allow "NAME=CODE" labels
        auto eq = line.find('=');
        std::string code = (eq != std::string::npos) ? line.substr(eq + 1) : line;
        if (auto c = parse(code)) out.push_back(*c);
    }
    return out;
}

void CheatEngine::toggle_next() {
    if (m_cheats.empty()) return;
    m_toggle_index = (m_toggle_index + 1) % int(m_cheats.size());
    Cheat& c = m_cheats[m_toggle_index];
    c.enabled = !c.enabled;
}

size_t CheatEngine::active_rom_cheats() const {
    size_t n = 0;
    for (const auto& c : m_cheats) if (c.enabled && c.kind == Cheat::GG_ROM) n++;
    return n;
}
size_t CheatEngine::active_ram_cheats() const {
    size_t n = 0;
    for (const auto& c : m_cheats) if (c.enabled && c.kind == Cheat::RAM_POKE) n++;
    return n;
}

u8 CheatEngine::apply_rom_read(u16 addr, u8 raw,
                               const std::function<u8(u16)>& raw_reader) const {
    for (const auto& c : m_cheats) {
        if (!c.enabled || c.kind != Cheat::GG_ROM) continue;
        if (c.address != addr) continue;
        if (c.has_compare) {
            u8 real = raw_reader(addr);
            if (real != c.compare) continue;
        }
        return c.value;
    }
    return raw;
}

u8 CheatEngine::apply_ram_read(u16 addr, u8 raw) const {
    for (const auto& c : m_cheats) {
        if (!c.enabled || c.kind != Cheat::RAM_POKE) continue;
        if (c.address != addr) continue;
        if (c.has_compare && raw != c.compare) continue;
        return c.value;
    }
    return raw;
}

void CheatEngine::serialize(Serializer& s) const {
    s.write_u32(u32(m_cheats.size()));
    for (const auto& c : m_cheats) {
        s.write_u8(u8(c.kind));
        s.write_bool(c.enabled);
        s.write_u16(c.address);
        s.write_u8(c.value);
        s.write_bool(c.has_compare);
        s.write_u8(c.compare);
        s.write_u32(u32(c.code.size()));
        s.write_bytes(reinterpret_cast<const u8*>(c.code.data()), c.code.size());
    }
    s.write_i32(m_toggle_index);
}

void CheatEngine::deserialize(Serializer& s) {
    u32 n = s.read_u32();
    m_cheats.resize(n);
    for (auto& c : m_cheats) {
        c.kind = Cheat::Kind(s.read_u8());
        c.enabled = s.read_bool();
        c.address = s.read_u16();
        c.value = s.read_u8();
        c.has_compare = s.read_bool();
        c.compare = s.read_u8();
        u32 len = s.read_u32();
        std::vector<u8> tmp(len);
        s.read_bytes(tmp.data(), len);
        c.code.assign(reinterpret_cast<const char*>(tmp.data()), len);
    }
    m_toggle_index = s.read_i32();
}

} // namespace nes
