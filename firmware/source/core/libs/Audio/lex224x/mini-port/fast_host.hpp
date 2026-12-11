// The 224X for small machines: its 8080 control computer (cpu8080.hpp, an
// instruction at a time) and its DSP (fast224x.hpp, a pass at a time), with
// the parts of the boards the firmware talks to (DMEM's ports and run/halt
// latches, the front panel's 8255, the LARC's 8251, the headroom registers).
//
// Time is counted in fifths of a CPU clock state (97.66 ns): a state is 5,
// a DSP row is 3 (three states take as long as five rows, ../emulator/timing.hpp). run_period()
// runs the CPU for one DSP pass's time, then the pass. The full emulator
// (../emulator/host.hpp) interleaves the two row by row and models bus wait
// states and the CPU's WCS accesses displacing DSP fetches; this one does
// not, so a WCS write takes effect at the next pass.
//
// The power-up diagnostics read the T&C's monitor ports (3-5) and DMEM's
// OFST lines. Those are not modelled: diagnostic_reply() answers the v8.1
// firmware's power-up checks with what the hardware (and the full
// emulator) gives them. See fast_host_test.cpp for the boot compared with
// the full emulator.
#pragma once
#include "cpu8080.hpp"
#include "fast224x.hpp"
#include "jit224x.hpp"
#include "../sbc/memory_map.hpp"
#include "../sbc/peripherals.hpp"
#include <cstdint>
#include <cstring>

namespace fast224x {

class Host {
public:
    // Memory: 64 KB for the 8080, 128 KB of delay memory. Both supplied by
    // the owner (on the Mini: external SDRAM).
    Host(uint8_t *cpu_memory, uint16_t *delay_memory) : mem(cpu_memory) {
        dsp.memory = delay_memory;
        std::memset(mem, 0xff, 65536);
        std::memset(delay_memory, 0, 65536 * 2);
        dsp.compile();
    }

    // Copy a ROM chip into CPU memory at `base` (SBC1 0x0000, SBC2 0x0800,
    // NVS1..6 0x8000 + 0x1000 * (n - 1)).
    void load(const uint8_t *data, unsigned length, unsigned base) {
        for (unsigned i = 0; i < length && base + i < 65536; i++) {
            mem[base + i] = data[i];
        }
    }

    // ---- Audio ----------------------------------------------------------------
    // The input for the next pass, 1.0 = 5 V at the converter (the onset of
    // ADC clipping), and the gain ranger's choice, as ../analog/analog.hpp.
    FAST224X_HOT void set_input(float left, float right) {
        set_channel(0, left);
        set_channel(1, right);
    }

    // The converter pins directly (a 12-bit code and the gain range), for tests.
    void set_adc(unsigned code_left, unsigned gain_left, unsigned code_right, unsigned gain_right) {
        dsp.adc_left = code_left & 0xfff;
        dsp.gain_left = gain_left;
        dsp.adc_right = code_right & 0xfff;
        dsp.gain_right = gain_right;
    }

    // The four DAC outputs (A-D) as last converted, 1.0 = full scale.
    FAST224X_HOT float output(unsigned channel) const {
        return outputs[channel & 3];
    }

    // ---- Running ----------------------------------------------------------------
    // One DSP pass's time: the CPU, then the pass (if the DSP runs).
    // Returns the passes run (normally 1: an audio sample was made). While
    // the DSP is halted the CPU runs for 100 rows' time, or until it starts it.
    FAST224X_HOT unsigned run_period() {
        if (!running()) {
            started = false;
            cpu_until(5 * cycles + 300, true);
            return 0;
        }
        cpu_until(pass_end, false);
        // A pass shorter than the CPU's last instruction (a boot program of
        // a few rows) can end more than once before the CPU stops.
        unsigned passes = 0;
        do {
            catch_up(dsp.length);
            dsp.end_pass();
            passes++;
            if (single && dsp.has_reset) {
                halt = true;          // single cycle: RESET halts the DSP
            }
            convert_outputs();
            start_pass(pass_end);
        } while (!halt && pass_end <= 5 * cycles);
        return passes;
    }

    // Run the CPU alone until `states` clock states have passed (boot with no audio).
    void run_cpu_states(uint64_t states) {
        uint64_t end = cycles + states;
        while (cycles < end) {
            run_period();
        }
    }

    bool running() const {
        return !halt;
    }

    // Run the DSP's passes as Thumb-2 code (jit224x.hpp) in `code`
    // (executable RAM, ITCM on the Mini). False if the code does not fit;
    // the interpreter runs then.
    bool use_compiled(uint16_t *code, size_t bytes) {
        jit_.attach(dsp, code, bytes);
        want_compiled = true;
        compiled = jit_.compile();
        return compiled;
    }

