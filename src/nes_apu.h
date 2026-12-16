// nes_apu.h — full 2A03 APU: 2 pulse, triangle, noise, DMC, frame counter.
//
// Timing follows the nesdev convention (1 APU cycle == 1 CPU cycle):
// pulse/triangle timers tick every 2 CPU cycles, noise and DMC timers every
// CPU cycle, the frame counter fires its quarter/half frames at the exact
// NTSC cycle counts (7457/14913/22371/29829, 37281 in 5-step mode).
// The mixer uses the nesdev pulse formula plus the standard combined TND
// table (163.67 / (24329/i + 100)), which yields a 1.0 full scale.
// SPDX-License-Identifier: MIT
#pragma once

#include "nes_types.h"

namespace nes {

class Bus;

class APU {
public:
    explicit APU(Bus& bus);

    void power_up();
    void reset();

    // Advance exactly one CPU cycle.
    void tick();

    // Register access ($4000-$4017); bus masks addresses to this range.
    u8  cpu_read(u16 addr);       // addr masked to 0-0x17 ($4015 etc.)
    void cpu_write(u16 addr, u8 v);

    bool irq_line() const { return m_frame_irq_flag || m_dmc_irq_flag; }
    bool irq_line_for_debug() const { return m_frame_irq_flag; }

    // Audio output: samples accumulate at 48 kHz; the frontend drains them.
    // A sample is a float in [-1, 1] (before filters).
    std::vector<float> sample_queue; // filled by tick(), drained by frontend
    void drain_samples(std::vector<float>& out) { out.swap(sample_queue); sample_queue.clear(); }
    void clear_samples() { sample_queue.clear(); }

    void serialize(Serializer& s) const;
    void deserialize(Serializer& s);

private:
    Bus& m_bus;

    struct Pulse {
        u8 regs[4]{};          // $4000-$4003 / $4004-$4007
        u16 timer = 0, period = 0;
        u8 sequencer_pos = 0;
        u8 envelope_volume = 0, envelope_divider = 0;
        bool envelope_start = false, envelope_disable = false, envelope_loop = false;
        u16 length = 0;
        bool length_halt = false;
        bool enabled = false;
        bool sweep_enable = false, sweep_negate = false;
        u8 sweep_period = 0, sweep_divider = 0, sweep_shift = 0;
        bool sweep_reload = false;
        bool mute_sweep = false;
        float output() const;
    };
    struct Triangle {
        u8 regs[4]{};
        u16 timer = 0, period = 0;
        u8 sequencer_pos = 0;
        u8 linear = 0, linear_reload = 0;
        bool linear_control = false, linear_reload_flag = false;
        u16 length = 0;
        bool enabled = false;
    };
    struct Noise {
        u8 regs[4]{};
        u16 timer = 0, period = 0;
        u16 shift = 1;
        u8 envelope_volume = 0, envelope_divider = 0;
        bool envelope_start = false, envelope_disable = false, envelope_loop = false;
        u16 length = 0;
        bool length_halt = false;
        bool enabled = false;
    };
    struct DMC {
        u8 regs[4]{};
        u16 timer = 0, period = 0;
        u16 address_counter = 0, bytes_remaining = 0;
        u8 sample_buffer = 0;
        bool buffer_empty = true;
        u8 shift = 0;
        u8 bits_left = 0;
        u8 output_level = 0;
        bool silence = true;
        bool enabled = false;
        bool irq_enabled = false;
        bool loop = false;
    };

    Pulse m_p1, m_p2;
    Triangle m_tri;
    Noise m_noise;
    DMC m_dmc;

    u8 m_status_write = 0;   // last value written to $4015
    u8 m_frame_ctrl = 0;     // $4017
    bool m_frame_5step = false;
    bool m_frame_irq_inhibit = false;
    bool m_frame_irq_flag = false;
    bool m_dmc_irq_flag = false;
    u32 m_frame_cycle = 0;
    int m_timer_phase = 0;   // pulse/triangle 2-cycle phase

    // Output sample accumulation
    double m_sample_acc = 0;      // fractional CPU cycles toward next sample
    double m_sample_sum = 0;      // sum of mixed values since last sample
    double m_sample_count = 0;
    // Two high-pass filters (hardware ~90 Hz DC blocker + 440 Hz eq)
    double m_hpf1_prev_in = 0, m_hpf1_prev_out = 0;
    double m_hpf2_prev_in = 0, m_hpf2_prev_out = 0;

    // --- channel logic --------------------------------------------------
    void clock_quarter();
    void clock_half();
    void clock_envelope(Pulse& p);
    void clock_envelope(Noise& n);
    void clock_sweep(Pulse& p, int channel);
    u16 sweep_target(const Pulse& p, int channel) const;
    void clock_triangle_timer();
    void clock_noise_timer();
    void clock_dmc_timer();
    void clock_pulse_timer(Pulse& p);

    float mix() const;
    void push_sample(float v);

    static const std::array<u16, 32>& length_table();
    static const std::array<u16, 16>& noise_table();
    static const std::array<u16, 16>& dmc_table();
};

} // namespace nes
