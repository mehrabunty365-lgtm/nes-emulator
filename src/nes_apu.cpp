// nes_apu.cpp — 2A03 APU implementation.
// SPDX-License-Identifier: MIT
#include "nes_apu.h"
#include "nes_bus.h"
#include "nes_cart.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace nes {

// Length counter reload values (nesdev length table).
const std::array<u16, 32>& APU::length_table() {
    static const std::array<u16, 32> T = {
        10, 254, 20, 2, 40, 4, 80, 6, 160, 8, 60, 10, 14, 12, 26, 14,
        12, 16, 24, 18, 48, 20, 96, 22, 192, 24, 72, 26, 16, 28, 32, 30 };
    return T;
}
const std::array<u16, 16>& APU::noise_table() {
    static const std::array<u16, 16> T = {
        4, 8, 16, 32, 64, 96, 128, 160, 202, 254, 380, 508, 762, 1016, 2034, 4068 };
    return T;
}
const std::array<u16, 16>& APU::dmc_table() {
    static const std::array<u16, 16> T = {
        428, 380, 340, 320, 286, 254, 226, 214, 190, 160, 142, 128, 106, 84, 72, 54 };
    return T;
}

// Duty waveform sequences (nesdev).
static const u8 DUTY[4][8] = {
    {0,1,0,0,0,0,0,0},
    {0,1,1,0,0,0,0,0},
    {0,1,1,1,1,0,0,0},
    {0,0,1,1,0,0,0,0},
};

float APU::Pulse::output() const {
    if (!enabled || length == 0 || mute_sweep) return 0;
    u8 duty = (regs[0] >> 6) & 3;
    u8 vol = (regs[0] & 0x10) ? u8(regs[0] & 0x0F) : envelope_volume;
    return float(DUTY[duty][sequencer_pos]) * vol;
}

APU::APU(Bus& bus) : m_bus(bus) { power_up(); }

void APU::power_up() {
    m_p1 = Pulse{}; m_p2 = Pulse{};
    m_tri = Triangle{}; m_noise = Noise{}; m_dmc = DMC{};
    m_p1.length = m_p2.length = 0;
    m_noise.length = m_tri.length = 0;
    m_noise.shift = 1;
    m_frame_cycle = 0;
    m_frame_ctrl = 0;
    m_frame_5step = false;
    m_frame_irq_inhibit = false;
    m_frame_irq_flag = false;
    m_dmc_irq_flag = false;
    m_status_write = 0;
    m_sample_acc = 0; m_sample_sum = 0; m_sample_count = 0;
    m_hpf1_prev_in = m_hpf1_prev_out = 0;
    m_hpf2_prev_in = m_hpf2_prev_out = 0;
    sample_queue.clear();
    // Power-up APU registers read back variously; zeroes are fine.
    m_dmc.output_level = 0;
}

void APU::reset() {
    // RESET keeps registers; disables IRQ lines per nesdev (approximate).
    m_frame_irq_flag = false;
    m_dmc_irq_flag = false;
}

// -----------------------------------------------------------------------
// Envelope
// -----------------------------------------------------------------------
void APU::clock_envelope(Noise& n) {
    if (n.envelope_start) {
        n.envelope_start = false;
        n.envelope_divider = u8(n.regs[0] & 0x0F);
        n.envelope_volume = 15;
        return;
    }
    if (n.envelope_divider > 0) n.envelope_divider--;
    else {
        n.envelope_divider = u8(n.regs[0] & 0x0F);
        if (n.envelope_volume > 0) n.envelope_volume--;
        else if (n.envelope_loop) n.envelope_volume = 15;
    }
}

void APU::clock_envelope(Pulse& p) {
    if (p.envelope_start) {
        p.envelope_start = false;
        p.envelope_divider = (p.regs[0] & 0x0F);
        p.envelope_volume = 15;
        return;
    }
    if (p.envelope_divider > 0) p.envelope_divider--;
    else {
        p.envelope_divider = (p.regs[0] & 0x0F);
        if (p.envelope_volume > 0) p.envelope_volume--;
        else if (p.envelope_loop) p.envelope_volume = 15;
    }
}