    // ---- The operator's side ----------------------------------------------------
    lexicon224x::sbc::Panel panel;
    lexicon224x::sbc::Remote remote;
    uint8_t dip_switches = 255;

    uint8_t peek(uint16_t address) const {
        if (address >= 0x4000 && address < 0x4200) {
            return uint8_t(~(dsp.wcs[lexicon224x::sbc::wcs_row(address)] >> (8 * lexicon224x::sbc::wcs_lane(address))));
        }
        if (address == 0xffff) {
            return dip_switches;
        }
        return mem[address];
    }

    void poke(uint16_t address, uint8_t value) {
        if (address >= 0x2000 && address < 0x4000) {
            mem[address] = value;
        }
    }

    cpu8080::Cpu cpu;
    Machine dsp;
    uint64_t cycles = 0;     // CPU clock states
    uint64_t wcs_writes = 0;
    uint64_t unknown_diagnostic_reads = 0;

    // ---- The 8080's bus ------------------------------------------------------------
    FAST224X_HOT uint8_t read(uint16_t address) {
        if (address >= 0x4000 && address < 0x4200) {
            return peek(address);
        }
        if (address == 0xffff) {
            return dip_switches;
        }
        return mem[address];
    }

    FAST224X_HOT FAST224X_SMALL void write(uint16_t address, uint8_t value) {
        if (address >= 0x4000 && address < 0x4200) {
            unsigned row = lexicon224x::sbc::wcs_row(address), lane = lexicon224x::sbc::wcs_lane(address);
            catch_up_now(8);
            uint32_t old = dsp.wcs[row];
            uint32_t mask = 0xffu << (8 * lane);
            dsp.wcs[row] = (old & ~mask) | (uint32_t(uint8_t(~value)) << (8 * lane));
            wcs_writes++;
#ifdef FAST_HOST_WCS_WRITE
            FAST_HOST_WCS_WRITE(row);
#endif
            if (!dirty) {
                if (!dsp.patch_row(row, old)) {
                    dirty = true;
                } else if (compiled) {
                    jit_.update_row(row);
                }
            }
            return;
        }
        if (address >= 0x2000 && address < 0x8000) {
            mem[address] = value;
        }
    }

#ifdef FAST_HOST_PORT_TRACE
    uint8_t in(uint8_t port) {
        uint8_t v = in_(port);
        FAST_HOST_PORT_TRACE(uint16_t(cpu.pc - 2), false, port, v);
        return v;
    }
    void out(uint8_t port, uint8_t value) {
        FAST_HOST_PORT_TRACE(uint16_t(cpu.pc - 2), true, port, value);
        out_(port, value);
    }
#else
    uint8_t in(uint8_t port) { return in_(port); }
    void out(uint8_t port, uint8_t value) { out_(port, value); }
#endif

    FAST224X_HOT FAST224X_SMALL uint8_t in_(uint8_t port) {
        using namespace lexicon224x::sbc;
        if (is_sbc_port(port)) {
            // Read as at the end of the IN's T3 (its 10th state).
            uint64_t at = cycles + 10;
            remote.advance(at);
            remote_check = 0;
            if (port == SerialData) return remote.read();
            if (port == SerialControl) return remote.status();
            return panel.read(port, at);
        }
        catch_up_now(9);
        // The halted DSP keeps executing row 0 (a diagnostic passes XREG
        // through it): catch up before the CPU looks.
        if (halt) {
            if (dirty) {
                recompile();
            }
            dsp.run_halted(2);
        }
        // DAT0/..DAT7/ are active low: the SBC complements what it reads.
        uint8_t v = uint8_t(~dsp_port(port));
        cycles += 1;   // DMEM's XACK/ costs the CPU a wait state
        return v;
    }

    FAST224X_HOT FAST224X_SMALL void out_(uint8_t port, uint8_t value) {
        using namespace lexicon224x::sbc;
        if (is_sbc_port(port)) {
            uint64_t at = cycles + 10;   // written as at the end of the OUT's T3
            remote.advance(at);
            remote_check = 0;
            if (port == SerialData) remote.write(value);
            else if (port == SerialControl) remote.control(value);
            else panel.write(port, value, at);
            return;
        }
        catch_up_now(8);
        cycles += 1;   // DMEM's XACK/ costs the CPU a wait state
        uint8_t v = uint8_t(~value);   // the complement is on the bus
        switch (port) {
            case SelectSingleStep: single = true; break;
            case SelectContinuous: single = false; break;
            case HaltDsp: halt = true; break;
            case RunDsp:
                if (halt) {
                    // The DSP starts its pass from row 0 now.
                    start_pass(5 * (cycles + 8));
                    started = true;
                }
                halt = false;
                break;
            case ClearDelayCounter: dsp.cpc = 0; break;
            case XregLowByte: dsp.xreg_from_cpu = uint16_t((dsp.xreg_from_cpu & 0xff00) | v); break;
            case XregHighByte:
                dsp.xreg_from_cpu = uint16_t((dsp.xreg_from_cpu & 0x00ff) | v << 8);
                bus_test = v;
                break;
            default: break;
        }
    }

private:
    uint8_t *mem;
    uint64_t pass_start = 0, pass_end = 0;   // the running pass, in fifths of a state
    unsigned rows_done = 0;                  // rows of it run so far

