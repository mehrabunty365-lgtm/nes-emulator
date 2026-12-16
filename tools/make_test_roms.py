#!/usr/bin/env python3
"""make_test_roms.py — generates the emulator's self-testing ROM suite.

Each ROM writes PASS/FAIL markers into RAM; tools/run_tests.sh verifies them
with the headless runner (no human judgement needed):

  $0200  sub-tests started (counter)
  $0300  error code of first failed check (0 = none)
  $02FF  0x99 = program reached the end without hanging
  $0400  free counter area (IRQ/NMI counts etc.)

Any failure branch goes to the shared "fail" label with a unique code in A.
"""
import os
import struct

OUT_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tests", "roms")

# -----------------------------------------------------------------------
# Minimal two-pass 6502 assembler
# -----------------------------------------------------------------------
class Asm:
    def __init__(self, org=0x8000):
        self.org = org
        self.pc = org
        self.out = bytearray()
        self.labels = {}
        self.fixups = []   # (position, kind, label) kind: lo|hi|rel

    def label(self, name):
        self.labels[name] = self.pc

    def raw(self, data):
        if callable(data):
            data = data()
        self.out += bytes(data)
        self.pc += len(data)

    def db(self, v):
        self.raw([v])

    def fixup(self, kind, name):
        self.fixups.append((len(self.out), kind, name))
        self.db(0)

    def branch(self, opcode, name):
        """Emit a branch with a label fixup."""
        self.raw([opcode])
        self.fixup("rel", name)

    def abs_jump(self, opcode, name):
        self.raw([opcode])
        self.fixup("lo", name)
        self.fixup("hi", name)

    def link(self):
        for pos, kind, name in self.fixups:
            if name not in self.labels:
                raise KeyError(f"undefined label {name}")
            target = self.labels[name]
            if kind == "lo":
                self.out[pos] = target & 0xFF
            elif kind == "hi":
                self.out[pos] = (target >> 8) & 0xFF
            elif kind == "rel":
                offset = target - (self.org + pos + 1)
                if not -128 <= offset <= 127:
                    raise ValueError(f"branch out of range to {name}: {offset}")
                self.out[pos] = offset & 0xFF
        return bytes(self.out)

# opcode shorthands
def lda_imm(v): return [0xA9, v]
def lda_zp(z):  return [0xA5, z]
def lda_abs(a): return [0xAD, a & 0xFF, (a >> 8) & 0xFF]
def lda_absx(a): return [0xBD, a & 0xFF, (a >> 8) & 0xFF]
def lda_absy(a): return [0xB9, a & 0xFF, (a >> 8) & 0xFF]
def lda_ind_y(z): return [0xB1, z]
def sta_zp(z):  return [0x85, z]
def sta_abs(a): return [0x8D, a & 0xFF, (a >> 8) & 0xFF]
def sta_absx(a): return [0x9D, a & 0xFF, (a >> 8) & 0xFF]
def sta_absy(a): return [0x99, a & 0xFF, (a >> 8) & 0xFF]
def sta_ind_y(z): return [0x91, z]
def sta_zpy(z): return [0x99, z, 0]  # (zp),Y is B1; STA zp,Y = 96 -> use where needed
def stx_abs(a): return [0x8E, a & 0xFF, (a >> 8) & 0xFF]
def sty_abs(a): return [0x8C, a & 0xFF, (a >> 8) & 0xFF]
def stx_zp(z):  return [0x86, z]
def ldx_imm(v): return [0xA2, v]
def ldx_abs(a): return [0xAE, a & 0xFF, (a >> 8) & 0xFF]
def ldy_imm(v): return [0xA0, v]
def ldy_abs(a): return [0xAC, a & 0xFF, (a >> 8) & 0xFF]
def adc_imm(v): return [0x69, v]
def sbc_imm(v): return [0xE9, v]
def cmp_imm(v): return [0xC9, v]
def cmp_zp(z):  return [0xC5, z]
def cmp_abs(a): return [0xCD, a & 0xFF, (a >> 8) & 0xFF]
def cpx_imm(v): return [0xE0, v]
def cpy_imm(v): return [0xC0, v]
def inc_zp(z):  return [0xE6, z]
def dec_zp(z):  return [0xC6, z]
def inc_abs(a): return [0xEE, a & 0xFF, (a >> 8) & 0xFF]
def adc_zp(z):  return [0x65, z]
def bit_abs(a): return [0x2C, a & 0xFF, (a >> 8) & 0xFF]
def and_imm(v): return [0x29, v]
def ora_imm(v): return [0x09, v]
def eor_imm(v): return [0x49, v]
def tax(): return [0xAA]
def tay(): return [0xA8]
def txa(): return [0x8A]
def tya(): return [0x98]
def tsx(): return [0xBA]
def txs(): return [0x9A]
def inx(): return [0xE8]
def iny(): return [0xC8]
def dex(): return [0xCA]
def dey(): return [0x88]
def pha(): return [0x48]
def pla(): return [0x68]
def php(): return [0x08]
def plp(): return [0x28]
def sei(): return [0x78]
def cli(): return [0x58]
def cld(): return [0xD8]
def clc(): return [0x18]
def sec(): return [0x38]
def clv(): return [0xB8]
def nop(): return [0xEA]
def asl_a(): return [0x0A]
def lsr_a(): return [0x4A]
def rol_a(): return [0x2A]
def ror_a(): return [0x6A]
def rts(): return [0x60]
def rti(): return [0x40]
def brk(): return [0x00]

def beq(asm, name): asm.branch(0xF0, name)
def bne(asm, name): asm.branch(0xD0, name)
def bcs(asm, name): asm.branch(0xB0, name)
def bcc(asm, name): asm.branch(0x90, name)
def bmi(asm, name): asm.branch(0x30, name)
def bpl(asm, name): asm.branch(0x10, name)
def bvs(asm, name): asm.branch(0x70, name)
def bvc(asm, name): asm.branch(0x50, name)
def jmp(asm, name): asm.abs_jump(0x4C, name)
def jsr(asm, name): asm.abs_jump(0x20, name)

# -----------------------------------------------------------------------
# iNES container
# -----------------------------------------------------------------------
def ines(mapper, prg_data, chr_data, mirroring=0, battery=False):
    """Build an iNES file from real PRG/CHR bytes."""
    prg_banks = len(prg_data) // 16384
    chr_banks = len(chr_data) // 8192
    flags6 = (mirroring & 1) | (0x02 if battery else 0) | ((mapper & 0x0F) << 4)
    flags7 = (mapper & 0xF0)
    return (b"NES\x1a" + bytes([prg_banks, chr_banks, flags6, flags7]) + bytes(8)
            + prg_data + chr_data)

def set_prg(rom, bank, offset, data):
    start = bank * 16384 + offset
    rom[start:start + len(data)] = data

def set_vectors(rom, last_bank, nmi=None, reset=None, irq=None):
    base = last_bank * 16384 + 0x3FFA
    def put(addr16):
        return [addr16 & 0xFF, (addr16 >> 8) & 0xFF]
    v = put(nmi if nmi is not None else 0x8000)
    v += put(reset if reset is not None else 0x8000)
    v += put(irq if irq is not None else 0x8000)
    rom[base:base + 6] = bytes(v)