// -----------------------------------------------------------------------
// Sweep
// -----------------------------------------------------------------------
u16 APU::sweep_target(const Pulse& p, int channel) const {
    u16 delta = u16(p.period >> p.sweep_shift);
    if (p.sweep_negate) {
        int one = (channel == 1) ? 1 : 0;
        int t = int(p.period) - int(delta) - one;
        return u16(t < 0 ? 0 : t);
    }
    u32 t = u32(p.period) + delta;
    return u16(t > 0x7FF ? 0x800 : t); // 0x800 marks "mute"
}

void APU::clock_sweep(Pulse& p, int channel) {
    if (p.sweep_divider > 0) p.sweep_divider--;
    else {
        p.sweep_divider = p.sweep_period;
        if (p.sweep_enable && p.sweep_shift > 0 && p.period >= 8) {
            u16 t = sweep_target(p, channel);
            if (!p.sweep_negate && t > 0x7FF) {
                p.mute_sweep = true; // target out of range: mute, don't update
            } else {
                p.period = t;
            }
        }
    }
    if (p.sweep_reload) {
        p.sweep_reload = false;
        p.sweep_divider = p.sweep_period;
    }
    p.mute_sweep = p.period < 8 || (!p.sweep_negate && sweep_target(p, channel) > 0x7FF);
}

// -----------------------------------------------------------------------
// Frame counter
// -----------------------------------------------------------------------
void APU::clock_quarter() {
    clock_envelope(m_p1);
    clock_envelope(m_p2);
    // Triangle linear counter
    if (m_tri.linear_reload_flag) {
        m_tri.linear = m_tri.linear_reload;
    } else if (m_tri.linear > 0) {
        m_tri.linear--;
    }
    if (!m_tri.linear_control) m_tri.linear_reload_flag = false;
    clock_envelope(m_noise);
}

void APU::clock_half() {
    // Length counters
    auto tick_len = [](u16& len, bool halt) {
        if (!halt && len > 0) len--;
    };
    tick_len(m_p1.length, m_p1.length_halt);
    tick_len(m_p2.length, m_p2.length_halt);
    tick_len(m_tri.length, m_tri.regs[0] & 0x80);
    tick_len(m_noise.length, m_noise.length_halt);
    clock_sweep(m_p1, 1);
    clock_sweep(m_p2, 2);
}

// -----------------------------------------------------------------------
// Channel timers
// -----------------------------------------------------------------------
void APU::clock_pulse_timer(Pulse& p) {
    if (p.timer == 0) {
        p.timer = p.period;
        p.sequencer_pos = u8((p.sequencer_pos + 1) & 7);
    } else p.timer--;
}

void APU::clock_triangle_timer() {
    bool gate = (m_tri.linear > 0) && (m_tri.length > 0);
    if (m_tri.timer == 0) {
        m_tri.timer = m_tri.period;
        if (gate) m_tri.sequencer_pos = u8((m_tri.sequencer_pos + 1) & 31);
    } else m_tri.timer--;
}

void APU::clock_noise_timer() {
    if (m_noise.timer == 0) {
        m_noise.timer = m_noise.period;
        u16 bit = u16((m_noise.shift & 1) ^ ((m_noise.shift >> ((m_noise.regs[2] & 0x80) ? 6 : 1)) & 1));
        m_noise.shift = u16((m_noise.shift >> 1) | (bit << 14));
    } else m_noise.timer--;
}