    Jit jit_;
    bool compiled = false, want_compiled = false;

    void recompile() {
        dsp.compile();
        dirty = false;
        if (want_compiled) {
            // A pass too long for the buffer runs on the interpreter.
            compiled = jit_.compile();
        }
    }

    FAST224X_HOT void start_pass(uint64_t at) {
        if (dirty) {
            recompile();
        }
        pass_start = at;
        pass_end = at + 3 * uint64_t(dsp.length);
        rows_done = 0;
    }

    // Run the pass's rows up to row `target` (or the CPU's time).
    FAST224X_HOT void catch_up(unsigned target) {
        if (halt || target <= rows_done) {
            return;
        }
        if (target > dsp.length) {
            target = dsp.length;
        }
        if (rows_done == 0) {
            dsp.begin_pass();
        }
        if (compiled) {
            jit_.run(rows_done, target);
        } else {
            dsp.run_rows(dsp.rows + rows_done, dsp.rows + target);
        }
        rows_done = target;
    }

    // `state`: how far into the current instruction the bus access falls
    // (an IN's byte is read in its 9th state, an OUT's strobe in its 8th).
    FAST224X_HOT FAST224X_SMALL void catch_up_now(unsigned state) {
        uint64_t t = 5 * (cycles + state);
        if (!halt && t > pass_start) {
            uint64_t rows = (t - pass_start) / 3;
            catch_up(rows > dsp.length ? dsp.length : unsigned(rows));
        }
    }
    bool started = false;    // the CPU started the DSP during an idle stretch
    bool dirty = false;      // the WCS changed shape: recompile before the next pass
    bool single = false, halt = true;
    uint8_t bus_test = 0;
    uint8_t headroom[2] = {0x1f, 0x1f};
    float outputs[4] = {};

    FAST224X_HOT void cpu_until(uint64_t end, bool stop_on_start) {
#ifdef FAST224X_CYCLES
        const uint32_t jit_before = profile().jit;
        FAST224X_START(t_cpu);
        cpu_until_(end, stop_on_start);
        FAST224X_ADD(cpu, t_cpu);
        profile().cpu -= profile().jit - jit_before;
    }
    FAST224X_HOT void cpu_until_(uint64_t end, bool stop_on_start) {
#endif
        while (5 * cycles < end && !(stop_on_start && started)) {
            // The serial port changes only at its own events and when the
            // CPU touches it: look again at the next of those (every
            // instruction while it asks for an interrupt).
            if (remote_active && cycles >= remote_check) {
                remote.advance(cycles);
                if (remote.interrupt_pending()) {
                    if (cpu.can_interrupt()) {
                        cycles += cpu_interrupt();
                        continue;
                    }
                    remote_check = 0;
                } else {
                    auto event = remote.next_event();
                    remote_check = event ? *event : ~uint64_t(0);
                }
            }
            if (mem[cpu.pc] == 0x3D && cpu.pc < 0x4000) {
                skip_delay_loop(end);
            }
            cycles += cpu_step();
        }
    }

    // The firmware's delay loop, DCR A / JNZ back (15 states a turn): run
    // its turns at once, short of the last (whose DCR sets the flags) and of
    // any instruction boundary where the loop above would stop or look at
    // the serial port.
    // The 8080 as plain members (a section attribute does not reach a
    // template's instances: with CPU8080_HOT = always_inline the
    // instruction set lands here, in FAST224X_HOT's section).
    FAST224X_HOT FAST224X_SMALL unsigned cpu_step() {
        return cpu.step(*this);
    }
    FAST224X_HOT FAST224X_SMALL unsigned cpu_interrupt() {
        return cpu.interrupt(*this);
    }

    FAST224X_HOT void skip_delay_loop(uint64_t end) {
        uint16_t pc = cpu.pc;
        if (mem[uint16_t(pc + 1)] != 0xC2 || mem[uint16_t(pc + 2)] != uint8_t(pc) ||
            mem[uint16_t(pc + 3)] != uint8_t(pc >> 8) || cpu.a < 2) {
            return;
        }
        uint64_t turns = cpu.a - 1u;
        // Boundaries inside k turns: up to cycles + 15k - 10.
        uint64_t limit = end / 5;                    // boundaries must be < end / 5 (exactly: 5 * t < end)
        if (5 * limit >= end) limit--;               // largest t with 5 * t < end
        if (remote_active && remote_check <= limit) limit = remote_check ? remote_check - 1 : 0;
        if (limit + 10 < cycles + 15) {
            return;
        }
        uint64_t fit = (limit + 10 - cycles) / 15;
        if (fit < turns) turns = fit;
        if (turns == 0) {
            return;
        }
        cpu.a = uint8_t(cpu.a - turns);
        cpu.last_opcode = 0xC2;
        cycles += 15 * turns;
    }