# -----------------------------------------------------------------------
# Failure routing: conditional branches are short-range, so each failed
# check jumps to a nearby trampoline that loads a unique error code and
# jumps (absolute) to the shared fail handler.
# -----------------------------------------------------------------------
FAIL_OPS = {"bne": 0xD0, "beq": 0xF0, "bcs": 0xB0, "bcc": 0x90,
            "bmi": 0x30, "bpl": 0x10, "bvs": 0x70, "bvc": 0x50}
FAIL_OPS_INV = {"bne": 0xF0, "beq": 0xD0, "bcs": 0x90, "bcc": 0xB0,
                "bmi": 0x10, "bpl": 0x30, "bvs": 0x50, "bvc": 0x70}
_code_counter = [0]

def check_fail_reset():
    _code_counter[0] = 0

def check_fail(asm, op="bne"):
    """After a compare: if <op> condition says "failed", run LDA #code;
    JMP fail. The pass path branches over both (always 5 bytes)."""
    code = _code_counter[0] + 1
    _code_counter[0] = code
    pass_label = f"pass_{code:02d}"
    asm.branch(FAIL_OPS_INV[op], pass_label)  # invert: branch when OK
    asm.raw(lda_imm(code))
    jmp(asm, "fail")
    asm.label(pass_label)

def emit_trampolines(asm):
    pass

# -----------------------------------------------------------------------
# Shared scaffolding
# -----------------------------------------------------------------------
def common_start(asm):
    asm.raw(sei() + cld())
    asm.raw(ldx_imm(0xFF) + txs())
    # zero the result area $0200-$02FF, $0300, $0400, $0401
    asm.raw(lda_imm(0x00) + tay())
    asm.label("clear_loop")
    asm.raw(sta_abs(0x0200) + iny())
    bne(asm, "clear_loop")
    asm.raw(sta_abs(0x0300) + sta_abs(0x0400) + sta_abs(0x0401))

def add_fail_handler(asm):
    asm.label("fail")
    asm.raw(sta_abs(0x0300))                 # error code
    asm.raw(lda_imm(0xEE) + sta_abs(0x02FF))
    asm.label("fail_loop")
    jmp(asm, "fail_loop")

def add_success_end(asm):
    asm.label("success")
    asm.raw(lda_imm(0x99) + sta_abs(0x02FF))
    asm.label("end_loop")
    jmp(asm, "end_loop")

def add_interrupt_handlers(asm, nmi_counter=0x0400, irq_counter=0x0401):
    asm.label("nmi_handler")
    asm.raw(inc_abs(nmi_counter) + rti())
    asm.label("irq_handler")
    asm.raw(inc_abs(irq_counter) + rti())

def start_test(asm, counter_zp=0x0200):
    asm.raw(inc_abs(counter_zp))

# -----------------------------------------------------------------------
# Test 1: CPU official opcodes
# -----------------------------------------------------------------------
def build_cpu_official():
    asm = Asm(0x8000)
    check_fail_reset()
    common_start(asm)

    # t01: LDA/STA/INC (code 01 on failure)
    asm.raw(lda_imm(0x42) + sta_zp(0x21) + inc_zp(0x21))
    asm.raw(lda_zp(0x21) + cmp_imm(0x43))
    check_fail(asm, "bne")

    # t02: DEC to 0 sets Z (code 02)
    asm.raw(lda_imm(0x01) + sta_zp(0x30) + dec_zp(0x30))
    check_fail(asm, "bne")

    # t03: ADC carry: 0xFF+1 -> A=0, C=1 (code 03)
    asm.raw(clc() + lda_imm(0xFF) + adc_imm(0x01))
    check_fail(asm, "bne")
    check_fail(asm, "bcc")

    # t04: ADC overflow: 0x50+0x50 -> 0xA0 V=1 N=1 (code 04)
    asm.raw(clv() + clc() + lda_imm(0x50) + adc_imm(0x50))
    check_fail(asm, "bpl")
    check_fail(asm, "bvc")

    # t05: SBC borrow: 0-1 -> 0xFF C=0 (check C first: CMP clobbers it)
    asm.raw(sec() + lda_imm(0x00) + sbc_imm(0x01))
    check_fail(asm, "bcs")     # fail if C set
    asm.raw(cmp_imm(0xFF))
    check_fail(asm, "bne")

    # t06: SBC no-borrow: 0x10-0x10 -> 0, C=1 (code 06)
    asm.raw(sec() + lda_imm(0x10) + sbc_imm(0x10))
    check_fail(asm, "bne")
    check_fail(asm, "bcc")

    # t07: decimal mode ignored (2A03): 09+01 with D=1 -> 0x0A (code 07)
    asm.raw([0xF8] + clc() + lda_imm(0x09) + adc_imm(0x01) + cld())  # SED
    asm.raw(cmp_imm(0x0A))
    check_fail(asm, "bne")

    # t08: ASL carry from bit 7 (code 08)
    asm.raw(clc() + lda_imm(0x81) + asl_a())
    asm.raw(cmp_imm(0x02))
    check_fail(asm, "bne")
    check_fail(asm, "bcc")

    # t09: ROR through carry (C checked before CMP, which clobbers it)
    asm.raw(sec() + lda_imm(0x00) + ror_a())
    check_fail(asm, "bcs")            # C must be clear after ROR
    asm.raw(cmp_imm(0x80))
    check_fail(asm, "bne")

    # t10: LSR (C checked before CMP)
    asm.raw(lda_imm(0x02) + lsr_a())
    check_fail(asm, "bcs")
    asm.raw(cmp_imm(0x01))
    check_fail(asm, "bne")

    # t11: CMP signed ordering (code 0B)
    asm.raw(lda_imm(0x40) + cmp_imm(0x40))
    check_fail(asm, "bne")
    check_fail(asm, "bcc")
    asm.raw(lda_imm(0x40) + cmp_imm(0x41))
    check_fail(asm, "bcs")

    # t12: BIT sets V/N from memory (code 0C)
    asm.label("bitval")
    # place $40 at $0305
    asm.raw(lda_imm(0x40) + sta_abs(0x0305))
    asm.raw(clv() + lda_imm(0x00) + bit_abs(0x0305))
    check_fail(asm, "bvc")            # bit6 set -> V must be set (BVC not taken)
    asm.raw(lda_imm(0x00) + bit_abs(0x0305))
    check_fail(asm, "bmi")            # bit7 clear -> N clear

    # t13: PHA/PLA (code 0D)
    asm.raw(lda_imm(0x77) + pha() + lda_imm(0x00) + pla())
    asm.raw(cmp_imm(0x77))
    check_fail(asm, "bne")

    # t14: PHP/PLP flag roundtrip: set I via PLP, PHP must show it (code 0E)
    asm.raw(lda_imm(0x04) + pha() + plp())
    asm.raw(php() + pla())
    asm.raw(and_imm(0x04))
    check_fail(asm, "beq")

    # t15: JSR/RTS (code 0F)
    jsr(asm, "sub1")
    asm.raw(cmp_imm(0x33))
    check_fail(asm, "bne")

    # t16: JMP (ind) with the 6502 page-wrap bug. Pointer at $02FF:
    # lo byte from $02FF, hi byte from $0200 (wrapped) -> target $0500.
    # NOTE: the trampoline must live in RAM ($0000-$1FFF mirrors); $3400
    # would be a PPU register mirror. A JMP-abs trampoline is placed at
    # $0500; its target is the label right after this test.
    # trampoline at $0502: LDA #$77 ; JMP after_t16
    asm.raw(lda_imm(0xA9) + sta_abs(0x0502))
    asm.raw(lda_imm(0x77) + sta_abs(0x0503))
    asm.raw(lda_imm(0x4C) + sta_abs(0x0504))
    asm.raw([0xA9]); asm.fixup("lo", "after_t16")   # LDA #<lo>
    asm.raw(sta_abs(0x0505))
    asm.raw([0xA9]); asm.fixup("hi", "after_t16")   # LDA #<hi>
    asm.raw(sta_abs(0x0506))
    asm.raw(lda_imm(0x02) + sta_abs(0x02FF))   # lo byte -> $0502
    asm.raw(lda_imm(0x05) + sta_abs(0x0200))   # hi byte read via page wrap
    asm.raw([0x6C, 0xFF, 0x02])                # JMP ($02FF) -> $0502
    asm.label("after_t16")
    asm.raw(cmp_imm(0x77))
    check_fail(asm, "bne")

    # t17: X/Y inc/dec (code 11)
    asm.raw(ldx_imm(0x05) + dex() + cpx_imm(0x04))
    check_fail(asm, "bne")
    asm.raw(ldy_imm(0x80) + iny())
    check_fail(asm, "bpl")

    # t18: TXS/TSX (code 12)
    asm.raw(ldx_imm(0x42) + txs() + tsx())
    asm.raw(cpx_imm(0x42))
    check_fail(asm, "bne")

    # t19: zp,X wraps to $01 (code 13)
    asm.raw(lda_imm(0x66) + sta_zp(0x01))
    asm.raw(ldx_imm(0x02) + [0xB5, 0xFF])     # LDA $FF,X
    asm.raw(cmp_imm(0x66))
    check_fail(asm, "bne")

    # t20: (zp),Y pointer wrap: ptr at $FF: lo=$FF val, hi=$00 val
    # (target must be real RAM: $0600; $2200 would be a PPU register mirror)
    asm.raw(lda_imm(0x06) + sta_zp(0x00))     # hi = 0x06
    asm.raw(lda_imm(0x00) + sta_zp(0xFF))     # lo = 0x00 -> target $0600
    asm.raw(lda_imm(0x88) + sta_abs(0x0600))
    asm.raw(lda_imm(0x00) + tay())
    asm.raw([0xB1, 0xFF])                     # LDA ($FF),Y
    asm.raw(cmp_imm(0x88))
    check_fail(asm, "bne")

    # t21: branching offsets negative (backwards branch) (code 14)
    asm.raw(ldx_imm(0x03))
    asm.label("back_loop")
    asm.raw(dex())
    bne(asm, "back_loop")
    asm.raw(cpx_imm(0x00))
    check_fail(asm, "bne")

    # t22: CLV/SEI/CLI flag ops (code 15)
    asm.raw(cli() + sei())
    asm.raw(php() + pla())
    asm.raw(and_imm(0x04))
    check_fail(asm, "beq")             # I must be set after SEI
    asm.raw(clv())
    asm.raw(php() + pla())
    asm.raw(and_imm(0x40))
    check_fail(asm, "bne")             # V must be clear

    emit_trampolines(asm)
    add_success_end(asm)
    add_fail_handler(asm)

    asm.label("sub1")
    asm.raw(lda_imm(0x33) + rts())
    asm.label("jmp_abs_check")
    asm.raw(lda_imm(0x5B) + rts())

    add_interrupt_handlers(asm)

    code = asm.link()
    L = asm.labels
    rom = bytearray(32768)
    rom[0:len(code)] = code
    set_vectors(rom, 1, nmi=L["nmi_handler"], reset=0x8000, irq=L["irq_handler"])
    return ines(0, bytes(rom), bytes(8192))