void APU::clock_dmc_timer() {
    if (m_dmc.timer > 0) { m_dmc.timer--; return; }
    m_dmc.timer = m_dmc.period;

    // Memory reader: refill the sample buffer when empty.
    if (m_dmc.buffer_empty) {
        if (m_dmc.bytes_remaining == 0 && m_dmc.loop) {
            m_dmc.address_counter = u16(0x8000 + m_dmc.regs[2] * 0x40);
            m_dmc.bytes_remaining = u16(m_dmc.regs[3] * 16 + 1);
        }
        if (m_dmc.bytes_remaining > 0) {
            // Simplified: fetch directly from the bus (hardware buffers
            // 8 bytes and steals 1-4 CPU cycles per fetch).
            u16 addr = m_dmc.address_counter;
            m_dmc.sample_buffer = m_bus.dmc_read(addr);
            m_dmc.address_counter = u16(addr == 0xFFFF ? 0x8000 : addr + 1);
            m_dmc.bytes_remaining--;
            m_dmc.buffer_empty = false;
            m_dmc.shift = m_dmc.sample_buffer;
            m_dmc.bits_left = 8;
            m_dmc.silence = false;
        } else {
            m_dmc.silence = true;
            if (m_dmc.irq_enabled) m_dmc_irq_flag = true;
        }
    }

    // Output unit: play one bit per timer tick (level moves by 2).
    if (!m_dmc.buffer_empty) {
        u8 bit = m_dmc.shift & 1;
        m_dmc.shift >>= 1;
        m_dmc.bits_left--;
        if (bit) { if (m_dmc.output_level < 126) m_dmc.output_level += 2; }
        else     { if (m_dmc.output_level > 1)   m_dmc.output_level -= 2; }
        if (m_dmc.bits_left == 0) m_dmc.buffer_empty = true;
    }
}

// -----------------------------------------------------------------------
// Main tick: one CPU cycle
// -----------------------------------------------------------------------
void APU::tick() {
    // Channel timers: pulse/triangle every 2 CPU cycles.
    m_timer_phase ^= 1;
    if (m_timer_phase == 0) {
        clock_pulse_timer(m_p1);
        clock_pulse_timer(m_p2);
        clock_triangle_timer();
    }
    clock_noise_timer();
    clock_dmc_timer();

    // Frame counter
    m_frame_cycle++;
    if (!m_frame_5step) {
        switch (m_frame_cycle) {
            case 7457: case 22371:
                clock_quarter(); break;
            case 14913:
                clock_quarter(); clock_half(); break;
            case 29829:
                clock_quarter(); clock_half();
                if (!m_frame_irq_inhibit) {
                    m_frame_irq_flag = true;
                    if (getenv("NES_IRQ_DEBUG"))
                        fprintf(stderr, "frame IRQ flag set: cyc=%llu\n",
                                (unsigned long long)m_frame_cycle);
                }
                break;
            case 29830:
                m_frame_cycle = 0;
                if (!m_frame_irq_inhibit) m_frame_irq_flag = true;
                break;
        }
    } else {
        switch (m_frame_cycle) {
            case 7457: case 22371:
                clock_quarter(); break;
            case 14913:
                clock_quarter(); clock_half(); break;
            case 37282:
                m_frame_cycle = 0;
                break;
        }
    }

    // Output sample accumulation (48 kHz via averaging).
    m_sample_sum += mix();
    m_sample_count += 1;
    m_sample_acc += 1.0;
    if (m_sample_acc >= CPU_HZ / SAMPLE_RATE) {
        m_sample_acc -= CPU_HZ / SAMPLE_RATE;
        float s = float(m_sample_sum / m_sample_count);
        m_sample_sum = 0; m_sample_count = 0;
        // Two hardware high-pass filters (~90 Hz DC blocker, 440 Hz eq).
        constexpr double FS = SAMPLE_RATE;
        auto hpf = [](double in, double& pin, double& pout, double fc) {
            double a = std::exp(-2.0 * M_PI * fc / FS);
            double out = in - pin + a * pout;
            pin = in; pout = out;
            return out;
        };
        double v1 = hpf(s, m_hpf1_prev_in, m_hpf1_prev_out, 90.0);
        double v2 = hpf(v1, m_hpf2_prev_in, m_hpf2_prev_out, 440.0);
        float clamped = float(v2);
        if (clamped > 1) clamped = 1;
        if (clamped < -1) clamped = -1;
        push_sample(clamped);
    }
}

void APU::push_sample(float v) {
    // Guard against unbounded growth if the frontend stops draining.
    if (sample_queue.size() > SAMPLE_RATE * 4) sample_queue.clear();
    sample_queue.push_back(v);
}

