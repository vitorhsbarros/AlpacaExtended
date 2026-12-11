// The 224X as a 44.1 kHz stereo send effect, for the Tracker Mini: the fast
// host (fast_host.hpp) with its DSP compiled to Thumb-2 where there is room,
// a boot that runs in the background, the front panel's buttons pressed on
// a clock (programs, variations, pages and pots, as the panel operator in
// ../juce-plugin/source/operator/panel_operator.hpp), and the converters at the Mini's rate.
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

    Engine(uint8_t *cpu_memory, uint16_t *delay_memory) : host(cpu_memory, delay_memory) {
        for (auto &t : target) t = -1;
    }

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
    void power_on(uint16_t *code, size_t code_bytes, uint8_t program, uint8_t variation = 1) {
        if (code != nullptr) {
            host.use_compiled(code, code_bytes);
        }
        want_program(program, variation);
        state = kBooting;
    }

    // The boot and the first program load, outside the audio: about
    // `states` CPU clock states (488 ns each) per call. True once the reverb runs.
    bool background(uint64_t states) {
        const uint64_t end = host.cycles + states;
        while (host.cycles < end && state != kRunning && state != kEmpty) {
            host.set_input(0, 0);
            host.run_period();
            if (state == kBooting && host.cycles >= kBootStates) {
                state = kLoading;
            }
            if (state == kLoading) {
                operate();
                if (op == kIdle && !work_left()) {
                    state = kRunning;
                }
            }
        }
        return state == kRunning;
    }

    State status() const {
        return state;
    }

    // How far the boot has got, 0-100.
    unsigned boot_percent() const {
        if (state == kRunning) return 100;
        if (state == kLoading) return 99;
        if (state != kBooting) return 0;
        return unsigned(host.cycles * 99 / kBootStates);
    }

    // ---- The front panel's operator ------------------------------------------
    // What the owner wants; the operator presses the 224X's buttons and moves
    // its pots (in machine time, from process()) until the machine has it.
    // v8.1 panel (see ../juce-plugin/source/operator/panel_operator.hpp):
    // CALL then PROGRAM buttons together load a factory program (identity =
    // the button mask); PROGRAM n alone loads variation n; IMED steps the page
    // of six pots; a pot takes over a parameter once its pickup bit is set.

    // A program and variation (1-7), loaded again even if it is the current
    // one (its own pot values come back). Clears pending slider moves.
    void want_program(uint8_t identity, uint8_t variation) {
        wanted_program = identity;
        wanted_variation = (variation >= 1 && variation <= 7) ? variation : 1;
        reload = true;   // press the variation even if it is loaded: its own values come back
        for (auto &t : target) t = -1;
    }

    // A parameter (record column, pot 0-5) to a raw pot value (0-253).
    void want_slider(unsigned column, unsigned slot, uint8_t raw) {
        if (column < 8 && slot < 6) {
            target[6 * column + slot] = int16_t(raw > 253 ? 253 : raw);
        }
    }

    // A parameter's value as the machine has it now.
    uint8_t stored(unsigned column, unsigned slot) const {
        return host.peek(uint16_t(kRecord + 1 + 6 * column + slot));
    }
    // The pending move of a parameter, or its stored value (what a screen should show).
    uint8_t shown(unsigned column, unsigned slot) const {
        int16_t t = (column < 8 && slot < 6) ? target[6 * column + slot] : int16_t(-1);
        return t >= 0 ? uint8_t(t) : stored(column, slot);
    }
    uint8_t loaded_program() const {
        return host.peek(kRecord);
    }
    // The loaded variation, 1-7 (0: none yet).
    uint8_t loaded_variation() const {
        uint8_t mask = host.peek(kVariation);
        for (unsigned v = 0; v < 8; v++) {
            if (mask == (1u << v)) return uint8_t(v + 1);
        }
        return 0;
    }
    uint8_t wanted_program_id() const {
        return wanted_program;
    }
    uint8_t wanted_variation_no() const {
        return wanted_variation;
    }
    // True while the operator still has something to do.
    bool busy() const {
        return op != kIdle || work_left();
    }

    // Levels: the send into the 224X's converters (1.0: full scale reaches the
    // ADC's clipping onset) and its return.
    float input_gain = 0.7f;
    float output_gain = 1.0f;

    // 44.1 kHz stereo in (the send), the wet return out. Running only.
    FAST224X_HOT FAST224X_SMALL void process(const int16_t *in_l, const int16_t *in_r, int16_t *out_l, int16_t *out_r, unsigned frames) {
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
                if (op != kIdle || work_left()) {
                    operate();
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
    Biquad in_lp[2], out_lp[2];
    float phase = 0, pass_ratio = 0.7442f;
    unsigned last_length = 0;
    float prev[2] = {}, cur[2] = {};

    // ---- The operator ------------------------------------------------------------
    // The firmware's RAM (v8.1).
    static constexpr uint16_t kScan = 0x3c06;       // banks 0-2 as the firmware scanned them (FF: none held)
    static constexpr uint16_t kPots = 0x3c00;       // its accepted reading of each pot
    static constexpr uint16_t kMode = 0x3c43;       // bit 2: CALL pending
    static constexpr uint16_t kPage = 0x3c50;
    static constexpr uint16_t kColumn = 0x3c52;     // the record column the pots edit on this page
    static constexpr uint16_t kVariation = 0x3c58;  // the loaded variation, as its button mask
    static constexpr uint16_t kRecord = 0x3c9a;     // identity, then 6 bytes per column
    static constexpr uint16_t kLive = 0x3c0a;       // per parameter: bit 7 = picked up by its pot
    static constexpr uint64_t kSecond = 2048000;

    enum Op : uint8_t { kIdle, kCall, kProgram, kWaitLoad, kSettle, kVariationPress, kWaitVariation, kImed, kWaitPage, kWaitPot };
    Op op = kIdle;
    uint8_t wanted_program = 1, wanted_variation = 1;
    int16_t target[48];
    uint8_t attempts = 0;
    uint64_t deadline = 0;
    unsigned pot_index = 0;
    uint8_t page_before = 0;
    // A button press: held until the scan has it, then released until the scan is idle.
    struct Press {
        bool active = false;
        uint8_t bank = 0, mask = 0, phase = 0;
        uint64_t deadline = 0;
    } press_;

    bool work_left() const {
        if (state != kLoading && state != kRunning) return false;
        if (reload || loaded_program() != wanted_program || loaded_variation() != wanted_variation) return true;
        for (unsigned i = 0; i < 48; i++) {
            if (target[i] >= 0) return true;
        }
        return false;
    }

    void start_press(uint8_t bank, uint8_t mask) {
        press_.active = true;
        press_.bank = bank;
        press_.mask = mask;
        press_.phase = 0;
        press_.deadline = host.cycles + kSecond / 2;
        host.panel.switches[bank] = uint8_t(~mask);
    }

    // True once the press is over.
    bool press_step() {
        if (press_.phase == 0) {
            if (host.peek(uint16_t(kScan + press_.bank)) != uint8_t(~press_.mask) && host.cycles < press_.deadline) {
                return false;
            }
            host.panel.switches[press_.bank] = 0xff;
            press_.phase = 1;
            press_.deadline = host.cycles + kSecond / 2;
            return false;
        }
        if (host.peek(uint16_t(kScan + press_.bank)) != 0xff && host.cycles < press_.deadline) {
            return false;
        }
        press_.active = false;
        return true;
    }

    void operate() {
        if (press_.active && !press_step()) {
            return;
        }
        switch (op) {
            case kIdle:
                next_job();
                return;
            case kCall:
                if (host.peek(kMode) & 4) {
                    op = kProgram;
                    start_press(0, wanted_program);
                } else {
                    retry_load();
                }
                return;
            case kProgram:
                op = kWaitLoad;
                deadline = host.cycles + kSecond;
                return;
            case kWaitLoad:
                if (host.peek(kRecord) == wanted_program && host.peek(kVariation) == 1) {
                    op = kSettle;
                    deadline = host.cycles + kSecond * 4 / 10;
                } else if (host.cycles >= deadline) {
                    retry_load();
                }
                return;
            case kSettle:
                if (host.cycles >= deadline) {
                    op = kIdle;
                }
                return;
            case kVariationPress:
                op = kWaitVariation;
                deadline = host.cycles + kSecond;
                return;
            case kWaitVariation:
                if (host.peek(kVariation) == (1u << (wanted_variation - 1))) {
                    op = kSettle;
                    deadline = host.cycles + kSecond * 4 / 10;
                } else if (host.cycles >= deadline) {
                    // A variation the program does not have: keep the loaded one.
                    uint8_t v = loaded_variation();
                    wanted_variation = v ? v : 1;
                    op = kIdle;
                }
                return;
            case kImed:
                op = kWaitPage;
                deadline = host.cycles + kSecond / 2;
                return;
            case kWaitPage:
                if (host.peek(kPage) != page_before || host.cycles >= deadline) {
                    op = kIdle;
                }
                return;
            case kWaitPot: {
                unsigned slot = pot_index % 6;
                int16_t want = target[pot_index];
                if (nudging) {
                    if (want < 0 || host.peek(uint16_t(kPots + slot)) != uint8_t(want) || host.cycles >= deadline) {
                        nudging = false;
                        op = kIdle;
                    }
                    return;
                }
                if (want < 0 || host.peek(uint16_t(kPots + slot)) == uint8_t(want) || host.cycles >= deadline) {
                    // Done, or the parameter's own limit held it: the machine's value stands.
                    target[pot_index] = -1;
                    op = kIdle;
                }
                return;
            }
        }
    }

    void retry_load() {
        if (++attempts >= 3) {
            // Not a program this machine has: keep what is loaded.
            wanted_program = loaded_program();
            uint8_t v = loaded_variation();
            wanted_variation = v ? v : 1;
            op = kIdle;
            return;
        }
        op = kCall;
        start_press(1, 4);
    }

    void next_job() {
        if (loaded_program() != wanted_program) {
            attempts = 0;
            op = kCall;
            start_press(1, 4);   // CALL
            return;
        }
        if (reload || loaded_variation() != wanted_variation) {
            reload = false;
            op = kVariationPress;
            start_press(0, uint8_t(1u << (wanted_variation - 1)));
            return;
        }
        for (unsigned i = 0; i < 48; i++) {
            if (target[i] < 0) continue;
            unsigned column = i / 6, slot = i % 6;
            if (stored(column, slot) == uint8_t(target[i])) {
                target[i] = -1;
                continue;
            }
            if (host.peek(kColumn) != column) {
                if (++page_steps > 9) {
                    target[i] = -1;   // a column no page edits
                    page_steps = 0;
                    continue;
                }
                // The next page (IMED cycles through them).
                page_before = host.peek(kPage);
                op = kImed;
                start_press(1, 1);
                return;
            }
            page_steps = 0;
            // Take the parameter over (the pickup bit, as the firmware sets it
            // when a pot crosses the stored value), then move the pot. The scan
            // takes a fall as it is and records a rise of 3 or more as reading - 2.
            uint16_t live = uint16_t(kLive + 6 * column + slot);
            host.poke(live, uint8_t(host.peek(live) | 0x80));
            unsigned value = unsigned(target[i]);
            unsigned recorded = host.peek(uint16_t(kPots + slot));
            unsigned reading = value < recorded ? value : value + 2;
            if (value == recorded) {
                // Move off first (the scan only looks at a pot that moves), then back.
                reading = value + 3 <= 255 ? value + 3 : value - 1;
                host.panel.pots[slot] = uint8_t(reading);
                op = kWaitPot;
                nudging = true;
                pot_index = i;
                deadline = host.cycles + kSecond / 4;
                return;
            }
            host.panel.pots[slot] = uint8_t(reading);
            op = kWaitPot;
            pot_index = i;
            deadline = host.cycles + kSecond / 2;
            return;
        }
    }
    unsigned page_steps = 0;
    bool nudging = false;
    bool reload = false;

    static int16_t clip(float v) {
        if (v > 32767.0f) return 32767;
        if (v < -32768.0f) return -32768;
        return int16_t(v);
    }
};

}  // namespace fast224x