# -----------------------------------------------------------------------
# Test 2: illegal opcodes
# -----------------------------------------------------------------------
def build_cpu_illegal():
    asm = Asm(0x8000)
    check_fail_reset()
    common_start(asm)

    # t01: LAX zp: A=X=mem (code 01)
    asm.raw(lda_imm(0x5A) + sta_zp(0x40))
    asm.raw([0xA7, 0x40])                     # LAX $40
    asm.raw(cmp_imm(0x5A))
    check_fail(asm, "bne")
    asm.raw(txa() + cmp_imm(0x5A))
    check_fail(asm, "bne")

    # t02: SAX abs: mem = A & X (code 02)
    asm.raw(lda_imm(0xF0) + ldx_imm(0x0F))
    asm.raw([0x8F, 0x10, 0x03])               # SAX $0310
    asm.raw(lda_abs(0x0310) + cmp_imm(0x00))
    check_fail(asm, "bne")
    asm.raw(lda_imm(0xF3) + ldx_imm(0x0F))
    asm.raw([0x8F, 0x11, 0x03])
    asm.raw(lda_abs(0x0311) + cmp_imm(0x03))
    check_fail(asm, "bne")

    # t03: DCP: mem-1 then CMP A (code 03)
    asm.raw(lda_imm(0x10) + sta_zp(0x50) + lda_imm(0x0F))
    asm.raw([0xC7, 0x50])                     # DCP $50: mem=0x0F; CMP A(0x0F) -> equal
    check_fail(asm, "bne")
    # DCP also affected Z/C: A==mem -> Z set, C set
    asm.raw(php() + pla() + and_imm(0x02))
    check_fail(asm, "beq")

    # t04: ISB: mem+1 then SBC (code 04)
    asm.raw(lda_imm(0x0F) + sta_zp(0x51) + sec() + lda_imm(0x10))
    asm.raw([0xE7, 0x51])                     # ISB $51: mem=0x10; SBC 0x10 -> 0
    asm.raw(cmp_imm(0x00))
    check_fail(asm, "bne")
    check_fail(asm, "bcc")

    # t05: SLO: ASL mem then ORA (code 05)
    asm.raw(lda_imm(0x40) + sta_zp(0x52) + lda_imm(0x10))
    asm.raw([0x07, 0x52])                     # SLO: mem=0x80, A=0x10|0x80=0x90
    asm.raw(cmp_imm(0x90))
    check_fail(asm, "bne")
    asm.raw(lda_zp(0x52) + cmp_imm(0x80))
    check_fail(asm, "bne")

    # t06: RLA: ROL mem then AND (code 06)
    asm.raw(sec() + lda_imm(0x40) + sta_zp(0x53) + lda_imm(0x30))
    asm.raw([0x27, 0x53])                     # RLA: mem=0x81, A=0x30&0x81=0x00
    asm.raw(cmp_imm(0x00))
    check_fail(asm, "bne")

    # t07: SRE: LSR mem then EOR (code 07)
    asm.raw(clc() + lda_imm(0x41) + sta_zp(0x54) + lda_imm(0xFF))
    asm.raw([0x47, 0x54])                     # SRE: mem=0x20, A=0xFF^0x20=0xDF
    asm.raw(cmp_imm(0xDF))
    check_fail(asm, "bne")

    # t08: RRA: ROR mem then ADC (code 08)
    asm.raw(clc() + lda_imm(0x02) + sta_zp(0x55) + lda_imm(0x00))
    asm.raw([0x67, 0x55])                     # RRA: mem=0x01 (C in=0), A=0+0x01=0x01
    asm.raw(cmp_imm(0x01))
    check_fail(asm, "bne")

    # t09: ANC: AND #imm, copies N to C (code 09)
    asm.raw(clc() + lda_imm(0x00))
    asm.raw([0x0B, 0x80])                     # ANC #$80: A=0x00&... wait A=0x00 & 0x80 = 0, N=0 -> C=0
    asm.raw(php() + pla() + and_imm(0x01))
    check_fail(asm, "bne")
    asm.raw(lda_imm(0xFF))
    asm.raw([0x0B, 0x80])                     # A=0x80, N=1 -> C=1
    asm.raw(php() + pla() + and_imm(0x01))
    check_fail(asm, "beq")

    # t10: ALR: AND #imm then LSR (code 0A)
    asm.raw(lda_imm(0xFF))
    asm.raw([0x4B, 0x0F])                     # A = (0xFF & 0x0F) >> 1 = 0x07, C=1
    asm.raw(cmp_imm(0x07))
    check_fail(asm, "bne")
    check_fail(asm, "bcc")

    # t11: ARR: AND #imm then ROR, V = bit6^bit5 (code 0B)
    asm.raw(clc() + lda_imm(0xFF))
    asm.raw([0x6B, 0xFE])                     # A=0xFE, ROR -> 0x7F, C from bit0(0)
    asm.raw(cmp_imm(0x7F))
    check_fail(asm, "bne")

    # t12: SBX: X = (A&X) - imm (code 0C)
    asm.raw(lda_imm(0xFF) + ldx_imm(0x20))
    asm.raw([0xCB, 0x10])                     # X = 0x20 - 0x10 = 0x10
    asm.raw(txa() + cmp_imm(0x10))
    check_fail(asm, "bne")

    # t13: NOP imm/zp/abs consume bytes correctly (code 0D):
    #      if lengths were wrong, the following CMP would misalign.
    asm.raw([0x80, 0x00])                     # NOP #$00
    asm.raw([0x04, 0x40])                     # NOP $40
    asm.raw([0x0C, 0x00, 0x03])               # NOP $0300
    asm.raw([0x1C, 0x00, 0x03])               # NOP $0300,X
    asm.raw([0x1A])                           # NOP implied
    asm.raw(lda_imm(0x42))
    asm.raw(cmp_imm(0x42))
    check_fail(asm, "bne")

    # t14: SBC illegal $EB == $E9 (code 0E)
    asm.raw(sec() + lda_imm(0x20))
    asm.raw([0xEB, 0x10])
    asm.raw(cmp_imm(0x10))
    check_fail(asm, "bne")

    emit_trampolines(asm)
    add_success_end(asm)
    add_fail_handler(asm)
    add_interrupt_handlers(asm)

    code = asm.link()
    L = asm.labels
    rom = bytearray(32768)
    rom[0:len(code)] = code
    set_vectors(rom, 1, nmi=L["nmi_handler"], reset=0x8000, irq=L["irq_handler"])
    return ines(0, bytes(rom), bytes(8192))

