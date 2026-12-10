// The 224X as a 44.1 kHz stereo send effect, for the Tracker Mini: the fast
// host (fast_host.hpp) with its DSP compiled to Thumb-2 where there is room,
// a boot that runs in the background, the front panel's buttons pressed on
// a clock (program changes), and the converters at the Mini's rate.
//
// The converters: the DSP makes a sample per pass (~32.8 kHz for a
// 104-row program). Input: a 2-pole low-pass at 12 kHz (the original's
// anti-alias filter is in the same place), then the latest input sample
// at each pass. Output: linear interpolation between the last two passes,
// then the same 12 kHz low-pass (the reconstruction filter) and a DC block
// (the output's coupling capacitor). A substitute
// for the analog boards, not a model of them.
//
// No ROM bytes live here: the owner loads the user's chips (load()).
#pragma once
#include "fast_host.hpp"
#include <cstdint>

namespace fast224x {

class Engine {
public:
    enum State : uint8_t { kEmpty, kBooting, kLoading, kRunning };

    // FNV-1a (32-bit) over the eight chips in address order (SBC1, SBC2,
    // NVS1..6): the 224X v8.1 set, the one the program list is made for.
    static constexpr uint32_t kRomSetV81 = 0x55371035u;

    // The DSP outputs that make the stereo return (as the plugin: A left, C right).
    static constexpr unsigned kOutLeft = 0, kOutRight = 2;

    Engine(uint8_t *cpu_memory, uint16_t *delay_memory) : host(cpu_memory, delay_memory) {}

    // A ROM chip at `base` (SBC1 0x0000, SBC2 0x0800, NVS1..6 0x8000 + 0x1000 * (n - 1)).
    void load(const uint8_t *data, unsigned length, unsigned base) {
        host.load(data, length, base);
    }

    // FNV-1a over the loaded chips (compare with kRomSetV81).
    uint32_t rom_fingerprint() const {
        static constexpr unsigned bases[8] = {0x0000, 0x0800, 0x8000, 0x9000, 0xa000, 0xb000, 0xc000, 0xd000};
        static constexpr unsigned sizes[8] = {2048, 2048, 4096, 4096, 4096, 4096, 4096, 4096};
        uint32_t h = 0x811c9dc5u;
        for (unsigned c = 0; c < 8; c++) {
            for (unsigned i = 0; i < sizes[c]; i++) {
                h = (h ^ host.peek(uint16_t(bases[c] + i))) * 16777619u;
            }
        }
        return h;
    }

    // Power on. `code`: executable RAM for the compiled DSP (null: the
    // interpreter). `program`: the PROGRAM buttons to press once booted
    // (1 = PROG 1, 5 = PROG 1+3, ...).
    void power_on(uint16_t *code, size_t code_bytes, uint8_t program) {
        if (code != nullptr) {
            host.use_compiled(code, code_bytes);
        }
        wanted = program;
        state = kBooting;
    }

    // The boot and the first program load, outside the audio: about
    // `states` CPU clock states (488 ns each) per call. True once the reverb runs.
    bool background(uint64_t states) {
        const uint64_t end = host.cycles + states;
        while (host.cycles < end && state != kRunning && state != kEmpty) {
            host.set_input(0, 0);
            host.run_period();
            advance_panel();
            if (state == kBooting && host.cycles >= kBootStates) {
                state = kLoading;
                press(wanted);
            }
            if (state == kLoading && script == 0 && host.cycles >= loaded_at) {
                state = kRunning;
            }
        }
        return state == kRunning;
    }

    State status() const {
        return state;
    }

    // Press PROGRAM buttons (a program's identity, as the catalog's). The
    // load runs in process(); the reverb keeps sounding meanwhile, as the 224X's does.
    void select_program(uint8_t buttons) {
        wanted = buttons;
        pending = true;
    }

    uint8_t program() const {
        return wanted;
    }

    // Levels: the send into the 224X's converters (1.0: full scale reaches the
    // ADC's clipping onset) and its return.
    float input_gain = 0.7f;
    float output_gain = 1.0f;

