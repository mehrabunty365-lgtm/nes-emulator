// nes_cpu.cpp — 6502 core implementation.
// SPDX-License-Identifier: MIT
#include "nes_cpu.h"
#include "nes_bus.h"
#include <cstdio>
#include <cstdlib>

namespace nes {

// Cached once at startup: per-op getenv in the hot path would be costly.
static const bool op_dbg_enabled = getenv("NES_OP_DEBUG") != nullptr;

// -----------------------------------------------------------------------
// Cycle primitives
// -----------------------------------------------------------------------
void CPU::tick() {
    // The bus advances the whole machine by one CPU cycle.
    m_bus.tick_one_cycle();
    total_cycles++;
}

u8 CPU::read(u16 addr) {
    tick();
    return m_bus.cpu_read(addr);
}

void CPU::write(u16 addr, u8 v) {
    tick();
    m_bus.cpu_write(addr, v);
}

void CPU::idle_read(u16 addr) {
    tick();
    (void)m_bus.cpu_read(addr); // dummy read, result discarded
}

void CPU::idle_write_dummy(u16 addr, u8 old) {
    // 6502 RMW performs an extra write cycle with the OLD value before
    // the final write. Mappers see two writes; that is faithful.
    tick();
    m_bus.cpu_write(addr, old);
}

void CPU::idle() {
    tick();
}

// -----------------------------------------------------------------------
// Power-up / reset
// -----------------------------------------------------------------------
void CPU::power_up() {
    A = X = Y = 0;
    S = 0xFD;
    P = 0x24;      // I set, B clear (some hardware revisions give 0x00)
    PC = 0;
    halted = false;
    nmi_pending = false;
    total_cycles = 0;
}

void CPU::reset() {
    S -= 3;                      // hardware S behaviour on RESET
    P &= ~fB;
    P |= fI;
    do_interrupt(0xFFFC, false);
}

// -----------------------------------------------------------------------
// Addressing
// -----------------------------------------------------------------------
u16 CPU::addr_zp() {
    return fetch();
}
u16 CPU::addr_zpx() {
    u8 z = fetch();
    idle_read(z);               // dummy read of base address
    return u8(z + X);
}
u16 CPU::addr_zpy() {
    u8 z = fetch();
    idle_read(z);
    return u8(z + Y);
}
u16 CPU::addr_abs() {
    u8 lo = fetch();
    u8 hi = fetch();
    return u16(lo | hi << 8);
}
u16 CPU::addr_absx(bool always_fixup, bool& page_crossed) {
    u8 lo = fetch();
    u8 hi = fetch();
    u16 base = u16(lo | hi << 8);
    u32 sum = base + X;
    page_crossed = (sum & 0xFF00) != (base & 0xFF00);
    if (always_fixup || page_crossed)
        idle_read(u16((base & 0xFF00) | (sum & 0xFF))); // fixup dummy read
    return u16(sum & 0xFFFF);
}
u16 CPU::addr_absy(bool always_fixup, bool& page_crossed) {
    u8 lo = fetch();
    u8 hi = fetch();
    u16 base = u16(lo | hi << 8);
    u32 sum = base + Y;
    page_crossed = (sum & 0xFF00) != (base & 0xFF00);
    if (always_fixup || page_crossed)
        idle_read(u16((base & 0xFF00) | (sum & 0xFF)));
    return u16(sum & 0xFFFF);
}
u16 CPU::addr_ind() {
    u8 lo = fetch();
    u8 hi = fetch();
    u16 ptr = u16(lo | hi << 8);
    // 6502 page-wrap bug: high byte comes from the same page.
    u8 lo2 = read(ptr);
    u8 hi2 = read(u16((ptr & 0xFF00) | ((ptr + 1) & 0xFF)));
    return u16(lo2 | hi2 << 8);
}
u16 CPU::addr_izx() {
    u8 z = fetch();
    idle_read(z);                       // dummy read before adding X
    u8 p = u8(z + X);
    u8 lo = read(p);
    u8 hi = read(u8(p + 1));
    return u16(lo | hi << 8);
}
u16 CPU::addr_izy(bool always_fixup, bool& page_crossed) {
    (void)always_fixup;
    u8 z = fetch();
    u8 lo = read(z);
    u8 hi = read(u8(z + 1));
    u16 base = u16(lo | hi << 8);
    u32 sum = base + Y;
    page_crossed = (sum & 0xFF00) != (base & 0xFF00);
    idle_read(u16((base & 0xFF00) | (sum & 0xFF)));
    return u16(sum & 0xFFFF);
}

// -----------------------------------------------------------------------
// Operations
// -----------------------------------------------------------------------
void CPU::adc(u8 v) {
    u32 sum = u32(A) + v + (get_flag(fC) ? 1 : 0);
    bool carry = sum > 0xFF;
    bool overflow = (~(A ^ v) & (A ^ sum) & 0x80) != 0;
    A = u8(sum);
    set_flag(fC, carry);
    set_flag(fV, overflow);
    set_flag(fN, A & 0x80);
    set_flag(fZ, A == 0);
}

u8 CPU::asl(u8 v) {
    set_flag(fC, v & 0x80);
    v <<= 1;
    set_flag(fN, v & 0x80);
    set_flag(fZ, v == 0);
    return v;
}
u8 CPU::lsr(u8 v) {
    set_flag(fC, v & 1);
    v >>= 1;
    set_flag(fN, 0);
    set_flag(fZ, v == 0);
    return v;
}
u8 CPU::rol(u8 v) {
    u8 c = get_flag(fC) ? 1 : 0;
    set_flag(fC, v & 0x80);
    v = u8(v << 1 | c);
    set_flag(fN, v & 0x80);
    set_flag(fZ, v == 0);
    return v;
}
u8 CPU::ror(u8 v) {
    u8 c = get_flag(fC) ? 0x80 : 0;
    set_flag(fC, v & 1);
    v = u8(v >> 1 | c);
    set_flag(fN, v & 0x80);
    set_flag(fZ, v == 0);
    return v;
}
void CPU::cmp(u8 r, u8 v) {
    u8 d = u8(r - v);
    set_flag(fC, r >= v);
    set_flag(fN, d & 0x80);
    set_flag(fZ, d == 0);
}
void CPU::bit(u8 v) {
    set_flag(fZ, (A & v) == 0);
    set_flag(fN, v & 0x80);
    set_flag(fV, v & 0x40);
}
void CPU::branch(bool cond) {
    s8 off = s8(fetch());
    if (!cond) return;                       // 2 cycles
    u16 new_pc = u16(PC + off);
    idle();                                  // taken: dummy fetch
    if ((new_pc & 0xFF00) != (PC & 0xFF00)) {
        idle_read(PC);                       // page cross: another dummy
        // Real hardware re-reads the instruction; timing matches.
    }
    PC = new_pc;
}

void CPU::do_interrupt(u16 vector, bool is_brk) {
    if (!is_brk) {
        idle();
        idle();
        P &= ~fB;                            // interrupts push P with B clear
    } else {
        idle();                              // BRK: dummy fetch of PC+1
    }
    push(u8(PC >> 8));
    push(u8(PC & 0xFF));
    push(u8(P | fU | (is_brk ? fB : 0)));
    set_flag(fI, true);
    PC = read(vector);
    PC |= u16(read(u16(vector + 1)) << 8);
}

// -----------------------------------------------------------------------
// Power-up vector fetch helper for reset()
// (do_interrupt already reads the vector; reset uses it directly)
// -----------------------------------------------------------------------

// -----------------------------------------------------------------------
// Main decode
// -----------------------------------------------------------------------
u16 g_dbg_cpu_pc = 0;   // debug: PC of the instruction being executed
u32 CPU::step() {
    g_dbg_cpu_pc = PC;
    u64 cycles_at_start = total_cycles;
    if (halted) {
        idle();
        return u32(total_cycles - cycles_at_start);
    }

    // Interrupt polling at the instruction boundary. One-cycle sampling
    // skew vs. hardware (hardware polls one cycle earlier) is acceptable
    // for typical software; exact polling is documented in the README.
    if (nmi_pending) {
        nmi_pending = false;
        do_interrupt(0xFFFA, false);
        return 7;
    }
    if (m_bus.irq_line() && !get_flag(fI)) {
        if (getenv("NES_IRQ_DEBUG"))
            fprintf(stderr, "IRQ taken: cyc=%llu PC=%04X A=%02X P=%02X\n",
                    (unsigned long long)total_cycles, PC, A, P);
        do_interrupt(0xFFFE, false);
        return 7;
    }

    u8 op = fetch();

    // NES_OP_DEBUG: when the PC first reaches $A0A9, log the next 30000
    // ops (PC, opcode, A/X/Y/S) to a file — loop analysis for the
    // stuck-transition hunt.
    if (op_dbg_enabled) {
        static long op_dbg_left = -1;
        static FILE* op_dbg_f = nullptr;
        if (op_dbg_left < 0) op_dbg_left = 0;
        if (op_dbg_left == 0 && PC >= 0x9F40 && PC <= 0x9F45) op_dbg_left = 60000;
        if (op_dbg_left > 0) {
            if (!op_dbg_f) op_dbg_f = fopen("optrace.log", "w");
            if (op_dbg_f && --op_dbg_left >= 0) {
                u8 b1 = m_bus.cpu_read(PC);
                u8 b2 = m_bus.cpu_read(u16(PC + 1));
                fprintf(op_dbg_f, "%04X %02X %02X %02X A=%02X X=%02X Y=%02X S=%02X\n",
                        PC, op, b1, b2, A, X, Y, S);
            }
        }
    }

    bool cross = false;
    u16 addr;
    u8 v;

    switch (op) {
        // ---- LDA ------------------------------------------------------
        case 0xA9: A = fetch_imm(); set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0xA5: A = read(addr_zp());  set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0xB5: A = read(addr_zpx()); set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0xAD: A = read(addr_abs()); set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0xBD: A = read(addr_absx(false, cross)); set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0xB9: A = read(addr_absy(false, cross)); set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0xA1: A = read(addr_izx()); set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0xB1: A = read(addr_izy(false, cross)); set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;

        // ---- LDX ------------------------------------------------------
        case 0xA2: X = fetch_imm(); set_flag(fN, X & 0x80); set_flag(fZ, X == 0); break;
        case 0xA6: X = read(addr_zp());  set_flag(fN, X & 0x80); set_flag(fZ, X == 0); break;
        case 0xB6: X = read(addr_zpy()); set_flag(fN, X & 0x80); set_flag(fZ, X == 0); break;
        case 0xAE: X = read(addr_abs()); set_flag(fN, X & 0x80); set_flag(fZ, X == 0); break;
        case 0xBE: X = read(addr_absy(false, cross)); set_flag(fN, X & 0x80); set_flag(fZ, X == 0); break;

        // ---- LDY ------------------------------------------------------
        case 0xA0: Y = fetch_imm(); set_flag(fN, Y & 0x80); set_flag(fZ, Y == 0); break;
        case 0xA4: Y = read(addr_zp());  set_flag(fN, Y & 0x80); set_flag(fZ, Y == 0); break;
        case 0xB4: Y = read(addr_zpx()); set_flag(fN, Y & 0x80); set_flag(fZ, Y == 0); break;
        case 0xAC: Y = read(addr_abs()); set_flag(fN, Y & 0x80); set_flag(fZ, Y == 0); break;
        case 0xBC: Y = read(addr_absx(false, cross)); set_flag(fN, Y & 0x80); set_flag(fZ, Y == 0); break;

        // ---- STA ------------------------------------------------------
        case 0x85: write(addr_zp(),  A); break;
        case 0x95: write(addr_zpx(), A); break;
        case 0x8D: write(addr_abs(), A); break;
        case 0x9D: write(addr_absx(true, cross),  A); break;
        case 0x99: write(addr_absy(true, cross),  A); break;
        case 0x81: write(addr_izx(), A); break;
        case 0x91: write(addr_izy(true, cross),  A); break;

        // ---- STX ------------------------------------------------------
        case 0x86: write(addr_zp(),  X); break;
        case 0x96: write(addr_zpy(), X); break;
        case 0x8E: write(addr_abs(), X); break;

        // ---- STY ------------------------------------------------------
        case 0x84: write(addr_zp(),  Y); break;
        case 0x94: write(addr_zpx(), Y); break;
        case 0x8C: write(addr_abs(), Y); break;

        // ---- transfers ------------------------------------------------
        case 0xAA: idle(); X = A; set_flag(fN, X & 0x80); set_flag(fZ, X == 0); break;  // TAX
        case 0xA8: idle(); Y = A; set_flag(fN, Y & 0x80); set_flag(fZ, Y == 0); break;  // TAY
        case 0x8A: idle(); A = X; set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;  // TXA
        case 0x98: idle(); A = Y; set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;  // TYA
        case 0xBA: idle(); X = S; set_flag(fN, X & 0x80); set_flag(fZ, X == 0); break;  // TSX
        case 0x9A: idle(); S = X; break;                                                // TXS

        // ---- stack ----------------------------------------------------
        case 0x48: idle(); push(A); break;                                       // PHA
        case 0x08: idle(); push(u8(P | fB | fU)); break;                         // PHP
        case 0x68: idle(); idle(); A = pop(); set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break; // PLA
        case 0x28: idle(); idle(); P = u8((pop() & ~fB) | fU); break;            // PLP

        // ---- logic ----------------------------------------------------
        case 0x29: A &= fetch_imm(); set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break; // AND#
        case 0x25: A &= read(addr_zp());  set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0x35: A &= read(addr_zpx()); set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0x2D: A &= read(addr_abs()); set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0x3D: A &= read(addr_absx(false, cross)); set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0x39: A &= read(addr_absy(false, cross)); set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0x21: A &= read(addr_izx()); set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0x31: A &= read(addr_izy(false, cross)); set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;

        case 0x09: A |= fetch_imm(); set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break; // ORA#
        case 0x05: A |= read(addr_zp());  set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0x15: A |= read(addr_zpx()); set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0x0D: A |= read(addr_abs()); set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0x1D: A |= read(addr_absx(false, cross)); set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0x19: A |= read(addr_absy(false, cross)); set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0x01: A |= read(addr_izx()); set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0x11: A |= read(addr_izy(false, cross)); set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;

        case 0x49: A ^= fetch_imm(); set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break; // EOR#
        case 0x45: A ^= read(addr_zp());  set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0x55: A ^= read(addr_zpx()); set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0x4D: A ^= read(addr_abs()); set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0x5D: A ^= read(addr_absx(false, cross)); set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0x59: A ^= read(addr_absy(false, cross)); set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0x41: A ^= read(addr_izx()); set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0x51: A ^= read(addr_izy(false, cross)); set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;

        case 0x24: bit(read(addr_zp()));  break; // BIT zp
        case 0x2C: bit(read(addr_abs())); break; // BIT abs

        // ---- ADC / SBC ------------------------------------------------
        case 0x69: adc(fetch_imm()); break;
        case 0x65: adc(read(addr_zp()));  break;
        case 0x75: adc(read(addr_zpx())); break;
        case 0x6D: adc(read(addr_abs())); break;
        case 0x7D: adc(read(addr_absx(false, cross))); break;
        case 0x79: adc(read(addr_absy(false, cross))); break;
        case 0x61: adc(read(addr_izx())); break;
        case 0x71: adc(read(addr_izy(false, cross))); break;
        case 0xE9: case 0xEB: sbc(fetch_imm()); break;
        case 0xE5: sbc(read(addr_zp()));  break;
        case 0xF5: sbc(read(addr_zpx())); break;
        case 0xED: sbc(read(addr_abs())); break;
        case 0xFD: sbc(read(addr_absx(false, cross))); break;
        case 0xF9: sbc(read(addr_absy(false, cross))); break;
        case 0xE1: sbc(read(addr_izx())); break;
        case 0xF1: sbc(read(addr_izy(false, cross))); break;

        // ---- compares -------------------------------------------------
        case 0xC9: cmp(A, fetch_imm()); break;
        case 0xC5: cmp(A, read(addr_zp()));  break;
        case 0xD5: cmp(A, read(addr_zpx())); break;
        case 0xCD: cmp(A, read(addr_abs())); break;
        case 0xDD: cmp(A, read(addr_absx(false, cross))); break;
        case 0xD9: cmp(A, read(addr_absy(false, cross))); break;
        case 0xC1: cmp(A, read(addr_izx())); break;
        case 0xD1: cmp(A, read(addr_izy(false, cross))); break;
        case 0xE0: cmp(X, fetch_imm()); break;
        case 0xE4: cmp(X, read(addr_zp()));  break;
        case 0xEC: cmp(X, read(addr_abs())); break;
        case 0xC0: cmp(Y, fetch_imm()); break;
        case 0xC4: cmp(Y, read(addr_zp()));  break;
        case 0xCC: cmp(Y, read(addr_abs())); break;

        // ---- inc/dec register ----------------------------------------
        case 0xE8: idle(); X = u8(X + 1); set_flag(fN, X & 0x80); set_flag(fZ, X == 0); break; // INX
        case 0xC8: idle(); Y = u8(Y + 1); set_flag(fN, Y & 0x80); set_flag(fZ, Y == 0); break; // INY
        case 0xCA: idle(); X = u8(X - 1); set_flag(fN, X & 0x80); set_flag(fZ, X == 0); break; // DEX
        case 0x88: idle(); Y = u8(Y - 1); set_flag(fN, Y & 0x80); set_flag(fZ, Y == 0); break; // DEY

        // ---- inc/dec memory (RMW: read, dummy write, write) -----------
        case 0xE6: addr = addr_zp();  v = read(addr); idle_write_dummy(addr, v); write(addr, u8(v + 1)); set_flag(fN, u8(v + 1) & 0x80); set_flag(fZ, u8(v + 1) == 0); break; // INC zp
        case 0xF6: addr = addr_zpx(); v = read(addr); idle_write_dummy(addr, v); write(addr, u8(v + 1)); set_flag(fN, u8(v + 1) & 0x80); set_flag(fZ, u8(v + 1) == 0); break;
        case 0xEE: addr = addr_abs(); v = read(addr); idle_write_dummy(addr, v); write(addr, u8(v + 1)); set_flag(fN, u8(v + 1) & 0x80); set_flag(fZ, u8(v + 1) == 0); break;
        case 0xFE: addr = addr_absx(true, cross); v = read(addr); idle_write_dummy(addr, v); write(addr, u8(v + 1)); set_flag(fN, u8(v + 1) & 0x80); set_flag(fZ, u8(v + 1) == 0); break;
        case 0xC6: addr = addr_zp();  v = read(addr); idle_write_dummy(addr, v); write(addr, u8(v - 1)); set_flag(fN, u8(v - 1) & 0x80); set_flag(fZ, u8(v - 1) == 0); break; // DEC
        case 0xD6: addr = addr_zpx(); v = read(addr); idle_write_dummy(addr, v); write(addr, u8(v - 1)); set_flag(fN, u8(v - 1) & 0x80); set_flag(fZ, u8(v - 1) == 0); break;
        case 0xCE: addr = addr_abs(); v = read(addr); idle_write_dummy(addr, v); write(addr, u8(v - 1)); set_flag(fN, u8(v - 1) & 0x80); set_flag(fZ, u8(v - 1) == 0); break;
        case 0xDE: addr = addr_absx(true, cross); v = read(addr); idle_write_dummy(addr, v); write(addr, u8(v - 1)); set_flag(fN, u8(v - 1) & 0x80); set_flag(fZ, u8(v - 1) == 0); break;

        // ---- shifts on accumulator ------------------------------------
        case 0x0A: idle(); A = asl(A); break;
        case 0x4A: idle(); A = lsr(A); break;
        case 0x2A: idle(); A = rol(A); break;
        case 0x6A: idle(); A = ror(A); break;

        // ---- shifts on memory (RMW) -----------------------------------
        case 0x06: addr = addr_zp();  v = read(addr); idle_write_dummy(addr, v); write(addr, asl(v)); break;
        case 0x16: addr = addr_zpx(); v = read(addr); idle_write_dummy(addr, v); write(addr, asl(v)); break;
        case 0x0E: addr = addr_abs(); v = read(addr); idle_write_dummy(addr, v); write(addr, asl(v)); break;
        case 0x1E: addr = addr_absx(true, cross); v = read(addr); idle_write_dummy(addr, v); write(addr, asl(v)); break;
        case 0x46: addr = addr_zp();  v = read(addr); idle_write_dummy(addr, v); write(addr, lsr(v)); break;
        case 0x56: addr = addr_zpx(); v = read(addr); idle_write_dummy(addr, v); write(addr, lsr(v)); break;
        case 0x4E: addr = addr_abs(); v = read(addr); idle_write_dummy(addr, v); write(addr, lsr(v)); break;
        case 0x5E: addr = addr_absx(true, cross); v = read(addr); idle_write_dummy(addr, v); write(addr, lsr(v)); break;
        case 0x26: addr = addr_zp();  v = read(addr); idle_write_dummy(addr, v); write(addr, rol(v)); break;
        case 0x36: addr = addr_zpx(); v = read(addr); idle_write_dummy(addr, v); write(addr, rol(v)); break;
        case 0x2E: addr = addr_abs(); v = read(addr); idle_write_dummy(addr, v); write(addr, rol(v)); break;
        case 0x3E: addr = addr_absx(true, cross); v = read(addr); idle_write_dummy(addr, v); write(addr, rol(v)); break;
        case 0x66: addr = addr_zp();  v = read(addr); idle_write_dummy(addr, v); write(addr, ror(v)); break;
        case 0x76: addr = addr_zpx(); v = read(addr); idle_write_dummy(addr, v); write(addr, ror(v)); break;
        case 0x6E: addr = addr_abs(); v = read(addr); idle_write_dummy(addr, v); write(addr, ror(v)); break;
        case 0x7E: addr = addr_absx(true, cross); v = read(addr); idle_write_dummy(addr, v); write(addr, ror(v)); break;

        // ---- jumps ----------------------------------------------------
        case 0x4C: PC = addr_abs(); break;                                   // JMP abs
        case 0x6C: PC = addr_ind(); break;                                   // JMP (ind)
        case 0x20: {                                                          // JSR
            u8 lo = fetch();
            idle_read(0x100 | S);            // dummy stack read
            push(u8(PC >> 8));               // PC points at the high byte
            push(u8(PC & 0xFF));
            u8 hi = fetch();
            PC = u16(lo | hi << 8);
            break;
        }
        case 0x60: {                                                          // RTS
            idle();                          // dummy stack read
            idle();                          // increment S (part of pull)
            u8 lo = pop();
            u8 hi = pop();
            PC = u16(lo | hi << 8);
            idle_read(PC); PC++;             // dummy read before increment
            break;
        }
        case 0x40: {                                                          // RTI
            idle();                          // dummy read of PC
            idle();                          // dummy stack read / S++
            P = u8((pop() & ~fB) | fU);
            u8 lo = pop();
            u8 hi = pop();
            PC = u16(lo | hi << 8);
            break;
        }
        case 0x00:                                                            // BRK
            PC++;                            // BRK pushes PC+2 from opcode
            do_interrupt(0xFFFE, true);
            break;

        // ---- branches -------------------------------------------------
        case 0x10: branch(!get_flag(fN)); break; // BPL
        case 0x30: branch( get_flag(fN)); break; // BMI
        case 0x50: branch(!get_flag(fV)); break; // BVC
        case 0x70: branch( get_flag(fV)); break; // BVS
        case 0x90: branch(!get_flag(fC)); break; // BCC
        case 0xB0: branch( get_flag(fC)); break; // BCS
        case 0xD0: branch(!get_flag(fZ)); break; // BNE
        case 0xF0: branch( get_flag(fZ)); break; // BEQ

        // ---- flag ops -------------------------------------------------
        case 0x18: idle(); set_flag(fC, false); break;
        case 0x38: idle(); set_flag(fC, true);  break;
        case 0x58: idle(); set_flag(fI, false); break;
        case 0x78: idle(); set_flag(fI, true);  break;
        case 0xB8: idle(); set_flag(fV, false); break;
        case 0xD8: idle(); P &= ~fD; break;
        case 0xF8: P |= fD; break;               // (no-op on 2A03; flag stored)

        // ---- NOP family -----------------------------------------------
        case 0x1A: case 0x3A: case 0x5A: case 0x7A: case 0xDA: case 0xFA:
            idle(); break;                                       // implied NOP
        case 0x80: case 0x82: case 0x89: case 0xC2: case 0xE2:
            fetch(); break;                                      // NOP imm
        case 0x04: case 0x44: case 0x64: read(addr_zp()); break; // NOP zp
        case 0x0C: read(addr_abs()); break;                      // NOP abs
        case 0x14: case 0x34: case 0x54: case 0x74: case 0xD4: case 0xF4:
            read(addr_zpx()); break;                             // NOP zpx
        case 0x1C: case 0x3C: case 0x5C: case 0x7C: case 0xDC: case 0xFC:
            read(addr_absx(false, cross)); break;                // NOP absx

        // ---- LAX (illegal) --------------------------------------------
        case 0xA7: A = X = read(addr_zp());  set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0xB7: A = X = read(addr_zpy()); set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0xAF: A = X = read(addr_abs()); set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0xBF: A = X = read(addr_absy(false, cross)); set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0xA3: A = X = read(addr_izx()); set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0xB3: A = X = read(addr_izy(false, cross)); set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0xBB: { // LAS: A,X,S = M & S
            v = read(addr_absy(false, cross));
            A = X = S = u8(v & S);
            set_flag(fN, A & 0x80); set_flag(fZ, A == 0);
            break;
        }

        // ---- SAX (illegal) --------------------------------------------
        case 0x87: write(addr_zp(),  u8(A & X)); break;
        case 0x97: write(addr_zpy(), u8(A & X)); break;
        case 0x8F: write(addr_abs(), u8(A & X)); break;
        case 0x83: write(addr_izx(), u8(A & X)); break;

        // ---- SBX/AXS (illegal) ----------------------------------------
        case 0xCB: {
            v = fetch_imm();
            u8 t = u8(A & X);
            u8 d = u8(t - v);
            set_flag(fC, t >= v);
            set_flag(fN, d & 0x80); set_flag(fZ, d == 0);
            X = d;
            break;
        }

        // ---- ANC / ALR / ARR (illegal) --------------------------------
        case 0x0B: case 0x2B: // ANC: AND #imm, N=C
            A &= fetch_imm();
            set_flag(fN, A & 0x80); set_flag(fZ, A == 0);
            set_flag(fC, A & 0x80);
            break;
        case 0x4B: // ALR: AND #imm, LSR A
            A &= fetch_imm();
            A = lsr(A);
            break;
        case 0x6B: { // ARR: AND #imm, ROR A with unusual V
            v = fetch_imm();
            A &= v;
            u8 r = ror(A);           // uses/sets C from original A bit0
            set_flag(fV, ((A ^ r) & 0x40) != 0); // approximated V rule
            A = r;
            set_flag(fN, A & 0x80); set_flag(fZ, A == 0);
            break;
        }

        // ---- SLO (ASL+ORA) --------------------------------------------
        case 0x07: addr = addr_zp();  v = read(addr); idle_write_dummy(addr, v); v = asl(v); write(addr, v); A |= v; set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0x17: addr = addr_zpx(); v = read(addr); idle_write_dummy(addr, v); v = asl(v); write(addr, v); A |= v; set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0x0F: addr = addr_abs(); v = read(addr); idle_write_dummy(addr, v); v = asl(v); write(addr, v); A |= v; set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0x1F: addr = addr_absx(true, cross); v = read(addr); idle_write_dummy(addr, v); v = asl(v); write(addr, v); A |= v; set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0x1B: addr = addr_absy(true, cross); v = read(addr); idle_write_dummy(addr, v); v = asl(v); write(addr, v); A |= v; set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0x03: addr = addr_izx(); v = read(addr); idle_write_dummy(addr, v); v = asl(v); write(addr, v); A |= v; set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0x13: addr = addr_izy(true, cross); v = read(addr); idle_write_dummy(addr, v); v = asl(v); write(addr, v); A |= v; set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;

        // ---- RLA (ROL+AND) --------------------------------------------
        case 0x27: addr = addr_zp();  v = read(addr); idle_write_dummy(addr, v); v = rol(v); write(addr, v); A &= v; set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0x37: addr = addr_zpx(); v = read(addr); idle_write_dummy(addr, v); v = rol(v); write(addr, v); A &= v; set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0x2F: addr = addr_abs(); v = read(addr); idle_write_dummy(addr, v); v = rol(v); write(addr, v); A &= v; set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0x3F: addr = addr_absx(true, cross); v = read(addr); idle_write_dummy(addr, v); v = rol(v); write(addr, v); A &= v; set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0x3B: addr = addr_absy(true, cross); v = read(addr); idle_write_dummy(addr, v); v = rol(v); write(addr, v); A &= v; set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0x23: addr = addr_izx(); v = read(addr); idle_write_dummy(addr, v); v = rol(v); write(addr, v); A &= v; set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0x33: addr = addr_izy(true, cross); v = read(addr); idle_write_dummy(addr, v); v = rol(v); write(addr, v); A &= v; set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;

        // ---- SRE (LSR+EOR) --------------------------------------------
        case 0x47: addr = addr_zp();  v = read(addr); idle_write_dummy(addr, v); v = lsr(v); write(addr, v); A ^= v; set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0x57: addr = addr_zpx(); v = read(addr); idle_write_dummy(addr, v); v = lsr(v); write(addr, v); A ^= v; set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0x4F: addr = addr_abs(); v = read(addr); idle_write_dummy(addr, v); v = lsr(v); write(addr, v); A ^= v; set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0x5F: addr = addr_absx(true, cross); v = read(addr); idle_write_dummy(addr, v); v = lsr(v); write(addr, v); A ^= v; set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0x5B: addr = addr_absy(true, cross); v = read(addr); idle_write_dummy(addr, v); v = lsr(v); write(addr, v); A ^= v; set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0x43: addr = addr_izx(); v = read(addr); idle_write_dummy(addr, v); v = lsr(v); write(addr, v); A ^= v; set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;
        case 0x53: addr = addr_izy(true, cross); v = read(addr); idle_write_dummy(addr, v); v = lsr(v); write(addr, v); A ^= v; set_flag(fN, A & 0x80); set_flag(fZ, A == 0); break;

        // ---- RRA (ROR+ADC) --------------------------------------------
        case 0x67: addr = addr_zp();  v = read(addr); idle_write_dummy(addr, v); v = ror(v); write(addr, v); adc(v); break;
        case 0x77: addr = addr_zpx(); v = read(addr); idle_write_dummy(addr, v); v = ror(v); write(addr, v); adc(v); break;
        case 0x6F: addr = addr_abs(); v = read(addr); idle_write_dummy(addr, v); v = ror(v); write(addr, v); adc(v); break;
        case 0x7F: addr = addr_absx(true, cross); v = read(addr); idle_write_dummy(addr, v); v = ror(v); write(addr, v); adc(v); break;
        case 0x7B: addr = addr_absy(true, cross); v = read(addr); idle_write_dummy(addr, v); v = ror(v); write(addr, v); adc(v); break;
        case 0x63: addr = addr_izx(); v = read(addr); idle_write_dummy(addr, v); v = ror(v); write(addr, v); adc(v); break;
        case 0x73: addr = addr_izy(true, cross); v = read(addr); idle_write_dummy(addr, v); v = ror(v); write(addr, v); adc(v); break;

        // ---- DCP (DEC+CMP) --------------------------------------------
        case 0xC7: addr = addr_zp();  v = read(addr); idle_write_dummy(addr, v); v = u8(v - 1); write(addr, v); cmp(A, v); break;
        case 0xD7: addr = addr_zpx(); v = read(addr); idle_write_dummy(addr, v); v = u8(v - 1); write(addr, v); cmp(A, v); break;
        case 0xCF: addr = addr_abs(); v = read(addr); idle_write_dummy(addr, v); v = u8(v - 1); write(addr, v); cmp(A, v); break;
        case 0xDF: addr = addr_absx(true, cross); v = read(addr); idle_write_dummy(addr, v); v = u8(v - 1); write(addr, v); cmp(A, v); break;
        case 0xDB: addr = addr_absy(true, cross); v = read(addr); idle_write_dummy(addr, v); v = u8(v - 1); write(addr, v); cmp(A, v); break;
        case 0xC3: addr = addr_izx(); v = read(addr); idle_write_dummy(addr, v); v = u8(v - 1); write(addr, v); cmp(A, v); break;
        case 0xD3: addr = addr_izy(true, cross); v = read(addr); idle_write_dummy(addr, v); v = u8(v - 1); write(addr, v); cmp(A, v); break;

        // ---- ISB/ISC (INC+SBC) ----------------------------------------
        case 0xE7: addr = addr_zp();  v = read(addr); idle_write_dummy(addr, v); v = u8(v + 1); write(addr, v); sbc(v); break;
        case 0xF7: addr = addr_zpx(); v = read(addr); idle_write_dummy(addr, v); v = u8(v + 1); write(addr, v); sbc(v); break;
        case 0xEF: addr = addr_abs(); v = read(addr); idle_write_dummy(addr, v); v = u8(v + 1); write(addr, v); sbc(v); break;
        case 0xFF: addr = addr_absx(true, cross); v = read(addr); idle_write_dummy(addr, v); v = u8(v + 1); write(addr, v); sbc(v); break;
        case 0xFB: addr = addr_absy(true, cross); v = read(addr); idle_write_dummy(addr, v); v = u8(v + 1); write(addr, v); sbc(v); break;
        case 0xE3: addr = addr_izx(); v = read(addr); idle_write_dummy(addr, v); v = u8(v + 1); write(addr, v); sbc(v); break;
        case 0xF3: addr = addr_izy(true, cross); v = read(addr); idle_write_dummy(addr, v); v = u8(v + 1); write(addr, v); sbc(v); break;

        // ---- SHA/SHX/SHY (unstable, common variant) -------------------
        case 0x9F: { // SHA absy
            u8 lo = fetch(); u8 hi = fetch();
            u16 base = u16(lo | hi << 8);
            u32 sum = base + Y;
            idle_read(u16((base & 0xFF00) | (sum & 0xFF)));
            u8 val = u8(A & X & ((hi + 1) & 0xFF));
            write(u16((sum & 0xFFFF) | u16((hi + 1) & 0xFF) << 8), val);
            break;
        }
        case 0x93: { // SHA izy
            u8 z = fetch();
            u8 plo = read(z); u8 phi = read(u8(z + 1));
            u16 base = u16(plo | phi << 8);
            u32 sum = base + Y;
            idle_read(u16((base & 0xFF00) | (sum & 0xFF)));
            u8 val = u8(A & X & ((phi + 1) & 0xFF));
            write(u16((sum & 0xFFFF) | u16((phi + 1) & 0xFF) << 8), val);
            break;
        }
        case 0x9E: { // SHX absy
            u8 lo = fetch(); u8 hi = fetch();
            u16 base = u16(lo | hi << 8);
            u32 sum = base + Y;
            idle_read(u16((base & 0xFF00) | (sum & 0xFF)));
            write(u16((sum & 0xFFFF) | u16((hi + 1) & 0xFF) << 8), u8(X & ((hi + 1) & 0xFF)));
            break;
        }
        case 0x9C: { // SHY absx
            u8 lo = fetch(); u8 hi = fetch();
            u16 base = u16(lo | hi << 8);
            u32 sum = base + X;
            idle_read(u16((base & 0xFF00) | (sum & 0xFF)));
            write(u16((sum & 0xFFFF) | u16((hi + 1) & 0xFF) << 8), u8(Y & ((hi + 1) & 0xFF)));
            break;
        }
        case 0x9B: { // TAS: S = A & X; SHA
            u8 lo = fetch(); u8 hi = fetch();
            u16 base = u16(lo | hi << 8);
            u32 sum = base + Y;
            idle_read(u16((base & 0xFF00) | (sum & 0xFF)));
            S = u8(A & X);
            write(u16((sum & 0xFFFF) | u16((hi + 1) & 0xFF) << 8), u8(A & X & ((hi + 1) & 0xFF)));
            break;
        }

        // ---- JAM ------------------------------------------------------
        case 0x02: case 0x12: case 0x22: case 0x32: case 0x42: case 0x52:
        case 0x62: case 0x72: case 0x92: case 0xB2: case 0xD2: case 0xF2:
            halted = true;
            idle();
            break;

        default:
            // Unknown opcode: treat as 2-cycle NOP so the machine survives.
            idle();
            break;
    }
    return u32(total_cycles - cycles_at_start);
}

// -----------------------------------------------------------------------
// Persistence
// -----------------------------------------------------------------------
void CPU::serialize(Serializer& s) const {
    s.write_u8(A); s.write_u8(X); s.write_u8(Y); s.write_u8(S);
    s.write_u16(PC);
    s.write_u8(P);
    s.write_bool(halted);
    s.write_bool(nmi_pending);
    s.write_u64(total_cycles);
}

void CPU::deserialize(Serializer& s) {
    A = s.read_u8(); X = s.read_u8(); Y = s.read_u8(); S = s.read_u8();
    PC = s.read_u16();
    P = s.read_u8();
    halted = s.read_bool();
    nmi_pending = s.read_bool();
    total_cycles = s.read_u64();
}

} // namespace nes