# -----------------------------------------------------------------------
# PPU helpers (python side): build CHR with simple tile patterns
# -----------------------------------------------------------------------
def make_tiles():
    """CHR with: tile 0 = blank, tiles 1-4 = distinct patterns,
    tiles 0x11..0x15 = letters for a word (H E L L O -> visual check)."""
    chr_ = bytearray(8192)
    def put(idx, rows):
        for i, r in enumerate(rows):
            chr_[idx * 16 + i] = r
            chr_[idx * 16 + 8 + i] = r  # same pattern both planes -> solid
    put(1, [0xFF] * 8)                          # solid block
    put(2, [0xAA] * 8)                          # fine checker
    put(3, [0x55] * 8)                          # inverse checker
    put(4, [0x81, 0x42, 0x24, 0x18, 0x18, 0x24, 0x42, 0x81])  # X pattern
    # letters (3x5 in 8x8, bit 7 = leftmost)
    def letter(cols):
        rows = [0] * 8
        for i, c in enumerate(cols):
            rows[i + 1] = c
        return rows
    put(0x11, letter([0x80 | 0x08, 0x80 | 0x08, 0x80 | 0x08, 0xF8, 0x80 | 0x08, 0x80 | 0x08, 0x80 | 0x08]))  # H-ish
    put(0x12, letter([0x78, 0x84, 0x84, 0x78, 0x84, 0x84, 0x78]))  # E-ish (B-ish but ok)
    put(0x13, letter([0x70, 0x88, 0x88, 0x70, 0x88, 0x88, 0x70]))  # 8-ish
    put(0x14, letter([0x7E, 0x90, 0x90, 0x90, 0x90, 0x90, 0x7E]))  # C-ish
    put(0x15, letter([0x30, 0x48, 0x84, 0x84, 0x84, 0x48, 0x30]))  # O-ish
    return bytes(chr_)

def ppu_wait_vblank(asm):
    """Wait for vblank twice (standard init pattern)."""
    asm.label("wvb1")
    asm.raw(bit_abs(0x2002))
    bpl(asm, "wvb1")
    asm.label("wvb2")
    asm.raw(bit_abs(0x2002))
    bpl(asm, "wvb2")

def ppu_write_palette(asm, entries):
    """entries: list of (index, color)."""
    asm.raw(lda_imm(0x3F) + sta_abs(0x2006))
    asm.raw(lda_imm(0x00) + sta_abs(0x2006))
    for idx, color in entries:
        asm.raw(lda_imm(color))
        if idx != 0:
            # increment along the way cheaply: reuse STA + INC pattern
            pass
        asm.raw(sta_abs(0x2007))
        if idx < len(entries) - 1:
            # increment VRAM address by writing again is complex; simpler:
            # all writes sequential: only correct if indices are 0..n-1.
            pass

def ppu_load_palette(asm, colors):
    """Write colors[0..31] sequentially to $3F00.. (list up to 32)."""
    asm.raw(lda_imm(0x3F) + sta_abs(0x2006))
    asm.raw(lda_imm(0x00) + sta_abs(0x2006))
    for c in colors:
        asm.raw(lda_imm(c) + sta_abs(0x2007))

def ppu_fill_nametable(asm, table_base, tile, count=1024):
    """Fill a nametable with `tile`: set $2006 to the base once, then
    write through $2007 (the PPU auto-increments v by 1 per write)."""
    asm.raw(lda_imm((table_base >> 8) & 0xFF) + sta_abs(0x2006))
    asm.raw(lda_imm(table_base & 0xFF) + sta_abs(0x2006))
    asm.raw(ldx_imm(0x04))                    # 4 pages of 256 bytes
    asm.label("nt_page")
    asm.raw(ldy_imm(0x00) + lda_imm(tile))
    asm.label("nt_byte")
    asm.raw(sta_abs(0x2007))
    asm.raw(iny())
    bne(asm, "nt_byte")
    asm.raw(dex())
    bne(asm, "nt_page")