    bool remote_active = true;
    uint64_t remote_check = 0;   // the next cycle the serial port needs a look

    FAST224X_HOT FAST224X_SMALL uint8_t dsp_port(uint8_t port) {
        using namespace lexicon224x::sbc;
        switch (port) {
            case OffsetLow:
            case OffsetHigh:
                if (uint16_t(cpu.pc - 2) < 0x0600) {
                    return diagnostic_reply(port);     // the power-up test
                }
                return uint8_t(dsp.wcs[0] >> (8 * port));
            case BusTest: return bus_test;
            case TransferLow: return uint8_t(dsp.xreg_to_cpu);
            case TransferHigh: return uint8_t(dsp.xreg_to_cpu >> 8);
            case HeadroomLeft:
            case HeadroomRight: {
                unsigned ch = port - HeadroomLeft;
                uint8_t p = headroom[ch];
                headroom[ch] = 0x1f;    // reading restarts the peak
                uint8_t reversed = uint8_t((p & 1) << 4 | (p & 2) << 2 | (p & 4) | (p & 8) >> 2 | (p & 16) >> 4);
                return uint8_t(0xe0 | reversed);
            }
            default:
                return diagnostic_reply(port);
        }
    }

    // The monitors (ports 3-5) and, in the power-up test, the OFST lines:
    // what the v8.1 firmware's checks read on the hardware.
    uint8_t diagnostic_reply(uint8_t port) {
        // Byte as the CPU sees it (complemented again in in()).
        uint16_t pc = uint16_t(cpu.pc - 2);
        struct Reply { uint16_t pc; uint8_t port, seen; };
        static constexpr Reply replies[] = {
            {0x0487, 0, 0x55}, {0x048f, 5, 0x55}, {0x04a3, 0, 0xaa}, {0x04bd, 3, 0xa1},
            {0x04e1, 4, 0x8a}, {0x04ed, 1, 0x5a}, {0x04fb, 1, 0xa5}, {0x0505, 5, 0xaa},
            {0x0515, 4, 0x55}, {0x0526, 3, 0x55}, {0x0389, 3, 0x74},
        };
        for (const Reply &r : replies) {
            if (r.pc == pc && r.port == port) {
                return uint8_t(~r.seen);
            }
        }
        if (port == 3) {
            // The arithmetic monitor in normal running: bit 7 = SAT (an
            // overload), the rest the ARU's bit streams. No overload.
            return uint8_t(~0x05);
        }
        unknown_diagnostic_reads++;
        return 0;
    }

    // Single precision only (the Mini's FPU has no doubles).
    FAST224X_HOT void set_channel(unsigned c, float x) {
        float volts = 5.0f * x;
        float a = volts < 0 ? -volts : volts;
        unsigned iga = 0;
        if (a < 0.56f) iga = 3;
        else if (a < 1.12f) iga = 2;
        else if (a < 2.24f) iga = 1;
        float v = volts * float(1u << iga) * (2047.0f / 5.0f);
        if (v > 2047.0f) v = 2047.0f;
        if (v < -2048.0f) v = -2048.0f;
        int code = int(v + (v < 0 ? -0.5f : 0.5f));
        if (c == 0) {
            dsp.adc_left = unsigned(code) & 0xfff;
            dsp.gain_left = iga;
        } else {
            dsp.adc_right = unsigned(code) & 0xfff;
            dsp.gain_right = iga;
        }
        static constexpr float thresholds[5] = {0.28f, 0.56f, 1.12f, 2.24f, 5.0f};
        unsigned asserted = 0;
        for (unsigned k = 0; k < 5; k++) {
            if (a >= thresholds[k]) asserted |= 1u << k;
        }
        headroom[c] = uint8_t(headroom[c] & ~asserted & 0x1f);
    }

    FAST224X_HOT FAST224X_SMALL void convert_outputs() {
        for (unsigned c = 0; c < 4; c++) {
            if (dsp.dac_written >> c & 1) {
                int mantissa = int(dsp.dac[c].code ^ 0x800);
                if (mantissa & 0x800) mantissa -= 0x1000;
                int sample = mantissa * (1 << (4 - (dsp.dac[c].gain & 3)));
                outputs[c] = float(sample) / 32768.0f;
            }
        }
    }
};

}  // namespace fast224x