// -----------------------------------------------------------------------
// Mixer
// -----------------------------------------------------------------------
float APU::mix() const {
    float p1 = m_p1.output();
    float p2 = m_p2.output();
    float pulse_sum = p1 + p2;
    float pulse_out = 0;
    if (pulse_sum > 0)
        pulse_out = float(95.88 / (8128.0 / pulse_sum + 100.0));

    float tri = m_tri.sequencer_pos < 16 ? float(15 - m_tri.sequencer_pos)
                                          : float(m_tri.sequencer_pos - 16);
    if (m_tri.length == 0 || m_tri.linear == 0 || !m_tri.enabled) tri = 0;
    float noise_out = 0;
    if (m_noise.enabled && m_noise.length > 0 && !(m_noise.shift & 1)) {
        noise_out = (m_noise.regs[0] & 0x10) ? float(m_noise.regs[0] & 0x0F)
                                             : float(m_noise.envelope_volume);
    }
    float d = m_dmc.silence ? 0.0f : float(m_dmc.output_level);

    int idx = int(3 * tri + 2 * noise_out + d);
    float tnd_out = 0;
    if (idx > 0) tnd_out = float(163.67 / (24329.0 / idx + 100.0));
    return pulse_out + tnd_out;
}

// -----------------------------------------------------------------------
// CPU register interface
// -----------------------------------------------------------------------
u8 APU::cpu_read(u16 addr) {
    addr &= 0x1F;
    if (addr == 0x15) {
        u8 v = 0;
        if (m_p1.length > 0 && m_p1.enabled) v |= 1;
        if (m_p2.length > 0 && m_p2.enabled) v |= 2;
        if (m_tri.length > 0 && m_tri.enabled) v |= 4;
        if (m_noise.length > 0 && m_noise.enabled) v |= 8;
        if (m_dmc.bytes_remaining > 0) v |= 16;
        if (m_frame_irq_flag) v |= 0x40;
        if (m_dmc_irq_flag) v |= 0x80;
        m_frame_irq_flag = false; // reading clears frame IRQ
        return v;
    }
    return 0;
}