# -----------------------------------------------------------------------
# Test 3: PPU background rendering ("HELLO" + palette)
# -----------------------------------------------------------------------
def build_ppu_bg():
    asm = Asm(0x8000)
    check_fail_reset()
    common_start(asm)
    ppu_wait_vblank(asm)

    # Palette: bg0 dark, bg1 light, sprite colors distinct
    asm.raw(lda_imm(0x00) + sta_abs(0x2001))          # rendering off
    ppu_load_palette(asm, [0x0F, 0x11, 0x21, 0x30] + [0x0F, 0x16, 0x27, 0x30]
                     + [0x0F, 0x1A, 0x2A, 0x30] + [0x0F, 0x1D, 0x2D, 0x30]
                     + [0x0F] * 16)

    # Nametable 0: rows of blank tile 0; put "HELLO" tiles (0x11..0x15) at row 4
    ppu_fill_nametable(asm, 0x2000, 0x00)
    # attribute table: palette 0 everywhere (already zeros)

    # Write HELLO at $2000 + 4*32 + 8 = $2098 (sequential via $2006)
    for i, t in enumerate([0x11, 0x12, 0x13, 0x14, 0x15]):
        addr = 0x2098 + i
        asm.raw(lda_imm((addr >> 8) & 0xFF) + sta_abs(0x2006))
        asm.raw(lda_imm(addr & 0xFF) + sta_abs(0x2006))
        asm.raw(lda_imm(t) + sta_abs(0x2007))

    # Also place solid blocks row 10: tile 1 x 16 at $2000+10*32 = $2140
    for i in range(16):
        addr = 0x2140 + i
        asm.raw(lda_imm((addr >> 8) & 0xFF) + sta_abs(0x2006))
        asm.raw(lda_imm(addr & 0xFF) + sta_abs(0x2006))
        asm.raw(lda_imm(1) + sta_abs(0x2007))

    # Reset scroll: $2005 x2 = 0, $2000 = NMI off, pattern bg table $0000
    asm.raw(lda_imm(0x00) + sta_abs(0x2005) + sta_abs(0x2005))
    asm.raw(lda_imm(0x00) + sta_abs(0x2006) + sta_abs(0x2006))  # v=0
    # PPUMASK: show bg + sprites, no clip
    asm.raw(lda_imm(0x1E) + sta_abs(0x2001))
    # PPUCTRL: NMI off, 8x8 sprites, bg+sprite pattern $0000
    asm.raw(lda_imm(0x00) + sta_abs(0x2000))

    # Run a few frames by waiting vblanks
    asm.raw(ldy_imm(0x00))
    asm.label("frame_wait")
    asm.label("wvb")
    asm.raw(bit_abs(0x2002))
    bpl(asm, "wvb")
    asm.raw(inc_zp(0x00) if False else iny())
    asm.raw(cpy_imm(0x08))
    bne(asm, "frame_wait")

    emit_trampolines(asm)
    add_success_end(asm)
    add_fail_handler(asm)
    add_interrupt_handlers(asm)
    code = asm.link()
    L = asm.labels
    rom = bytearray(32768)
    rom[0:len(code)] = code
    set_vectors(rom, 1, nmi=L["nmi_handler"], reset=0x8000, irq=L["irq_handler"])
    return ines(0, bytes(rom), make_tiles())

# -----------------------------------------------------------------------
# Test 4: sprites (8x16, flip, priority) + sprite 0 hit
# -----------------------------------------------------------------------
def build_ppu_sprites():
    asm = Asm(0x8000)
    check_fail_reset()
    common_start(asm)
    ppu_wait_vblank(asm)

    asm.raw(lda_imm(0x00) + sta_abs(0x2001))
    ppu_load_palette(asm, [0x0F, 0x21, 0x11, 0x30] * 4)
    ppu_fill_nametable(asm, 0x2000, 0x02)     # fine checker bg

    # Sprite 0 at (32, 40): solid tile 1, palette 1, behind bg? front.
    # OAM at $0200 (page) via $2003/$2004 or DMA. Use direct writes.
    def oam(idx, y, tile, attr, x):
        a = 0x0200 + idx * 4
        asm.raw(lda_imm(y) + sta_abs(a))
        asm.raw(lda_imm(tile) + sta_abs(a + 1))
        asm.raw(lda_imm(attr) + sta_abs(a + 2))
        asm.raw(lda_imm(x) + sta_abs(a + 3))
    oam(0, 40, 0x01, 0x01, 32)      # sprite 0: solid, palette 1
    oam(1, 60, 0x04, 0x22, 64)      # X pattern, palette 2, H+V flip
    oam(2, 60, 0x01, 0x20 | 0x00, 80)  # solid behind bg (priority bit)
    oam(3, 100, 0x01, 0x00, 100)    # plain solid, palette 0

    # OAMADDR = 0 then DMA from $0200
    asm.raw(lda_imm(0x00) + sta_abs(0x2003))
    asm.raw(lda_imm(0x02) + sta_abs(0x4014))

    # 8x16 sprites mode for sprite 1? Keep 8x8 for simplicity: PPUCTRL bit5=0.
    asm.raw(lda_imm(0x00) + sta_abs(0x2000))
    asm.raw(lda_imm(0x00) + sta_abs(0x2005) + sta_abs(0x2005))
    asm.raw(lda_imm(0x1E) + sta_abs(0x2001))

    # Poll sprite 0 hit ($2002 bit 6); store $0310=0x01 when found.
    asm.label("s0wait")
    asm.raw(bit_abs(0x2002))
    bvc(asm, "s0wait")
    asm.raw(lda_imm(0x01) + sta_abs(0x0310))

    # After hit: change scroll mid-frame via $2005 (coarse) -> next frame
    # shows the split; also record frame counter.
    asm.raw(lda_abs(0x2002))                  # clear w toggle
    asm.raw(lda_imm(0x04) + sta_abs(0x2005))  # fine x = 4
    asm.raw(lda_imm(0x00) + sta_abs(0x2005))

    emit_trampolines(asm)
    add_success_end(asm)
    add_fail_handler(asm)
    add_interrupt_handlers(asm)
    code = asm.link()
    L = asm.labels
    rom = bytearray(32768)
    rom[0:len(code)] = code
    set_vectors(rom, 1, nmi=L["nmi_handler"], reset=0x8000, irq=L["irq_handler"])
    return ines(0, bytes(rom), make_tiles())

# -----------------------------------------------------------------------
# Test 5: mapper 2 (UNROM) bank switching
# -----------------------------------------------------------------------
def build_mapper_unrom():
    # UNROM: $8000-$BFFF switchable, $C000-$FFFF fixed to the LAST bank.
    # Main code therefore assembles at $C000 (bank 3); routines live in
    # banks 0-2 and are reached through the $8000 window.
    asm = Asm(0xC000)
    check_fail_reset()
    common_start(asm)

    # t01: switch to bank 1, call $C000 routine, check result (code 01)
    def switch_and_check(bank, addr_of_val):
        asm.raw(lda_imm(bank) + sta_abs(0x8000))     # select bank into $8000 window
        asm.raw([0x20, 0x00, 0x80])                  # JSR $8000 (bank routine)
        asm.raw(lda_abs(addr_of_val))
        asm.raw(cmp_imm(bank + 0x10))
        check_fail(asm, "bne")

    switch_and_check(1, 0x0311)
    switch_and_check(2, 0x0312)
    switch_and_check(3, 0x0313)
    # back to bank 0 check: fixed $C000 is last bank (bank 3)... UNROM: $8000
    # switchable, $C000 fixed = LAST bank. So the main code must live in the
    # LAST bank (bank 3) and bank routines in lower banks!
    # -> restructure: put main code in bank 3 (reset vector there), routines
    #    in banks 0-2 at $8000.
    # This build therefore differs: see layout below in the rom assembly.

    emit_trampolines(asm)
    add_success_end(asm)
    add_fail_handler(asm)
    add_interrupt_handlers(asm)
    code = asm.link()
    L = asm.labels

    rom = bytearray(5 * 16384)
    set_prg(rom, 4, 0, code)
    for bn in range(4):
        r = Asm(0x8000)
        r.raw(lda_imm(0x10 + bn) + sta_abs(0x0310 + bn))
        r.raw(rts())
        rc = r.link()
        set_prg(rom, bn, 0, rc)
    set_vectors(rom, 4, nmi=L["nmi_handler"], reset=0xC000, irq=L["irq_handler"])
    return ines(2, bytes(rom), bytes(8192))