    // 44.1 kHz stereo in (the send), the wet return out. Running only.
    void process(const int16_t *in_l, const int16_t *in_r, int16_t *out_l, int16_t *out_r, unsigned frames) {
        if (pending && script == 0) {
            pending = false;
            press(wanted);
        }
        const float in_scale = input_gain / 32768.0f;
        const float out_scale = output_gain * 32767.0f;
        for (unsigned f = 0; f < frames; f++) {
            float xl = in_lp[0].run(float(in_l[f]) * in_scale);
            float xr = in_lp[1].run(float(in_r[f]) * in_scale);
            phase += pass_ratio;
            while (phase >= 1.0f) {
                phase -= 1.0f;
                host.set_input(xl, xr);
                host.run_period();
                if (script != 0) {
                    advance_panel();
                }
                prev[0] = cur[0];
                prev[1] = cur[1];
                cur[0] = host.output(kOutLeft);
                cur[1] = host.output(kOutRight);
                unsigned length = host.dsp.length;
                if (length != last_length) {
                    last_length = length;
                    pass_ratio = length ? kRowRate / float(length) / 44100.0f : 1.0f;
                }
            }
            float yl = out_lp[0].run(dc[0].run(prev[0] + (cur[0] - prev[0]) * phase));
            float yr = out_lp[1].run(dc[1].run(prev[1] + (cur[1] - prev[1]) * phase));
            out_l[f] = clip(yl * out_scale);
            out_r[f] = clip(yr * out_scale);
        }
    }

    // A silent stretch skipped (the reverb asleep): the machine's clock stops.
    // Clear the converters' memory so the next sound starts clean.
    void wake() {
        for (auto &b : in_lp) b.clear();
        for (auto &b : out_lp) b.clear();
        prev[0] = prev[1] = cur[0] = cur[1] = 0;
    }

    Host host;

private:
    // 2.048 MHz x 5/3: DSP rows per second.
    static constexpr float kRowRate = 2048000.0f * 5.0f / 3.0f;
    // The v8.1 boot (memory test, then the default program) is done by
    // 8.3 s of machine time; press the program buttons after 9 s.
    static constexpr uint64_t kBootStates = 2048000ull * 9;
    // A button held 101 ms, released 101 ms (the panel scan sees both).
    static constexpr uint64_t kPressStates = 206848;
    // A program's load is done 1.5 s after its buttons are released.
    static constexpr uint64_t kLoadStates = 2048000ull * 3 / 2;

    struct Biquad {
        // 2-pole Butterworth low-pass at 12 kHz for 44.1 kHz.
        float b0 = 0.33478528f, b1 = 0.66957057f, b2 = 0.33478528f, a1 = 0.16287480f, a2 = 0.17626634f;
        float z1 = 0, z2 = 0;
        float run(float x) {
            float y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            return y;
        }
        void clear() {
            z1 = z2 = 0;
        }
    };

    struct DcBlock {
        // The output coupling capacitor: a 1-pole high-pass near 7 Hz.
        float x1 = 0, y1 = 0;
        float run(float x) {
            float y = x - x1 + 0.999f * y1;
            x1 = x;
            y1 = y;
            return y;
        }
    };

    State state = kEmpty;
    DcBlock dc[2];
    uint8_t wanted = 1;
    bool pending = false;
    // The panel script: 1 CALL held, 2 released, 3 PROGRAM held, 4 released; 0 idle.
    uint8_t script = 0;
    uint8_t script_buttons = 0;
    uint64_t script_at = 0;
    uint64_t loaded_at = 0;
    Biquad in_lp[2], out_lp[2];
    float phase = 0, pass_ratio = 0.7442f;
    unsigned last_length = 0;
    float prev[2] = {}, cur[2] = {};

    void press(uint8_t buttons) {
        script = 1;
        script_buttons = buttons;
        script_at = host.cycles;
        host.panel.switches[1] = uint8_t(~4u);          // CALL
    }

    void advance_panel() {
        if (script == 0 || host.cycles < script_at + kPressStates) {
            return;
        }
        script_at = host.cycles;
        switch (script) {
            case 1: host.panel.switches[1] = 0xff; script = 2; break;
            case 2: host.panel.switches[0] = uint8_t(~script_buttons); script = 3; break;
            case 3: host.panel.switches[0] = 0xff; script = 4; break;
            default:
                script = 0;
                loaded_at = host.cycles + kLoadStates;
                break;
        }
    }

    static int16_t clip(float v) {
        if (v > 32767.0f) return 32767;
        if (v < -32768.0f) return -32768;
        return int16_t(v);
    }
};

}  // namespace fast224x