void APU::cpu_write(u16 addr, u8 v) {
    addr &= 0x1F;
    if (addr < 0x14) {
        switch (addr / 4) {
            case 0: { // pulse 1
                u8 r = addr & 3;
                m_p1.regs[r] = v;
                if (r == 0) {
                    m_p1.length_halt = (v & 0x20) != 0;
                    m_p1.envelope_loop = (v & 0x20) != 0;
                    m_p1.envelope_disable = (v & 0x10) != 0;
                    m_p1.envelope_start = true;
                } else if (r == 1) {
                    m_p1.sweep_enable = (v & 0x80) != 0;
                    m_p1.sweep_period = u8(((v >> 4) & 7) + 1);
                    m_p1.sweep_negate = (v & 0x08) != 0;
                    m_p1.sweep_shift = v & 7;
                    m_p1.sweep_reload = true;
                } else if (r == 2) {
                    m_p1.period = u16((m_p1.period & 0x0700) | v);
                } else {
                    m_p1.period = u16((m_p1.period & 0x00FF) | ((v & 7) << 8));
                    m_p1.length = length_table()[(v >> 3) & 0x1F];
                    m_p1.sequencer_pos = 0;
                    m_p1.envelope_start = true;
                }
                break;
            }
            case 1: { // pulse 2
                u8 r = addr & 3;
                m_p2.regs[r] = v;
                if (r == 0) {
                    m_p2.length_halt = (v & 0x20) != 0;
                    m_p2.envelope_loop = (v & 0x20) != 0;
                    m_p2.envelope_disable = (v & 0x10) != 0;
                    m_p2.envelope_start = true;
                } else if (r == 1) {
                    m_p2.sweep_enable = (v & 0x80) != 0;
                    m_p2.sweep_period = u8(((v >> 4) & 7) + 1);
                    m_p2.sweep_negate = (v & 0x08) != 0;
                    m_p2.sweep_shift = v & 7;
                    m_p2.sweep_reload = true;
                } else if (r == 2) {
                    m_p2.period = u16((m_p2.period & 0x0700) | v);
                } else {
                    m_p2.period = u16((m_p2.period & 0x00FF) | ((v & 7) << 8));
                    m_p2.length = length_table()[(v >> 3) & 0x1F];
                    m_p2.sequencer_pos = 0;
                    m_p2.envelope_start = true;
                }
                break;
            }
            case 2: { // triangle
                u8 r = addr & 3;
                m_tri.regs[r] = v;
                if (r == 0) {
                    m_tri.linear_control = (v & 0x80) != 0;
                    m_tri.linear_reload = v & 0x7F;
                } else if (r == 2) {
                    m_tri.period = u16((m_tri.period & 0x0700) | v);
                } else if (r == 3) {
                    m_tri.period = u16((m_tri.period & 0x00FF) | ((v & 7) << 8));
                    m_tri.length = length_table()[(v >> 3) & 0x1F];
                    m_tri.linear_reload_flag = true;
                }
                break;
            }
            case 3: { // noise
                u8 r = addr & 3;
                m_noise.regs[r] = v;
                if (r == 0) {
                    m_noise.length_halt = (v & 0x20) != 0;
                    m_noise.envelope_loop = (v & 0x20) != 0;
                    m_noise.envelope_disable = (v & 0x10) != 0;
                    m_noise.envelope_start = true;
                } else if (r == 2) {
                    m_noise.period = noise_table()[v & 0x0F];
                } else if (r == 3) {
                    m_noise.length = length_table()[(v >> 3) & 0x1F];
                    m_noise.envelope_start = true;
                }
                break;
            }
        }
        return;
    }
    switch (addr) {
        case 0x15: { // status
            m_status_write = v;
            m_p1.enabled = (v & 1) != 0;  if (!m_p1.enabled) m_p1.length = 0;
            m_p2.enabled = (v & 2) != 0;  if (!m_p2.enabled) m_p2.length = 0;
            m_tri.enabled = (v & 4) != 0; if (!m_tri.enabled) m_tri.length = 0;
            m_noise.enabled = (v & 8) != 0; if (!m_noise.enabled) m_noise.length = 0;
            bool dmc_was_enabled = m_dmc.enabled;
            m_dmc.enabled = (v & 16) != 0;
            if (!m_dmc.enabled) m_dmc.bytes_remaining = 0;
            else if (m_dmc.bytes_remaining == 0) {
                m_dmc.address_counter = u16(0x8000 + m_dmc.regs[2] * 0x40);
                m_dmc.bytes_remaining = u16(m_dmc.regs[3] * 16 + 1);
            }
            if (!dmc_was_enabled && m_dmc.enabled && m_dmc.buffer_empty) {
                // start fetching on next timer tick
            }
            if (v & 0x10) m_dmc.timer = m_dmc.period;
            m_dmc_irq_flag = false;
            break;
        }
        case 0x10: { // DMC $4010
            m_dmc.regs[0] = v;
            m_dmc.irq_enabled = (v & 0x40) != 0;
            m_dmc.loop = (v & 0x10) != 0;
            m_dmc.period = dmc_table()[v & 0x0F];
            if (!m_dmc.irq_enabled) m_dmc_irq_flag = false;
            break;
        }
        case 0x11: { // DMC $4011: direct load
            m_dmc.output_level = u8(v & 0x7F);
            break;
        }
        case 0x12: { // DMC $4012 (addr)
            m_dmc.regs[2] = v;
            break;
        }
        case 0x13: { // DMC $4013 (length)
            m_dmc.regs[3] = v;
            break;
        }
        case 0x17: { // $4017 frame counter
            static bool dbg_apu = getenv("NES_APU_DEBUG") != nullptr;
            if (dbg_apu)
                fprintf(stderr, "W4017=%02X frame_cycle=%lld\n", v,
                        (long long)m_frame_cycle);
            m_frame_ctrl = v;
            m_frame_5step = (v & 0x80) != 0;
            m_frame_irq_inhibit = (v & 0x40) != 0;
            if (m_frame_irq_inhibit) m_frame_irq_flag = false;
            m_frame_cycle = 0;
            if (m_frame_5step) { clock_quarter(); clock_half(); }
            break;
        }
    }
}