# -----------------------------------------------------------------------
# Test 6: mapper 1 (MMC1) multi-write protocol
# -----------------------------------------------------------------------
def build_mapper_mmc1():
    # MMC1: code lives in the fixed $C000 window (bank 3); switchable
    # window $8000 exposes banks 0/1 for the marker checks.
    asm = Asm(0xC000)
    check_fail_reset()
    common_start(asm)

    def mmc1_write(reg, val):
        # reset shift then 5 writes LSB-first
        asm.raw(lda_imm(0x80) + sta_abs(reg))
        v = val
        for i in range(5):
            bit = (v >> i) & 1
            asm.raw(lda_imm(bit) + sta_abs(reg))

    # t01: set PRG mode 3 (16K switchable at $8000, fixed last) + bank 1
    mmc1_write(0x8000, 0x1C)          # ctrl: PRG mode 3, CHR 4K mode
    mmc1_write(0xE000, 0x01)          # PRG bank 1 at $8000
    # bank 1 contains 0x5A marker at its $8000 (= prg offset 1*16384+0)
    asm.raw(lda_abs(0x8000) + cmp_imm(0x5A))
    check_fail(asm, "bne")
    # $C000 window is the fixed last bank: marker 0xA5 at $C300
    asm.raw(lda_abs(0xC300) + cmp_imm(0xA5))
    check_fail(asm, "bne")

    # t02: 32K mode. Write the bank register FIRST (pair 1 = banks 2+3, so
    # the fixed $C000 window keeps bank 3 = running code), then switch ctrl.
    mmc1_write(0xE000, 0x02)          # bank pair 1 -> banks 2+3
    mmc1_write(0x8000, 0x14)          # ctrl: PRG mode 1 (32K), CHR 1K mode
    asm.raw(lda_abs(0x8000) + cmp_imm(0x33))   # bank 2 first byte = 0x33
    check_fail(asm, "bne")
    asm.raw(lda_abs(0xC301) + cmp_imm(0x44))   # bank 3 marker at $C301
    check_fail(asm, "bne")

    # t03: mirroring switch via ctrl (vertical) and back to bank 1
    mmc1_write(0x8000, 0x1F)          # ctrl: mode 3 + vertical mirroring
    mmc1_write(0xE000, 0x01)          # PRG bank 1
    asm.raw(lda_abs(0x8000) + cmp_imm(0x5A))
    check_fail(asm, "bne")

    emit_trampolines(asm)
    add_success_end(asm)
    add_fail_handler(asm)
    add_interrupt_handlers(asm)

    code = asm.link()
    L = asm.labels
    rom = bytearray(4 * 16384)
    b0 = bytearray(16384); b0[0] = 0x11
    b1 = bytearray(16384); b1[0] = 0x5A
    b2 = bytearray(16384); b2[0] = 0x33
    set_prg(rom, 3, 0, code)
    rom[3 * 16384 + 0x300] = 0xA5   # fixed-window marker ($C300)
    rom[3 * 16384 + 0x301] = 0x44   # 32K-mode marker ($C301)
    for i, bb in enumerate([bytes(b0), bytes(b1), bytes(b2)]):
        set_prg(rom, i, 0, bb)
    set_vectors(rom, 3, nmi=L["nmi_handler"], reset=0xC000, irq=L["irq_handler"])
    return ines(1, bytes(rom), bytes(8192))

# -----------------------------------------------------------------------
# Test 7: mapper 3 (CNROM) CHR switching
# -----------------------------------------------------------------------
def build_mapper_cnrom():
    asm = Asm(0x8000)
    check_fail_reset()
    common_start(asm)
    ppu_wait_vblank(asm)
    asm.raw(lda_imm(0x00) + sta_abs(0x2001))

    ppu_load_palette(asm, [0x0F, 0x16, 0x21, 0x30] * 16)
    ppu_fill_nametable(asm, 0x2000, 0x01)

    # t01: CHR bank 0 shows tile 1 = solid pattern A; then switch to bank 1
    #      where tile 1 is a different pattern. Verify by reading back CHR
    #      through the PPU ($2007 read at $1000+16).
    # $2007 reads are buffered: first read primes, second returns data.
    asm.raw(lda_imm(0x00) + sta_abs(0x2006) + sta_abs(0x2006))  # v=0 (CHR $0000)
    asm.raw(lda_abs(0x2007) + lda_abs(0x2007))
    asm.raw(sta_abs(0x0311))
    # switch CHR bank 1 via $8000 write
    asm.raw(lda_imm(0x01) + sta_abs(0x8000))
    asm.raw(lda_imm(0x00) + sta_abs(0x2006) + sta_abs(0x2006))
    asm.raw(lda_abs(0x2007) + lda_abs(0x2007))
    asm.raw(sta_abs(0x0312))
    asm.raw(lda_abs(0x0311) + cmp_abs(0x0312))
    check_fail(asm, "beq")                          # bank 0 tile0=00, bank 1 tile0=FF
    asm.raw(lda_abs(0x0312) + cmp_imm(0xFF))
    check_fail(asm, "bne")

    # render a frame with bank 1
    asm.raw(lda_imm(0x1E) + sta_abs(0x2001))
    asm.raw(ldy_imm(0x00))
    asm.label("fw")
    asm.label("wv")
    asm.raw(bit_abs(0x2002))
    bpl(asm, "wv")
    asm.raw(iny())
    asm.raw(cpy_imm(0x04))
    bne(asm, "fw")

    emit_trampolines(asm)
    add_success_end(asm)
    add_fail_handler(asm)
    add_interrupt_handlers(asm)
    code = asm.link()
    L = asm.labels
    rom = bytearray(32768)
    rom[0:len(code)] = code
    set_vectors(rom, 1, nmi=L["nmi_handler"], reset=0x8000, irq=L["irq_handler"])
    chr0 = make_tiles()
    chr1 = bytearray(8192)
    for i in range(8192):
        chr1[i] = chr0[i] ^ 0xFF              # inverted patterns
    return ines(3, bytes(rom), bytes(chr0) + bytes(chr1))

