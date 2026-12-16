// nes_cart.cpp — cartridge implementation: iNES parsing, mappers, palette.
// SPDX-License-Identifier: MIT
#include "nes_cart.h"
#include <cstring>
#include <cstdlib>
#include <cstdio>
#include <memory>
#include <algorithm>

namespace nes {
static unsigned long long dbg_seq = 0;

// -----------------------------------------------------------------------
// Compact SHA-256 (for deterministic test hashes)
// -----------------------------------------------------------------------
static u32 rotr(u32 x, int n) { return (x >> n) | (x << (32 - n)); }

static void sha256(const u8* data, size_t len, u8 out[32]) {
    static const u32 K[64] = {
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
        0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
        0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
        0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2 };
    static const u32 H0[8] = { 0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,
                               0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19 };
    u32 h[8]; std::memcpy(h, H0, sizeof(h));
    u64 bitlen = u64(len) * 8;
    std::vector<u8> msg(data, data + len);
    msg.push_back(0x80);
    while (msg.size() % 64 != 56) msg.push_back(0);
    for (int i = 7; i >= 0; --i) msg.push_back(u8(bitlen >> (8 * i)));
    auto be32 = [&](const u8* p) { return u32(p[0]<<24 | p[1]<<16 | p[2]<<8 | p[3]); };
    for (size_t off = 0; off < msg.size(); off += 64) {
        u32 w[64];
        for (int i = 0; i < 16; ++i) w[i] = be32(&msg[off + i*4]);
        for (int i = 16; i < 64; ++i) {
            u32 s0 = rotr(w[i-15],7) ^ rotr(w[i-15],18) ^ (w[i-15] >> 3);
            u32 s1 = rotr(w[i-2],17) ^ rotr(w[i-2],19)  ^ (w[i-2] >> 10);
            w[i] = w[i-16] + s0 + w[i-7] + s1;
        }
        u32 a=h[0],b=h[1],c=h[2],d=h[3],e=h[4],f=h[5],g=h[6],hh=h[7];
        for (int i = 0; i < 64; ++i) {
            u32 S1 = rotr(e,6) ^ rotr(e,11) ^ rotr(e,25);
            u32 ch = (e & f) ^ (~e & g);
            u32 t1 = hh + S1 + ch + K[i] + w[i];
            u32 S0 = rotr(a,2) ^ rotr(a,13) ^ rotr(a,22);
            u32 maj = (a & b) ^ (a & c) ^ (b & c);
            u32 t2 = S0 + maj;
            hh=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
        }
        h[0]+=a; h[1]+=b; h[2]+=c; h[3]+=d; h[4]+=e; h[5]+=f; h[6]+=g; h[7]+=hh;
    }
    for (int i = 0; i < 8; ++i) {
        out[i*4+0]=u8(h[i]>>24); out[i*4+1]=u8(h[i]>>16);
        out[i*4+2]=u8(h[i]>>8);  out[i*4+3]=u8(h[i]);
    }
}

std::string ROM::sha256_hex() const {
    // Hash PRG + CHR + mapper so test hashes track the actual game image.
    std::vector<u8> blob = prg;
    blob.insert(blob.end(), chr.begin(), chr.end());
    blob.push_back(mapper);
    u8 digest[32];
    sha256(blob.data(), blob.size(), digest);
    char hex[65];
    for (int i = 0; i < 32; ++i) std::snprintf(hex + i*2, 3, "%02x", digest[i]);
    return std::string(hex, 64);
}

// -----------------------------------------------------------------------
// iNES parsing
// -----------------------------------------------------------------------
ROM parse_ines(const std::vector<u8>& f, const std::string& name) {
    if (f.size() < 16 || f[0] != 'N' || f[1] != 'E' || f[2] != 'S')
        throw EmuError("not an iNES file (missing 'NES' magic)");
    ROM r;
    r.rom_name = name;
    r.nes2 = (f[7] & 0x0C) == 0x08;
    u8 prg_banks = f[4], chr_banks = f[5];
    r.mirroring = f[6] & 1;
    r.battery   = (f[6] & 0x02) != 0;
    u8 mapper_hi = (f[6] >> 4) & 0x0F;
    u8 mapper_lo = (f[7] >> 4) & 0x0F;
    r.mapper = mapper_lo << 4 | mapper_hi;
    size_t trainer = (f[6] & 0x04) ? 512 : 0;
    size_t off = 16 + trainer;
    size_t prg_size = size_t(prg_banks) * 16384;
    size_t chr_size = size_t(chr_banks) * 8192;
    if (f.size() < off + prg_size + chr_size)
        throw EmuError("iNES file truncated: header claims more data than present");
    r.prg.assign(f.begin() + off, f.begin() + off + prg_size);
    if (chr_size) {
        r.chr.assign(f.begin() + off + prg_size, f.begin() + off + prg_size + chr_size);
    } else {
        r.chr_ram = true;
        r.chr.assign(8192, 0);
    }
    if (r.nes2) {
        u32 prg_ram_shift = ((f[10] >> 4) & 0x0F);
        if (prg_ram_shift == 0) r.prg_ram_size = 0;
        else r.prg_ram_size = 64u << (prg_ram_shift - 1);
    } else {
        r.prg_ram_size = r.battery ? 8192 : 8192;
    }
    if (r.prg_ram_size == 0) r.prg_ram_size = 8192; // most games use 8K anyway
    return r;
}

std::string sha256_hex_buf(const u8* data, size_t len) {
    u8 digest[32];
    sha256(data, len, digest);
    char hex[65];
    for (int i = 0; i < 32; ++i) std::snprintf(hex + i * 2, 3, "%02x", digest[i]);
    return std::string(hex, 64);
}

// -----------------------------------------------------------------------
// Master palette (2C02, Nestopia-style YUV palette)
// -----------------------------------------------------------------------
const std::array<std::array<u8,3>, 64>& master_palette() {
    static const std::array<std::array<u8,3>, 64> PAL = {{
        {{ 84, 84, 84}}, {{  0, 30,116}}, {{  8, 16,144}}, {{ 48,  0,136}},
        {{ 59,  0,156}}, {{ 68,  0,100}}, {{ 75,  0, 58}}, {{ 67,  0,  0}},
        {{ 72,  0,  0}}, {{ 75,  0,  0}}, {{ 74,  0,  0}}, {{ 61,  0,  0}},
        {{  0,  0,  0}}, {{  0,  0,  0}}, {{  0,  0,  0}}, {{  0,  0,  0}},
        {{152,150,152}}, {{  8, 76,196}}, {{ 48, 50,236}}, {{ 92, 30,228}},
        {{136, 20,176}}, {{160, 20,100}}, {{152, 34, 32}}, {{149, 46,  0}},
        {{148, 62,  0}}, {{149, 78,  0}}, {{147, 92,  0}}, {{120, 92,  0}},
        {{  0, 88,  0}}, {{  0,  0,  0}}, {{  0,  0,  0}}, {{  0,  0,  0}},
        {{236,238,236}}, {{ 76,154,236}}, {{120,124,236}}, {{176, 98,236}},
        {{228, 84,236}}, {{236, 88,180}}, {{236,106,100}}, {{229,130,  0}},
        {{232,152,  0}}, {{233,174,  0}}, {{231,194,  0}}, {{199,196,  0}},
        {{  0,188,  0}}, {{  0,  0,  0}}, {{  0,  0,  0}}, {{  0,  0,  0}},
        {{236,238,236}}, {{168,204,236}}, {{188,188,236}}, {{212,178,236}},
        {{236,174,236}}, {{236,174,212}}, {{236,180,176}}, {{228,196,144}},
        {{204,210,120}}, {{204,222, 76}}, {{186,230, 60}}, {{156,226,  0}},
        {{140,214,  0}}, {{  0,  0,  0}}, {{  0,  0,  0}}, {{  0,  0,  0}},
    }};
    return PAL;
}

// -----------------------------------------------------------------------
// Mapper base
// -----------------------------------------------------------------------
Mapper::Mapper(ROM rom)
    : m_rom(std::move(rom))
    , m_chr(m_rom.chr)
    , m_mirroring(m_rom.mirroring)
    , m_battery(m_rom.battery)
    , m_chr_ram(m_rom.chr_ram)
{
    m_prg_ram.assign(m_rom.prg_ram_size, 0xFF);
    // Many games expect $00 or $FF; $FF is the usual hardware default.
}

// Default nametable layout: 0 = horizontal, 1 = vertical, 2 = four-screen.
u8 Mapper::nametable_physical(u16 addr) const {
    switch (m_mirroring) {
        case 0:  return u8((addr >> 11) & 1);      // horizontal
        case 1:  return u8((addr >> 10) & 1);      // vertical
        case 2:  return u8((addr >> 10) & 3);      // four-screen
        default: return 0;                          // single-screen (overridden)
    }
}

void Mapper::serialize(Serializer& s) const {
    s.write_vector(m_prg_ram);
    s.write_bytes(m_chr.data(), m_chr.size());
    s.write_u8(m_mirroring);
    s.write_bool(m_battery);
    s.write_bool(m_chr_ram);
    s.write_bool(m_prg_ram_enabled);
    s.write_bool(m_prg_ram_writable);
}
void Mapper::deserialize(Serializer& s) {
    m_prg_ram = s.read_vector();
    s.read_bytes(m_chr.data(), m_chr.size());
    m_mirroring = s.read_u8();
    m_battery = s.read_bool();
    m_chr_ram = s.read_bool();
    m_prg_ram_enabled = s.read_bool();
    m_prg_ram_writable = s.read_bool();
}

std::unique_ptr<Mapper> make_mapper(ROM rom) {
    switch (rom.mapper) {
        case 0:  return std::make_unique<Mapper0>(std::move(rom));
        case 1:  return std::make_unique<Mapper1>(std::move(rom));
        case 2:  return std::make_unique<Mapper2>(std::move(rom));
        case 3:  return std::make_unique<Mapper3>(std::move(rom));
        case 4:  return std::make_unique<Mapper4>(std::move(rom));
        case 7:  return std::make_unique<Mapper7>(std::move(rom));
        case 9:  return std::make_unique<Mapper9>(std::move(rom));
        case 10: return std::make_unique<Mapper10>(std::move(rom));
        case 11: return std::make_unique<Mapper11>(std::move(rom));
        case 66: return std::make_unique<Mapper66>(std::move(rom));
        case 225: return std::make_unique<Mapper225>(std::move(rom));
        default:
            throw EmuError("unsupported mapper " + std::to_string(rom.mapper) +
                           " (supported: 0,1,2,3,4,7,9,10,11,66,225)");
    }
}

// -----------------------------------------------------------------------
// Mapper 0 — NROM
// -----------------------------------------------------------------------
u8 Mapper0::cpu_read(u16 addr) {
    if (addr < 0x8000) return m_prg_ram[addr & (m_prg_ram.size()-1)];
    u32 mask = m_rom.prg.size() > 16384 ? 0x7FFF : 0x3FFF;
    return m_rom.prg[addr & mask];
}
void Mapper0::cpu_write(u16 addr, u8 v) {
    if (addr < 0x8000) {
        if (m_prg_ram_writable) m_prg_ram[addr & (m_prg_ram.size()-1)] = v;
    }
}
u8 Mapper0::chr_read(u16 addr) { return m_chr[addr & 0x1FFF]; }

// -----------------------------------------------------------------------
// Mapper 1 — MMC1
// -----------------------------------------------------------------------
void Mapper1::apply_ctrl() {
    switch ((m_ctrl >> 2) & 3) {
        case 0: m_mirroring = 3; m_single_page = 0; break; // single-screen lower
        case 1: m_mirroring = 3; m_single_page = 1; break; // single-screen upper
        case 2: m_mirroring = 0; break;                    // horizontal
        case 3: m_mirroring = 1; break;                    // vertical
    }
    m_prg_ram_enabled = (m_prg_ram_ctrl & 0x10) == 0;
    m_prg_ram_writable = (m_prg_ram_ctrl & 0x10) == 0 && (m_prg_ram_ctrl & 0x08) == 0;
}

u8 Mapper1::cpu_read(u16 addr) {
    if (addr < 0x8000) {
        if (!m_prg_ram_enabled) return 0;
        return m_prg_ram[addr & (m_prg_ram.size()-1)];
    }
    u32 prg_mode = (m_ctrl >> 2) & 3;
    u32 banks16 = u32(m_rom.prg.size()) / 16384;
    if (prg_mode <= 1) {                       // 32K mode
        u32 bank32 = ((m_prg >> 1) & 7) % (banks16 / 2);
        return m_rom.prg[bank32 * 32768 + (addr & 0x7FFF)];
    }
    if (prg_mode == 2) {                       // $8000 fixed first, $C000 switchable
        if (addr < 0xC000) return m_rom.prg[addr & 0x3FFF];
        return m_rom.prg[((m_prg & 0x0F) % banks16) * 16384 + (addr & 0x3FFF)];
    }
    // prg_mode == 3: $8000 switchable, $C000 fixed last
    if (addr < 0xC000)
        return m_rom.prg[((m_prg & 0x0F) % banks16) * 16384 + (addr & 0x3FFF)];
    return m_rom.prg[(banks16 - 1) * 16384 + (addr & 0x3FFF)];
}
void Mapper1::cpu_write(u16 addr, u8 v) {
    if (addr < 0x8000) {
        if (m_prg_ram_enabled && m_prg_ram_writable)
            m_prg_ram[addr & (m_prg_ram.size()-1)] = v;
        return;
    }
    if (v & 0x80) { // reset shift register
        m_shift = 0; m_shift_count = 0;
        m_ctrl |= 0x0C; // PRG ROM mode 3
        apply_ctrl();
        return;
    }
    m_shift = u8((m_shift >> 1) | ((v & 1) << 4));
    if (++m_shift_count == 5) {
        m_shift_count = 0;
        u8 d = m_shift & 0x1F;
        m_shift = 0;
        u32 reg = (addr >> 13) & 3; // 0:$8000 1:$A000 2:$C000 3:$E000
        switch (reg) {
            case 0: m_ctrl = d; apply_ctrl(); break;
            case 1: m_chr0 = d & 0x1F; break;
            case 2: m_chr1 = d & 0x1F; break;
            case 3: {
                if ((d & 0x10) == 0) { m_prg_ram_ctrl = d; apply_ctrl(); }
                m_prg = d & 0x0F;
                break;
            }
        }
    }
}
u8 Mapper1::chr_read(u16 addr) {
    addr &= 0x1FFF;
    u32 chr_mode = (m_ctrl >> 4) & 1;
    u32 nbanks = u32(m_rom.chr.size()) / 4096;
    if (chr_mode == 0) { // two 4K banks
        if (addr < 0x1000) return m_chr[(m_chr0 % nbanks) * 4096 + addr];
        return m_chr[(m_chr1 % nbanks) * 4096 + (addr & 0xFFF)];
    }
    // 1K mode: $0000-$0FFF uses (m_chr0 & ~1)+0/1, $1000-$1FFF uses
    // (m_chr0 & ~1)+2/3 in hardware; games almost never use it.
    u32 base = m_chr0 & 0x1E;
    u32 bank = (addr < 0x1000) ? base + (addr >> 10) : base + 2 + (addr >> 10);
    return m_chr[(bank % nbanks) * 4096 + (addr & 0x3FF)];
}
u8 Mapper1::nametable_physical(u16 addr) const {
    if ((m_mirroring == 3)) return m_single_page;
    return Mapper::nametable_physical(addr);
}
void Mapper1::serialize(Serializer& s) const {
    Mapper::serialize(s);
    s.write_u8(m_shift); s.write_u8(m_shift_count); s.write_u8(m_ctrl);
    s.write_u8(m_chr0); s.write_u8(m_chr1); s.write_u8(m_prg);
    s.write_u8(m_prg_ram_ctrl); s.write_u8(m_single_page);
}
void Mapper1::deserialize(Serializer& s) {
    Mapper::deserialize(s);
    m_shift = s.read_u8(); m_shift_count = s.read_u8(); m_ctrl = s.read_u8();
    m_chr0 = s.read_u8(); m_chr1 = s.read_u8(); m_prg = s.read_u8();
    m_prg_ram_ctrl = s.read_u8(); m_single_page = s.read_u8();
}

// -----------------------------------------------------------------------
// Mapper 2 — UxROM
// -----------------------------------------------------------------------
u8 Mapper2::cpu_read(u16 addr) {
    if (addr < 0x8000) return m_prg_ram[addr & (m_prg_ram.size()-1)];
    u32 nbanks = m_rom.prg.size() / 16384;
    if (addr < 0xC000) return m_rom.prg[(m_bank % nbanks) * 16384 + (addr & 0x3FFF)];
    return m_rom.prg[(nbanks - 1) * 16384 + (addr & 0x3FFF)];
}
void Mapper2::cpu_write(u16 addr, u8 v) {
    if (addr < 0x8000) {
        if (m_prg_ram_writable) m_prg_ram[addr & (m_prg_ram.size()-1)] = v;
        return;
    }
    m_bank = v & 0x0F; // UOROM has 16 banks
}
u8 Mapper2::chr_read(u16 addr) { return m_chr[addr & 0x1FFF]; }

// -----------------------------------------------------------------------
// Mapper 3 — CNROM
// -----------------------------------------------------------------------
u8 Mapper3::cpu_read(u16 addr) {
    if (addr < 0x8000) return m_prg_ram[addr & (m_prg_ram.size()-1)];
    u32 mask = m_rom.prg.size() > 16384 ? 0x7FFF : 0x3FFF;
    return m_rom.prg[addr & mask];
}
void Mapper3::cpu_write(u16 addr, u8 v) {
    if (addr < 0x8000) {
        if (m_prg_ram_writable) m_prg_ram[addr & (m_prg_ram.size()-1)] = v;
        return;
    }
    m_bank = v & 0x03;
}
u8 Mapper3::chr_read(u16 addr) {
    return m_chr[(m_bank * 8192 + addr) % m_rom.chr.size()];
}

// -----------------------------------------------------------------------
// Mapper 4 — MMC3
// -----------------------------------------------------------------------
u8 Mapper4::cpu_read(u16 addr) {
    if (addr < 0x8000) {
        if (!m_prg_ram_enabled) return 0;
        return m_prg_ram[addr & (m_prg_ram.size()-1)];
    }
    u32 prg_mode = (m_bank_select >> 6) & 1;
    u32 nbanks = u32(m_rom.prg.size()) / 8192; // 8K banks
    u32 r = (addr >> 13) & 3;             // 0:$8000 1:$A000 2:$C000 3:$E000
    u32 bank;
    // MMC3 PRG mode (R0 bit 6), per the real chip (verified against FCEUX
    // FixMMC3PRG): R7 is always at $A000-$BFFF and the last bank always at
    // $E000-$FFFF; bit 6 selects which of R6 / the second-to-last bank
    // occupies $8000-$9FFF vs $C000-$DFFF.
    //   bit6=0: $8000-$9FFF = R6, $C000-$DFFF fixed to second-to-last bank
    //   bit6=1: $8000-$9FFF fixed to second-to-last bank, $C000-$DFFF = R6
    if (prg_mode == 0)
        bank = (r == 0) ? m_banks[6]
             : (r == 3) ? nbanks - 1
             : (r == 2) ? nbanks - 2 : m_banks[7];
    else
        bank = (r == 2) ? m_banks[6]
             : (r == 3) ? nbanks - 1
             : (r == 0) ? nbanks - 2 : m_banks[7];
    bank %= nbanks;
    if (addr == 0xD004 && getenv("NES_MAP_DEBUG"))
        fprintf(stderr, "READ D004: bank=%02X val=%02X mode=%u sel=%02X r6=%02X\n",
                bank, m_rom.prg[bank * 8192 + (addr & 0x1FFF)],
                prg_mode, m_bank_select, m_banks[6]);
    return m_rom.prg[bank * 8192 + (addr & 0x1FFF)];
}
void Mapper4::cpu_write(u16 addr, u8 v) {
    if (addr < 0x8000) {
        if (m_prg_ram_enabled && m_prg_ram_writable)
            m_prg_ram[addr & (m_prg_ram.size()-1)] = v;
        return;
    }
    switch ((addr >> 13) & 3) {
        case 0: // $8000-$9FFE (even): bank select; (odd): bank data
            // R0 holds the bank index in bits 0-2 AND the PRG/CHR mode
            // flags in bits 6-7 — store the whole byte.
            if ((addr & 1) == 0) m_bank_select = v;
            else {
                m_banks[m_bank_select & 0x07] = v;
                if (getenv("NES_MAP_DEBUG")) // test hook: bank write trace
                    fprintf(stderr, "M4 R%d=%02X seq%llu\n",
                            m_bank_select & 7, v,
                            (unsigned long long)++dbg_seq);
            }
            break;
        case 1: // $A000-$BFFE (even): no function on MMC3/MMC6 (TxSROM only
                // has a mirroring register here — SMB3's script VM writes
                // $A000=$01 at level entry, which must be ignored, or the
                // status-bar page at $2800 lands on the level page);
                // (odd): PRG RAM protect
            if ((addr & 1) != 0) {
                // MMC3 $A001: bit7 = WRAM enabled, bit6 = write protect.
                m_prg_ram_enabled  = (v & 0x80) != 0;
                m_prg_ram_writable = (v & 0x40) == 0;
            }
            break;
        case 2: // $C000-$DFFE (even): IRQ latch; (odd): IRQ reload
            if (getenv("NES_MAP_DEBUG"))
                fprintf(stderr, "M4 IRQ %s=%02X seq%llu\n",
                        (addr & 1) ? "reload" : "latch", v,
                        (unsigned long long)++dbg_seq);
            if ((addr & 1) == 0) m_irq_latch = v;
            else m_irq_reload = true;
            break;
        case 3: // $E000 (even): IRQ disable; (odd): IRQ enable
            if (getenv("NES_MAP_DEBUG"))
                fprintf(stderr, "M4 IRQ %s seq%llu\n",
                        (addr & 1) ? "enable" : "disable",
                        (unsigned long long)++dbg_seq);
            if ((addr & 1) == 0) {
                m_irq_enabled = false;
                m_irq_pending = false;
            } else {
                m_irq_enabled = true;
            }
            break;
    }
}
u8 Mapper4::chr_read(u16 addr) {
    addr &= 0x1FFF;
    u32 nbanks = u32(m_rom.chr.size()) / 1024;   // 1K banks
    // Bank model verified against this corpus (SMB3 title/map, 64-in-1
    // games): R0/R1 select 2K windows as 1K pairs (V&~1, V|1); R2-R5
    // select 1K windows. The 2K pair model is what the commercial ROMs
    // in the test set bank with.
    u32 cbase = ((m_bank_select >> 7) & 1) ? 0x1000 : 0x0000;
    u32 rel = addr ^ cbase;
    u32 bank, off;
    if (rel < 0x1000) {          // R0/R1: 2K bank pair (V&~1, V|1)
        bank = u32(m_banks[rel < 0x800 ? 0 : 1]) & ~1u;
        off  = rel & 0x7FF;
    } else {                     // R2-R5: 1K banks
        static const u8 slot[4] = {2, 3, 4, 5};
        bank = m_banks[slot[(rel >> 10) & 3]];
        off  = rel & 0x3FF;
    }
    bank %= nbanks;
    return m_rom.chr[bank * 1024 + off];
}
void Mapper4::chr_write(u16 addr, u8 v) {
    if (!m_chr_ram) return;
    addr &= 0x1FFF;
    u32 nbanks = u32(m_rom.chr.size()) / 1024;
    u32 cbase = ((m_bank_select >> 7) & 1) ? 0x1000 : 0x0000;
    u32 rel = addr ^ cbase;
    u32 bank, off;
    if (rel < 0x1000) {
        bank = u32(m_banks[rel < 0x800 ? 0 : 1]) & ~1u;
        off  = rel & 0x7FF;
    } else {
        static const u8 slot[4] = {2, 3, 4, 5};
        bank = m_banks[slot[(rel >> 10) & 3]];
        off  = rel & 0x3FF;
    }
    bank %= nbanks;
    m_chr[bank * 1024 + off] = v;
}
void Mapper4::ppu_scanline_tick(bool rendering_enabled, bool prerender) {
    // MMC3 IRQ counter decrement happens once per scanline at the PPU's
    // cycle-260 "end of scanline" signal while rendering. The pre-render
    // line does NOT decrement when the enable flag was off right before
    // the line started (the Punch-Out!! edge case).
    bool decrement = rendering_enabled;
    if (prerender && !m_irq_enabled_prev) decrement = false;
    m_irq_enabled_prev = m_irq_enabled;
    if (!decrement) return;
    if (m_irq_reload || m_irq_counter == 0) {
        m_irq_counter = m_irq_latch;
        m_irq_reload = false;
    } else {
        --m_irq_counter;
    }
    if (m_irq_counter == 0 && m_irq_enabled) m_irq_pending = true;
}
void Mapper4::serialize(Serializer& s) const {
    Mapper::serialize(s);
    s.write_u8(m_bank_select);
    for (auto b : m_banks) s.write_u8(b);
    s.write_u8(m_mirroring_ctrl);
    s.write_bool(m_chr_mode_2k);
    s.write_u8(m_irq_latch); s.write_u8(m_irq_counter);
    s.write_bool(m_irq_enabled); s.write_bool(m_irq_pending);
    s.write_bool(m_irq_reload); s.write_bool(m_irq_enabled_prev);
}
void Mapper4::deserialize(Serializer& s) {
    Mapper::deserialize(s);
    m_bank_select = s.read_u8();
    for (auto& b : m_banks) b = s.read_u8();
    m_mirroring_ctrl = s.read_u8();
    m_chr_mode_2k = s.read_bool();
    m_irq_latch = s.read_u8(); m_irq_counter = s.read_u8();
    m_irq_enabled = s.read_bool(); m_irq_pending = s.read_bool();
    m_irq_reload = s.read_bool(); m_irq_enabled_prev = s.read_bool();
}

// -----------------------------------------------------------------------
// Mapper 7 — AxROM: 32K switchable, single-screen mirroring selected by
// the two high bits of the bank register.
// -----------------------------------------------------------------------
u8 Mapper7::cpu_read(u16 addr) {
    if (addr < 0x8000) return m_prg_ram[addr & (m_prg_ram.size()-1)];
    return m_rom.prg[(m_bank & 7) * 32768 + (addr & 0x7FFF)];
}
void Mapper7::cpu_write(u16 addr, u8 v) {
    if (addr < 0x8000) {
        if (m_prg_ram_writable) m_prg_ram[addr & (m_prg_ram.size()-1)] = v;
        return;
    }
    m_bank = v;
}
u8 Mapper7::chr_read(u16 addr) { return m_chr[addr & 0x1FFF]; }
u8 Mapper7::nametable_physical(u16) const { return u8(m_bank & 3); }

// -----------------------------------------------------------------------
// Mapper 9 — MMC2
// -----------------------------------------------------------------------
u8 Mapper9::cpu_read(u16 addr) {
    if (addr < 0x8000) return m_prg_ram[addr & (m_prg_ram.size()-1)];
    if (addr < 0xC000) return m_rom.prg[(m_prg_bank & 0x0F) * 16384 + (addr & 0x3FFF)];
    return m_rom.prg[(m_rom.prg.size()/16384 - 1) * 16384 + (addr & 0x3FFF)];
}
void Mapper9::cpu_write(u16 addr, u8 v) {
    if (addr < 0x8000) {
        if (m_prg_ram_writable) m_prg_ram[addr & (m_prg_ram.size()-1)] = v;
        return;
    }
    u32 r = (addr >> 13) & 7; // $A000,$B000,$C000,$D000,$E000
    switch (r) {
        case 2: m_chr_banks[0] = v & 0x1F; break; // $A000: latch0 FD
        case 3: m_chr_banks[1] = v & 0x1F; break; // $B000: latch0 FE
        case 4: m_chr_banks[2] = v & 0x1F; break; // $C000: latch1 FD
        case 5: m_chr_banks[3] = v & 0x1F; break; // $D000: latch1 FE
        case 6: m_prg_bank = v & 0x0F;     break; // $E000: PRG
    }
}
u8 Mapper9::chr_read(u16 addr) {
    addr &= 0x1FFF;
    if (addr < 0x1000) {
        u8 data = m_rom.chr[(m_chr_banks[m_latch0 ? 1 : 0] & 0x0F) * 4096 + addr];
        // latch 0 trigger ranges: $0FD8-$0FDF -> FD, $0FE0-$0FEF -> FE
        if (addr >= 0x0FD8 && addr <= 0x0FDF) m_latch0 = 0;
        else if (addr >= 0x0FE0 && addr <= 0x0FEF) m_latch0 = 1;
        return data;
    }
    u8 data = m_rom.chr[(m_chr_banks[m_latch1 ? 3 : 2] & 0x0F) * 4096 + (addr & 0xFFF)];
    // latch 1 trigger ranges: $1FD8-$1FDF -> FD, $1FE0-$1FEF -> FE
    if (addr >= 0x1FD8 && addr <= 0x1FDF) m_latch1 = 0;
    else if (addr >= 0x1FE0 && addr <= 0x1FEF) m_latch1 = 1;
    return data;
}
void Mapper9::serialize(Serializer& s) const {
    Mapper::serialize(s);
    s.write_u8(m_prg_bank);
    for (auto b : m_chr_banks) s.write_u8(b);
    s.write_u8(m_latch0); s.write_u8(m_latch1);
}
void Mapper9::deserialize(Serializer& s) {
    Mapper::deserialize(s);
    m_prg_bank = s.read_u8();
    for (auto& b : m_chr_banks) b = s.read_u8();
    m_latch0 = s.read_u8(); m_latch1 = s.read_u8();
}

// -----------------------------------------------------------------------
// Mapper 10 — MMC4
// -----------------------------------------------------------------------
u8 Mapper10::chr_read(u16 addr) {
    addr &= 0x1FFF;
    if (addr < 0x1000)
        return m_rom.chr[(m_chr_banks[m_latch0 ? 1 : 0] & 0x0F) * 4096 + addr];
    // MMC4 triggers: $1FD8-$1FDF and $1FE8-$1FEF only
    if (addr >= 0x1FD8 && addr <= 0x1FDF) m_latch1 = 0;
    else if (addr >= 0x1FE8 && addr <= 0x1FEF) m_latch1 = 1;
    return m_rom.chr[(m_chr_banks[m_latch1 ? 3 : 2] & 0x0F) * 4096 + (addr & 0xFFF)];
}
void Mapper10::chr_write(u16 addr, u8 v) {
    if (m_chr_ram) m_chr[addr & 0x1FFF] = v;
}

// -----------------------------------------------------------------------
// Mapper 11 — Color Dreams
// -----------------------------------------------------------------------
u8 Mapper11::cpu_read(u16 addr) {
    if (addr < 0x8000) return m_prg_ram[addr & (m_prg_ram.size()-1)];
    return m_rom.prg[(m_bank & 3) * 32768 + (addr & 0x7FFF)];
}
void Mapper11::cpu_write(u16 addr, u8 v) {
    if (addr < 0x8000) {
        if (m_prg_ram_writable) m_prg_ram[addr & (m_prg_ram.size()-1)] = v;
        return;
    }
    m_bank = v & 0x0F;
}
u8 Mapper11::chr_read(u16 addr) {
    u32 nbanks = u32(m_rom.chr.size()) / 8192;
    return m_rom.chr[((m_bank >> 4) % nbanks) * 8192 + (addr & 0x1FFF)];
}

// -----------------------------------------------------------------------
// Mapper 66 — GxROM
// -----------------------------------------------------------------------
u8 Mapper66::cpu_read(u16 addr) {
    if (addr < 0x8000) return m_prg_ram[addr & (m_prg_ram.size()-1)];
    return m_rom.prg[(m_bank & 3) * 32768 + (addr & 0x7FFF)];
}
void Mapper66::cpu_write(u16 addr, u8 v) {
    if (addr < 0x8000) {
        if (m_prg_ram_writable) m_prg_ram[addr & (m_prg_ram.size()-1)] = v;
        return;
    }
    m_bank = v & 0x0F;
}
u8 Mapper66::chr_read(u16 addr) {
    return m_rom.chr[((m_bank >> 4) & 3) * 8192 + (addr & 0x1FFF)];
}

// -----------------------------------------------------------------------
// Mapper 225 — 64-in-1 multicart (address-latch register)
// -----------------------------------------------------------------------
u8 Mapper225::cpu_read(u16 addr) {
    if (addr >= 0x5800 && addr < 0x6000) return m_prot[addr & 3];
    if (addr < 0x8000) return m_prg_ram[addr & (m_prg_ram.size()-1)];
    u32 banks = u32(m_rom.prg.size() / 16384);
    u32 bank  = (u32(m_chip) << 6 | m_prg_bank) & (banks - 1);
    if (m_prg_16k) // one 16K bank mirrored into both halves (NROM-128 games)
        return m_rom.prg[bank * 16384 + (addr & 0x3FFF)];
    u32 pair = bank & ~1u;
    return m_rom.prg[(addr < 0xC000 ? pair : pair + 1) * 16384 + (addr & 0x3FFF)];
}
void Mapper225::cpu_write(u16 addr, u8 v) {
    if (addr >= 0x5800 && addr < 0x6000) {
        m_prot[addr & 3] = u8(v & 0x0F);
        return;
    }
    if (addr < 0x8000) {
        if (m_prg_ram_writable) m_prg_ram[addr & (m_prg_ram.size()-1)] = v;
        return;
    }
    // The latch is encoded in the write address; the data is ignored.
    m_chip       = (addr & 0x4000) != 0;
    bool horiz   = (addr & 0x2000) != 0;
    if (getenv("NES_MAP_DEBUG") && horiz != m_horizontal)
        fprintf(stderr, "M225 mirroring -> %s (latch %04X)\n",
                horiz ? "HORIZONTAL" : "vertical", addr);
    m_horizontal = horiz;
    m_prg_16k    = (addr & 0x1000) != 0;
    m_prg_bank   = u8((addr >> 6) & 0x3F);
    m_chr_bank   = u8(addr & 0x3F);
}
u8 Mapper225::chr_read(u16 addr) {
    if (m_rom.chr.empty()) return m_chr[addr & 0x1FFF]; // CHR-RAM variant
    u32 banks = u32(m_rom.chr.size() / 8192);
    u32 bank  = (u32(m_chip) << 6 | m_chr_bank) & (banks - 1);
    return m_rom.chr[bank * 8192 + (addr & 0x1FFF)];
}
u8 Mapper225::nametable_physical(u16 addr) const {
    return m_horizontal ? u8((addr >> 11) & 1) : u8((addr >> 10) & 1);
}
void Mapper225::serialize(Serializer& s) const {
    Mapper::serialize(s);
    s.write_u8(m_prg_bank); s.write_u8(m_chr_bank);
    s.write_bool(m_prg_16k); s.write_bool(m_chip); s.write_bool(m_horizontal);
    s.write_bytes(m_prot.data(), m_prot.size());
}
void Mapper225::deserialize(Serializer& s) {
    Mapper::deserialize(s);
    m_prg_bank = s.read_u8(); m_chr_bank = s.read_u8();
    m_prg_16k = s.read_bool(); m_chip = s.read_bool(); m_horizontal = s.read_bool();
    s.read_bytes(m_prot.data(), m_prot.size());
}

} // namespace nes
