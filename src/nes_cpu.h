// nes_cpu.h — cycle-counted Ricoh 2A03 (6502) CPU core.
//
// All 151 official opcodes plus the stable illegal ones (LAX/SAX/DCP/ISB/
// SLO/RLA/SRE/RRA/ANC/ALR/ARR/SBX/LAS/SHA/SHX/SHY/NOP family, SBC 0xEB).
// Decimal mode is deliberately NOT implemented — the 2A03 in the NES has
// its BCD logic disabled, and ADC/SBC ignore the D flag.
//
// Every bus access happens on its natural cycle: page-cross penalties,
// RMW double-writes, branch penalties and stack dummy reads are all
// modelled, so read/write timing against $2002/$2007/mapper registers is
// correct to the cycle.
// SPDX-License-Identifier: MIT
#pragma once

#include "nes_types.h"

namespace nes {

class Bus; // fwd

class CPU {
public:
    explicit CPU(Bus& bus) : m_bus(bus) {}

    void power_up();          // reset registers to power-up state
    void reset();             // RESET vector sequence
    // Execute one instruction; returns CPU cycles consumed.
    u32 step();

    // Register state -----------------------------------------------------
    u8  A = 0, X = 0, Y = 0, S = 0xFD;
    u16 PC = 0;
    // P flag bits (stored directly; bit5 always 1, bit4 only on stack)
    u8  P = 0x24;
    bool halted = false;      // JAM opcode detected

    // Interrupt lines ----------------------------------------------------
    bool nmi_pending = false; // level latch set by PPU edge
    void trigger_nmi() { nmi_pending = true; }
    // The IRQ line is polled from the bus each instruction (APU frame +
    // DMC + mapper IRQ sources are ORed there).

    u64 total_cycles = 0;     // cycles since power-up

    void serialize(Serializer& s) const;
    void deserialize(Serializer& s);

    // Flag helpers --------------------------------------------------------
    enum : u8 { fC = 0x01, fZ = 0x02, fI = 0x04, fD = 0x08,
                fB = 0x10, fU = 0x20, fV = 0x40, fN = 0x80 };
    bool get_flag(u8 f) const { return (P & f) != 0; }
    void set_flag(u8 f, bool v) { P = v ? (P | f) : (P & ~f); }

private:
    Bus& m_bus;

    // Cycle primitives: each bus access takes exactly one CPU cycle.
    u8  read(u16 addr);                  // 1 cycle
    void write(u16 addr, u8 v);          // 1 cycle
    void idle_read(u16 addr);            // 1 cycle, dummy read (no effect)
    void idle_write_dummy(u16 addr, u8 old); // RMW cycle 2: re-write old value
    void idle();                         // 1 cycle, no bus access
    void tick();                         // advance one CPU cycle (bus hook)

    u8  fetch() { return read(PC++); }

    // Addressing helpers; perform their own bus fetches (with cycles).
    u16 addr_imm()  { return PC++; }                          // operand fetch by caller
    u16 addr_zp();
    u16 addr_zpx();
    u16 addr_zpy();
    u16 addr_abs();
    u16 addr_absx(bool always_fixup, bool& page_crossed);
    u16 addr_absy(bool always_fixup, bool& page_crossed);
    u16 addr_ind();                                          // JMP ($xxxx) with page bug
    u16 addr_izx();
    u16 addr_izy(bool always_fixup, bool& page_crossed);
    u8  fetch_imm() { return fetch(); }

    // Operations ----------------------------------------------------------
    void adc(u8 v);
    void sbc(u8 v) { adc(u8(~v)); }
    u8   asl(u8 v);
    u8   lsr(u8 v);
    u8   rol(u8 v);
    u8   ror(u8 v);
    void cmp(u8 r, u8 v);
    void bit(u8 v);
    void branch(bool cond);

    void push(u8 v)  { write(0x100 | S, v); S--; }
    u8   pop()       { S++; return read(0x100 | S); }

    void do_interrupt(u16 vector, bool is_brk);
};

} // namespace nes