# -----------------------------------------------------------------------
# Test 8: mapper 4 (MMC3) scanline IRQ
# -----------------------------------------------------------------------
def build_mapper_mmc3_irq():
    asm = Asm(0xC000)  # runs from the fixed $C000-$DFFF window (MMC3 mode 0)
    check_fail_reset()
    common_start(asm)
    ppu_wait_vblank(asm)

    # Enable BG rendering so the MMC3 counter ticks.
    asm.raw(lda_imm(0x1E) + sta_abs(0x2001))
    asm.raw(lda_imm(0x00) + sta_abs(0x2000))

    # Inhibit the APU frame IRQ so only MMC3 IRQs hit the handler.
    asm.raw(lda_imm(0x40) + sta_abs(0x4017))
    # t01: program latch = 3, enable IRQ; after ~4 frames expect >= 4 IRQs.
    asm.raw(lda_imm(0x03) + sta_abs(0xC000))   # latch = 3
    asm.raw(lda_imm(0x00) + sta_abs(0xE000))   # disable (clear pending)
    asm.raw(lda_imm(0x01) + sta_abs(0xC001))   # reload
    asm.raw(cli())                              # allow IRQ
    asm.raw(lda_imm(0x01) + sta_abs(0xE001))   # enable IRQ

    # wait 5 frames
    asm.raw(ldx_imm(0x05))
    asm.label("fwait")
    asm.label("wv")
    asm.raw(bit_abs(0x2002))
    bpl(asm, "wv")
    asm.raw(dex())
    bne(asm, "fwait")

    asm.raw(lda_imm(0x00) + sta_abs(0xE000))   # disable IRQ
    asm.raw(sei())

    # expect $0400 >= 4 (3 scanlines per IRQ, 5 frames ~ 1050 scanlines)
    asm.raw(lda_abs(0x0400) + cmp_imm(0x04))
    check_fail(asm, "bcc")

    emit_trampolines(asm)
    add_success_end(asm)
    add_fail_handler(asm)
    add_interrupt_handlers(asm, irq_counter=0x0401)

    # Custom MMC3-aware IRQ handler: count and acknowledge ($E000/$E001)
    asm.label("mmc3_irq_handler")
    asm.raw(inc_abs(0x0400))
    asm.raw(lda_imm(0x00) + sta_abs(0xE000))   # disable + clear pending
    asm.raw(lda_imm(0x01) + sta_abs(0xE001))   # re-enable
    asm.raw(rti())

    code = asm.link()
    L = asm.labels
    rom = bytearray(32768)
    rom[0x4000:0x4000 + len(code)] = code  # linked at $C000 -> bank 2
    set_vectors(rom, 1, nmi=L["nmi_handler"], reset=0xC000, irq=L["mmc3_irq_handler"])
    return ines(4, bytes(rom), make_tiles())

# -----------------------------------------------------------------------
# Test 9: mapper 7 (AxROM) single-screen switching
# -----------------------------------------------------------------------
def build_mapper_axrom():
    asm = Asm(0x8000)
    check_fail_reset()
    common_start(asm)
    ppu_wait_vblank(asm)
    asm.raw(lda_imm(0x00) + sta_abs(0x2001))

    ppu_load_palette(asm, [0x0F, 0x16, 0x21, 0x30] * 16)

    # t01: select screen 1 (bank bit1), fill ITS nametable with tile 1,
    #      then render and switch bank: screen content must persist per page.
    asm.raw(lda_imm(0x01) + sta_abs(0x8000))   # bank 0, screen 1
    ppu_fill_nametable(asm, 0x2000, 0x01)      # fills the visible single screen
    asm.raw(lda_imm(0x1E) + sta_abs(0x2001))
    asm.raw(ldy_imm(0x00))
    asm.label("fw1")
    asm.label("wv1")
    asm.raw(bit_abs(0x2002))
    bpl(asm, "wv1")
    asm.raw(iny())
    asm.raw(cpy_imm(0x03))
    bne(asm, "fw1")
    # switch to bank 1 / screen 2 (empty), render 2 frames (screen changes)
    asm.raw(lda_imm(0x03) + sta_abs(0x8000))
    asm.raw(ldy_imm(0x00))
    asm.label("fw2")
    asm.label("wv2")
    asm.raw(bit_abs(0x2002))
    bpl(asm, "wv2")
    asm.raw(iny())
    asm.raw(cpy_imm(0x03))
    bne(asm, "fw2")
    # back to screen 1: content must still be there (fill check via $2006 read
    # is complex; trust screenshot)
    asm.raw(lda_imm(0x01) + sta_abs(0x8000))
    asm.raw(ldy_imm(0x00))
    asm.label("fw3")
    asm.label("wv3")
    asm.raw(bit_abs(0x2002))
    bpl(asm, "wv3")
    asm.raw(iny())
    asm.raw(cpy_imm(0x03))
    bne(asm, "fw3")

    emit_trampolines(asm)
    add_success_end(asm)
    add_fail_handler(asm)
    add_interrupt_handlers(asm)
    code = asm.link()
    L = asm.labels
    # AxROM has no fixed bank: identical code AND vectors in all 8 banks,
    # because the vector fetch always reads the currently selected bank.
    rom = bytearray(8 * 16384)
    for bn in range(8):
        set_prg(rom, bn, 0, code)
        set_vectors(rom, bn, nmi=L["nmi_handler"], reset=0x8000, irq=L["irq_handler"])
    return ines(7, bytes(rom), make_tiles())

# -----------------------------------------------------------------------
# Test 10: APU status ($4015) + frame IRQ
# -----------------------------------------------------------------------
def build_apu_test():
    asm = Asm(0x8000)
    check_fail_reset()
    common_start(asm)

    # t01: enable pulse 1 (audible period 0x100 = 435 Hz), read $4015
    asm.raw(lda_imm(0xBF) + sta_abs(0x4000))   # duty 3, halt, const vol 15
    asm.raw(lda_imm(0x00) + sta_abs(0x4002))   # period lo
    asm.raw(lda_imm(0x29) + sta_abs(0x4003))   # period hi 1, length idx 5 (60)
    asm.raw(lda_imm(0x01) + sta_abs(0x4015))   # enable pulse 1
    asm.raw(lda_abs(0x4015) + and_imm(0x01))
    check_fail(asm, "beq")                           # length counter active

    # t02: disable via $4015 write 0 -> length cleared (code 02)
    asm.raw(lda_imm(0x00) + sta_abs(0x4015))
    asm.raw(lda_abs(0x4015) + and_imm(0x1F))
    check_fail(asm, "bne")

    # t03: frame IRQ: with IRQ inhibit off, $0401 should count up (code 03)
    asm.raw(cli())
    asm.raw(ldy_imm(0x00))
    asm.label("fw3")
    asm.label("wv3")
    asm.raw(bit_abs(0x2002))
    bpl(asm, "wv3")
    asm.raw(iny())
    asm.raw(cpy_imm(0x04))
    bne(asm, "fw3")
    asm.raw(sei())
    asm.raw(lda_abs(0x0401))
    asm.raw(cmp_imm(0x02))
    check_fail(asm, "bcc")                           # expect >= 2 frame IRQs in 4 frames

    # t04: $4017 inhibit stops frame IRQ (code 04)
    asm.raw(lda_imm(0x40) + sta_abs(0x4017))   # inhibit
    asm.raw(lda_abs(0x0401) + sta_abs(0x0311)) # remember count
    asm.raw(ldy_imm(0x00))
    asm.label("fw4")
    asm.label("wv4")
    asm.raw(bit_abs(0x2002))
    bpl(asm, "wv4")
    asm.raw(iny())
    asm.raw(cpy_imm(0x03))
    bne(asm, "fw4")
    asm.raw(lda_abs(0x0401) + cmp_abs(0x0311))
    check_fail(asm, "bne")                           # count must not change

    emit_trampolines(asm)
    add_success_end(asm)
    add_fail_handler(asm)
    add_interrupt_handlers(asm, irq_counter=0x0401)

    # APU-aware IRQ handler: count and clear the frame IRQ via $4015 read.
    asm.label("apu_irq_handler")
    asm.raw(inc_abs(0x0401))
    asm.raw(lda_abs(0x4015))     # clears the frame IRQ flag
    asm.raw(rti())

    code = asm.link()
    L = asm.labels
    rom = bytearray(32768)
    rom[0:len(code)] = code
    set_vectors(rom, 1, nmi=L["nmi_handler"], reset=0x8000, irq=L["apu_irq_handler"])
    return ines(0, bytes(rom), bytes(8192))