// -----------------------------------------------------------------------
// Persistence
// -----------------------------------------------------------------------
void APU::serialize(Serializer& s) const {
    s.write_bytes(m_p1.regs, 4);
    s.write_u16(m_p1.timer); s.write_u16(m_p1.period);
    s.write_u8(m_p1.sequencer_pos);
    s.write_u8(m_p1.envelope_volume); s.write_u8(m_p1.envelope_divider);
    s.write_bool(m_p1.envelope_start); s.write_bool(m_p1.envelope_disable);
    s.write_bool(m_p1.envelope_loop);
    s.write_u16(m_p1.length); s.write_bool(m_p1.length_halt);
    s.write_bool(m_p1.enabled);
    s.write_bool(m_p1.sweep_enable); s.write_bool(m_p1.sweep_negate);
    s.write_u8(m_p1.sweep_period); s.write_u8(m_p1.sweep_divider);
    s.write_u8(m_p1.sweep_shift); s.write_bool(m_p1.sweep_reload);
    s.write_bool(m_p1.mute_sweep);

    s.write_bytes(m_p2.regs, 4);
    s.write_u16(m_p2.timer); s.write_u16(m_p2.period);
    s.write_u8(m_p2.sequencer_pos);
    s.write_u8(m_p2.envelope_volume); s.write_u8(m_p2.envelope_divider);
    s.write_bool(m_p2.envelope_start); s.write_bool(m_p2.envelope_disable);
    s.write_bool(m_p2.envelope_loop);
    s.write_u16(m_p2.length); s.write_bool(m_p2.length_halt);
    s.write_bool(m_p2.enabled);
    s.write_bool(m_p2.sweep_enable); s.write_bool(m_p2.sweep_negate);
    s.write_u8(m_p2.sweep_period); s.write_u8(m_p2.sweep_divider);
    s.write_u8(m_p2.sweep_shift); s.write_bool(m_p2.sweep_reload);
    s.write_bool(m_p2.mute_sweep);

    s.write_bytes(m_tri.regs, 4);
    s.write_u16(m_tri.timer); s.write_u16(m_tri.period);
    s.write_u8(m_tri.sequencer_pos);
    s.write_u8(m_tri.linear); s.write_u8(m_tri.linear_reload);
    s.write_bool(m_tri.linear_control); s.write_bool(m_tri.linear_reload_flag);
    s.write_u16(m_tri.length); s.write_bool(m_tri.enabled);

    s.write_bytes(m_noise.regs, 4);
    s.write_u16(m_noise.timer); s.write_u16(m_noise.period);
    s.write_u16(m_noise.shift);
    s.write_u8(m_noise.envelope_volume); s.write_u8(m_noise.envelope_divider);
    s.write_bool(m_noise.envelope_start); s.write_bool(m_noise.envelope_disable);
    s.write_bool(m_noise.envelope_loop);
    s.write_u16(m_noise.length); s.write_bool(m_noise.length_halt);
    s.write_bool(m_noise.enabled);

    s.write_bytes(m_dmc.regs, 4);
    s.write_u16(m_dmc.timer); s.write_u16(m_dmc.period);
    s.write_u16(m_dmc.address_counter); s.write_u16(m_dmc.bytes_remaining);
    s.write_u8(m_dmc.sample_buffer); s.write_bool(m_dmc.buffer_empty);
    s.write_u8(m_dmc.shift); s.write_u8(m_dmc.bits_left);
    s.write_u8(m_dmc.output_level); s.write_bool(m_dmc.silence);
    s.write_bool(m_dmc.enabled); s.write_bool(m_dmc.irq_enabled);
    s.write_bool(m_dmc.loop);

    s.write_u8(m_status_write);
    s.write_u8(m_frame_ctrl);
    s.write_bool(m_frame_5step); s.write_bool(m_frame_irq_inhibit);
    s.write_bool(m_frame_irq_flag); s.write_bool(m_dmc_irq_flag);
    s.write_u32(m_frame_cycle);
    s.write_i8(s8(m_timer_phase));
    s.write_f64(m_sample_acc); s.write_f64(m_sample_sum); s.write_f64(m_sample_count);
    s.write_f64(m_hpf1_prev_in); s.write_f64(m_hpf1_prev_out);
    s.write_f64(m_hpf2_prev_in); s.write_f64(m_hpf2_prev_out);
}
void APU::deserialize(Serializer& s) {
    s.read_bytes(m_p1.regs, 4);
    m_p1.timer = s.read_u16(); m_p1.period = s.read_u16();
    m_p1.sequencer_pos = s.read_u8();
    m_p1.envelope_volume = s.read_u8(); m_p1.envelope_divider = s.read_u8();
    m_p1.envelope_start = s.read_bool(); m_p1.envelope_disable = s.read_bool();
    m_p1.envelope_loop = s.read_bool();
    m_p1.length = s.read_u16(); m_p1.length_halt = s.read_bool();
    m_p1.enabled = s.read_bool();
    m_p1.sweep_enable = s.read_bool(); m_p1.sweep_negate = s.read_bool();
    m_p1.sweep_period = s.read_u8(); m_p1.sweep_divider = s.read_u8();
    m_p1.sweep_shift = s.read_u8(); m_p1.sweep_reload = s.read_bool();
    m_p1.mute_sweep = s.read_bool();

    s.read_bytes(m_p2.regs, 4);
    m_p2.timer = s.read_u16(); m_p2.period = s.read_u16();
    m_p2.sequencer_pos = s.read_u8();
    m_p2.envelope_volume = s.read_u8(); m_p2.envelope_divider = s.read_u8();
    m_p2.envelope_start = s.read_bool(); m_p2.envelope_disable = s.read_bool();
    m_p2.envelope_loop = s.read_bool();
    m_p2.length = s.read_u16(); m_p2.length_halt = s.read_bool();
    m_p2.enabled = s.read_bool();
    m_p2.sweep_enable = s.read_bool(); m_p2.sweep_negate = s.read_bool();
    m_p2.sweep_period = s.read_u8(); m_p2.sweep_divider = s.read_u8();
    m_p2.sweep_shift = s.read_u8(); m_p2.sweep_reload = s.read_bool();
    m_p2.mute_sweep = s.read_bool();

    s.read_bytes(m_tri.regs, 4);
    m_tri.timer = s.read_u16(); m_tri.period = s.read_u16();
    m_tri.sequencer_pos = s.read_u8();
    m_tri.linear = s.read_u8(); m_tri.linear_reload = s.read_u8();
    m_tri.linear_control = s.read_bool(); m_tri.linear_reload_flag = s.read_bool();
    m_tri.length = s.read_u16(); m_tri.enabled = s.read_bool();

    s.read_bytes(m_noise.regs, 4);
    m_noise.timer = s.read_u16(); m_noise.period = s.read_u16();
    m_noise.shift = s.read_u16();
    m_noise.envelope_volume = s.read_u8(); m_noise.envelope_divider = s.read_u8();
    m_noise.envelope_start = s.read_bool(); m_noise.envelope_disable = s.read_bool();
    m_noise.envelope_loop = s.read_bool();
    m_noise.length = s.read_u16(); m_noise.length_halt = s.read_bool();
    m_noise.enabled = s.read_bool();

    s.read_bytes(m_dmc.regs, 4);
    m_dmc.timer = s.read_u16(); m_dmc.period = s.read_u16();
    m_dmc.address_counter = s.read_u16(); m_dmc.bytes_remaining = s.read_u16();
    m_dmc.sample_buffer = s.read_u8(); m_dmc.buffer_empty = s.read_bool();
    m_dmc.shift = s.read_u8(); m_dmc.bits_left = s.read_u8();
    m_dmc.output_level = s.read_u8(); m_dmc.silence = s.read_bool();
    m_dmc.enabled = s.read_bool(); m_dmc.irq_enabled = s.read_bool();
    m_dmc.loop = s.read_bool();

    m_status_write = s.read_u8();
    m_frame_ctrl = s.read_u8();
    m_frame_5step = s.read_bool(); m_frame_irq_inhibit = s.read_bool();
    m_frame_irq_flag = s.read_bool(); m_dmc_irq_flag = s.read_bool();
    m_frame_cycle = s.read_u32();
    m_timer_phase = s.read_i8();
    m_sample_acc = s.read_f64(); m_sample_sum = s.read_f64(); m_sample_count = s.read_f64();
    m_hpf1_prev_in = s.read_f64(); m_hpf1_prev_out = s.read_f64();
    m_hpf2_prev_in = s.read_f64(); m_hpf2_prev_out = s.read_f64();
}

} // namespace nes