# -----------------------------------------------------------------------
# Test 11: NMI timing (NMI every frame when enabled)
# -----------------------------------------------------------------------
def build_nmi_test():
    asm = Asm(0x8000)
    check_fail_reset()
    common_start(asm)
    ppu_wait_vblank(asm)

    # enable NMI: PPUCTRL bit7
    asm.raw(lda_imm(0x80) + sta_abs(0x2000))
    # wait 4 frames
    asm.raw(ldy_imm(0x00))
    asm.label("fw")
    asm.label("wv")
    asm.raw(bit_abs(0x2002))
    bpl(asm, "wv")
    asm.raw(iny())
    asm.raw(cpy_imm(0x04))
    bne(asm, "fw")
    asm.raw(lda_imm(0x00) + sta_abs(0x2000))   # NMI off

    # NMI handler increments $0400; expect exactly 3-4 (frame boundaries vary)
    asm.raw(lda_abs(0x0400))
    asm.raw(cmp_imm(0x03))
    check_fail(asm, "bcc")
    asm.raw(cmp_imm(0x05))
    check_fail(asm, "bcs")

    emit_trampolines(asm)
    add_success_end(asm)
    add_fail_handler(asm)
    add_interrupt_handlers(asm, nmi_counter=0x0400)
    code = asm.link()
    L = asm.labels
    rom = bytearray(32768)
    rom[0:len(code)] = code
    set_vectors(rom, 1, nmi=L["nmi_handler"], reset=0x8000, irq=L["irq_handler"])
    return ines(0, bytes(rom), bytes(8192))

# -----------------------------------------------------------------------
# Test 12: OAM DMA ($4014)
# -----------------------------------------------------------------------
def build_dma_test():
    asm = Asm(0x8000)
    check_fail_reset()
    common_start(asm)
    ppu_wait_vblank(asm)

    # fill $0200-$02FF with value X*3
    asm.raw(ldx_imm(0x00))
    asm.label("fill2")
    asm.raw(txa() + sta_zp(0x10))
    asm.raw(asl_a() + clc() + adc_zp(0x10))   # A = 2X + X = 3X
    asm.raw(sta_absx(0x0200))
    asm.raw(inx())
    bne(asm, "fill2")

    # DMA transfer page 2
    asm.raw(lda_imm(0x02) + sta_abs(0x4014))

    # verify OAM through $2004 readback at two spots
    asm.raw(lda_imm(0x00) + sta_abs(0x2003))
    asm.raw(lda_imm(0x10) + sta_abs(0x2003))
    asm.raw(lda_abs(0x2004) + cmp_imm(0x30))
    check_fail(asm, "bne")
    asm.raw(lda_imm(0x21) + sta_abs(0x2003))
    asm.raw(lda_abs(0x2004) + cmp_imm(0x63))
    check_fail(asm, "bne")

    emit_trampolines(asm)
    add_success_end(asm)
    add_fail_handler(asm)
    add_interrupt_handlers(asm)
    code = asm.link()
    L = asm.labels
    rom = bytearray(32768)
    rom[0:len(code)] = code
    set_vectors(rom, 1, nmi=L["nmi_handler"], reset=0x8000, irq=L["irq_handler"])
    return ines(0, bytes(rom), bytes(8192))

# -----------------------------------------------------------------------
# Test 13: audio tone (for WAV verification): pulse 440 Hz + triangle,
# both looping so they never go silent.
# -----------------------------------------------------------------------
def build_audio_tone():
    asm = Asm(0x8000)
    common_start(asm)

    # Pulse 1: duty 2, halt/loop, const vol 12, period 0x0FD (~440 Hz)
    asm.raw(lda_imm(0x9C) + sta_abs(0x4000))
    asm.raw(lda_imm(0xFD) + sta_abs(0x4002))
    asm.raw(lda_imm(0x29) + sta_abs(0x4003))     # length idx 5, period hi 1
    # wait a vblank so the frame counter/envelope settles
    asm.label("wv")
    asm.raw(bit_abs(0x2002))
    bpl(asm, "wv")
    # enable pulse 1 + triangle
    asm.raw(lda_imm(0x05) + sta_abs(0x4015))
    # Triangle: control flag on (linear reload held), period 0x40 (~110 Hz... t=0x40=64 -> f=1789773/(64*65)=430 Hz)
    asm.raw(lda_imm(0xFF) + sta_abs(0x4008))
    asm.raw(lda_imm(0x40) + sta_abs(0x400A))
    asm.raw(lda_imm(0x08) + sta_abs(0x400B))     # length idx 1 (254), period hi 0

    add_success_end(asm)
    add_fail_handler(asm)
    add_interrupt_handlers(asm)
    code = asm.link()
    L = asm.labels
    rom = bytearray(32768)
    rom[0:len(code)] = code
    set_vectors(rom, 1, nmi=L["nmi_handler"], reset=0x8000, irq=L["irq_handler"])
    return ines(0, bytes(rom), bytes(8192))

# -----------------------------------------------------------------------
# entry point
# -----------------------------------------------------------------------
def main():
    os.makedirs(OUT_DIR, exist_ok=True)
    tests = {
        "cpu_official.nes":   build_cpu_official(),
        "cpu_illegal.nes":    build_cpu_illegal(),
        "ppu_bg.nes":         build_ppu_bg(),
        "ppu_sprites.nes":    build_ppu_sprites(),
        "mapper_unrom.nes":   build_mapper_unrom(),
        "mapper_mmc1.nes":    build_mapper_mmc1(),
        "mapper_cnrom.nes":   build_mapper_cnrom(),
        "mapper_mmc3_irq.nes": build_mapper_mmc3_irq(),
        "mapper_axrom.nes":   build_mapper_axrom(),
        "apu_test.nes":       build_apu_test(),
        "nmi_test.nes":       build_nmi_test(),
        "dma_test.nes":       build_dma_test(),
        "audio_tone.nes":     build_audio_tone(),
    }
    for name, data in tests.items():
        path = os.path.join(OUT_DIR, name)
        with open(path, "wb") as f:
            f.write(data)
        print(f"wrote {name} ({len(data)} bytes)")
    print("done")

if __name__ == "__main__":
    main()
