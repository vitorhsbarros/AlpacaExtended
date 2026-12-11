// A fast 224X DSP for small machines: the row machine of
// ../isa-level-cpp/lexicon224x.hpp, one pass at a time.
//
// The row machine clocks the ARU three times a row and the converter once a
// row. This file gets the same numbers with much less work:
//
// - The multiply. A row's three partial products all have the same sign
//   (one operand, one sign bit), so the ARU's three saturating adds equal
//   one saturating add of their sum. Per row the accumulator does
//       T = clamp(ACC + pending);  RR = T >> 3 on XFER;  ACC = ZERO ? 0 : T
//   where `pending` is the full product of the row before. The product of
//   an operand y and c = c5..c0 is c5*y + c4*(y>>1) + ... + c0*(y>>5)
//   (floor shifts), exactly the three partial products.
// - The converter. Its control (timing ROM, busy, age, the waiting latch)
//   does not depend on the data, so compile() runs it ahead for the whole
//   pass: which WR_DA rows reach the DAC, and at which scan addresses the
//   input path loads or shifts. The data part (gain ranging, the DAC's
//   normalization) is done only on those rows.
//
// Not modelled (the full emulator has them): a CPU access to the WCS
// displacing a fetch or holding the multiplicand, the halted machine
// repeating its first row, and the diagnostic monitors. With those set
// aside the output is bit for bit the row machine's (fast224x_test.cpp).
#pragma once
#include <cstdint>
#include <cstring>

// Optional placement of the per-pass code (on the Mini: ITCM, see
// reverb224x.cpp), e.g. __attribute__((section(...))).
#ifndef FAST224X_HOT
#define FAST224X_HOT
#endif
#ifndef FAST224X_SMALL
#define FAST224X_SMALL
#endif

namespace fast224x {

// Optional time profile: define FAST224X_CYCLES() as a cycle counter read
// (on the Mini, DWT_CYCCNT) to add up where the engine spends its time.
struct Profile {
    uint32_t cpu = 0;    // the 8080 (without the DSP rows it catches up)
    uint32_t jit = 0;    // compiled DSP rows, with their converter work
    uint32_t code = 0;   // of which inside the compiled code
};
inline Profile &profile() {
    static Profile p;
    return p;
}
#ifdef FAST224X_CYCLES
#define FAST224X_START(v) const uint32_t v = FAST224X_CYCLES()
#define FAST224X_ADD(field, v) (::fast224x::profile().field += FAST224X_CYCLES() - (v))
#else
#define FAST224X_START(v) ((void)0)
#define FAST224X_ADD(field, v) ((void)0)
#endif

constexpr int32_t AccMax = 262143, AccMin = -262144;

inline int32_t clamp_acc(int32_t v) {
#if defined(__ARM_ARCH) && __ARM_ARCH >= 6
    int32_t r;
    __asm__("ssat %0, #19, %1" : "=r"(r) : "r"(v));   // [-2^18, 2^18 - 1] = [AccMin, AccMax]
    return r;
#else
    return v > AccMax ? AccMax : (v < AccMin ? AccMin : v);
#endif
}

// One row, ready to run (16 bytes).
struct Row {
    uint16_t low;       // MEMR/MEMW: the complemented offset + 1 (address = cpc + low)
    uint8_t kind;       // what drives the bus (K_*); K_SPECIAL: see bus_kind
    uint8_t bus_kind;   // the K_* of a K_SPECIAL row
    uint8_t flags;      // F_*
    uint8_t regs;       // wa | ra << 4
    uint8_t channels;   // WR_DA: DAC selects (only if F_DAC)
    uint8_t input;      // the converter input action on this row's clock (IN_*)
    int16_t m;          // +-(8*c5 + 4*c4 + 2*c3 + c2): the product's whole-operand part, signed
    int8_t c1, c0;      // +-c1, +-c0
    int32_t keep;       // -1: ACC keeps T; 0: ZERO clears it
};
static_assert(sizeof(Row) == 16, "a Row is 16 bytes");

enum : uint8_t { K_NONE = 0, K_RR = 1, K_XREG = 2, K_ADC = 3, K_MEMW = 4, K_MEMR = 5, K_SPECIAL = 6 };

enum : uint8_t {
    F_XFER = 1, F_SHIFTING = 2, F_DAC = 4, F_XREG = 8, F_INPUT = 16,
    F_SPECIAL = F_SHIFTING | F_DAC | F_XREG | F_INPUT,   // the rare paths
};

enum : uint8_t { IN_HOLD = 0, IN_LOAD_L = 2, IN_LOAD_R = 3, IN_SHIFT = 4 };

struct Dac {
    uint16_t code = 0x800;  // 12-bit offset binary (as Converter::dac_code)
    uint8_t gain = 12;      // 12..15
};

// The 224X's microinstruction layout (decode_224x).
inline unsigned bits(uint32_t w, unsigned hi, unsigned lo) {
    return w >> lo & ((1u << (hi - lo + 1)) - 1);
}

class Machine {
public:
    uint32_t wcs[128] = {};
    uint16_t *memory = nullptr;     // 65536 words, supplied by the owner (SDRAM on the Mini)

    // Data path state.
    uint16_t R[4] = {};
    int16_t RR = 0;
    int32_t ACC = -1;
    int32_t pending = 0;            // the previous row's full product, signed
    int32_t operand = 0;            // the multiplicand register after the row (y >> 2)
    uint16_t cpc = 1;
    uint16_t xreg_from_cpu = 0, xreg_to_cpu = 0;

    // Converter input state.
    uint16_t input_sample = 0;
    uint8_t input_gain = 0;
    // Pins, set before a pass.
    unsigned adc_left = 0, adc_right = 0, gain_left = 0, gain_right = 0;

    // The four DAC holds, as last written this pass.
    Dac dac[4];
    uint8_t dac_written = 0;        // bit c: channel c got a new code this pass

    // The pass: rows 0..length-1 (pc order), and whether it has a RESET.
    Row rows[128];
    uint8_t coefficient[128] = {};  // per row, for the keep-shifting path
    bool negative[128] = {};
    unsigned length = 0;
    bool has_reset = false;
    bool first_pass = true;
    bool converter_periodic = true; // false: the DAC plan is approximate (see plan_converter)         // the power-up pass: no CPC step, scan one address ahead

    void compile() {
        unsigned reset_row = 128;
        for (unsigned pc = 0; pc < 128; pc++) {
            uint32_t w = wcs[pc];
            if (bits(w, 17, 16) == 1 && (w >> 3 & 1)) {
                reset_row = pc;
                break;
            }
        }
        has_reset = reset_row < 127;
        length = has_reset ? reset_row + 2 : 128;
        for (unsigned pc = 0; pc < length; pc++) {
            decode_row(pc);
        }
        plan_converter();
    }

    // A single WCS row changed and the pass shape did not: recompile just it.
    // Returns false when the whole pass must be recompiled.
    bool patch_row(unsigned pc, uint32_t old_word) {
        uint32_t w = wcs[pc];
        // The op, and OPER's low half (source, DAC selects, WR_DA, WR_XREG,
        // keep-shifting, RESET), shape the pass; a coefficient, offset,
        // register or XFER/ZERO change does not.
        bool oper = bits(w, 17, 16) == 1 || bits(old_word, 17, 16) == 1;
        if (((w ^ old_word) & (0x3u << 16)) != 0 || (oper && ((w ^ old_word) & 0xffffu) != 0)) {
            return false;
        }
        if (pc < length) {
            uint8_t keep_flags = rows[pc].flags & (F_DAC | F_INPUT);
            uint8_t keep_input = rows[pc].input;
            decode_row(pc);
            rows[pc].flags = uint8_t((rows[pc].flags & ~(F_DAC | F_INPUT)) | keep_flags);
            rows[pc].input = keep_input;
            mark_special(rows[pc]);
        }
        return true;
    }

    // One pass. Returns the number of rows run.
    unsigned run_pass() {
        begin_pass();
        run_rows(rows, rows + length);
        end_pass();
        return length;
    }

    // A pass in pieces (the host runs rows up to the CPU's time when the CPU
    // looks): begin_pass(), run_rows() over consecutive ranges, end_pass().
    FAST224X_HOT void begin_pass() {
        dac_written = 0;
        if (!first_pass && has_reset) {
            cpc++;
        }
    }

    void end_pass() {
        first_pass = false;
    }

    // The halted DSP: its program counter holds at 0 and the T&C keeps
    // executing row 0 (with no RESET, the position counter stands).
    void run_halted(unsigned count) {
        if (length == 0) {
            return;
        }
        for (unsigned i = 0; i < count; i++) {
            run_rows(rows, rows + 1);
        }
    }

    void run_rows(const Row *first, const Row *end) {
        uint16_t *const mem = memory;
        const uint16_t c = cpc;
        int32_t acc = ACC, pend = pending, opnd = operand;
        int32_t rr = RR;
        int32_t reg[4] = {int16_t(R[0]), int16_t(R[1]), int16_t(R[2]), int16_t(R[3])};
        const Row *r = first;
        for (; r != end; r++) {
            // The bus (sign-extended: the register file only feeds the multiplier).
            int32_t bus;
            const unsigned kind = r->kind;
            if (kind == K_MEMR) {
                bus = int16_t(mem[uint16_t(c + r->low)]);
            } else if (kind == K_MEMW) {
                bus = int16_t(rr);
                mem[uint16_t(c + r->low)] = uint16_t(bus);
            } else if (kind == K_SPECIAL) {
                bus = int16_t(special_bus(*r, rr, c));
            } else if (kind == K_RR) {
                bus = int16_t(rr);
            } else if (kind == K_XREG) {
                bus = int16_t(xreg_from_cpu);
            } else if (kind == K_ADC) {
                bus = int16_t(input_sample);
            } else {
                bus = 0;
            }
            reg[r->regs & 15] = bus;
            int32_t t = clamp_acc(acc + pend);
            if (r->flags & F_XFER) {
                rr = t >> 3;
            }
            acc = t & r->keep;
            // This row's multiply, finished next row.
            if (__builtin_expect(r->flags & F_SHIFTING, 0)) {
                pend = shifted_product(*r, opnd);
            } else {
                int32_t v = reg[r->regs >> 4];
                pend = v * r->m + r->c1 * (v >> 1) + r->c0 * (v >> 2);
                opnd = v * 2;
            }
        }
        ACC = acc;
        pending = pend;
        operand = opnd;
        RR = int16_t(rr);
        for (int i = 0; i < 4; i++) R[i] = uint16_t(reg[i]);
    }

    // The bus of a row whose bus is not memory or RR (a converter, DAC or
    // XREG row), with its side effects: for compiled code (jit224x.hpp).
    uint32_t rare_bus(unsigned pc, int32_t rr) {
        const Row &r = rows[pc];
        if (r.kind == K_SPECIAL) return special_bus(r, rr, uint16_t(cpc));
        if (r.kind == K_XREG) return xreg_from_cpu;
        if (r.kind == K_ADC) return input_sample;
        return 0;
    }

    // A converter clock on its own (compiled code runs the clocks of a range
    // before its rows: the input path does not depend on the data).
    void converter_clock(uint8_t action) {
        clock_input(action);
    }

private:
    void decode_row(unsigned pc) {
        uint32_t w = wcs[pc];
        Row &r = rows[pc];
        unsigned op = bits(w, 17, 16);
        bool oper = op == 1;
        unsigned c = bits(w, 31, 26);
        int sign = (w >> 23 & 1) ? -1 : 1;
        coefficient[pc] = uint8_t(c);
        negative[pc] = sign < 0;
        r.m = int16_t(sign * int(8 * (c >> 5 & 1) + 4 * (c >> 4 & 1) + 2 * (c >> 3 & 1) + (c >> 2 & 1)));
        r.c1 = int8_t(sign * int(c >> 1 & 1));
        r.c0 = int8_t(sign * int(c & 1));
        r.low = uint16_t(bits(w, 15, 0) + 1);
        r.bus_kind = K_NONE;
        if (op == 2) {
            r.kind = K_MEMW;
        } else if (op == 3) {
            r.kind = K_MEMR;
        } else if (oper) {
            r.kind = uint8_t(bits(w, 13, 12));   // K_NONE, K_RR, K_XREG, K_ADC
        } else {
            r.kind = K_NONE;
        }
        r.regs = uint8_t(bits(w, 19, 18) | bits(w, 21, 20) << 4);
        r.channels = uint8_t((w >> 11 & 1) | (w >> 10 & 1) << 1 | (w >> 9 & 1) << 2 | (w >> 8 & 1) << 3);
        uint8_t f = 0;
        if (w >> 24 & 1) f |= F_XFER;
        if (oper && (w >> 4 & 1)) f |= F_SHIFTING;
        if (oper && (w >> 6 & 1)) f |= F_XREG;
        r.flags = f;
        r.keep = (w >> 25 & 1) ? 0 : -1;
        r.input = IN_HOLD;
    }

    // A row with a rare part (converter clock, DAC, XREG) runs special_bus().
    static void mark_special(Row &r) {
        uint8_t base = r.kind == K_SPECIAL ? r.bus_kind : r.kind;
        if (r.flags & (F_DAC | F_XREG | F_INPUT)) {
            r.kind = K_SPECIAL;
            r.bus_kind = base;
        } else {
            r.kind = base;
            r.bus_kind = K_NONE;
        }
    }

    // The rare rows: a converter clock that loads or shifts, a WR_DA word
    // that reaches the DAC, a WR_XREG. Returns the bus.
    uint32_t special_bus(const Row &r, int32_t rr, uint16_t cpc) {
        // The DAC latch takes the bus as it was before the converter clock:
        // an RD_AD row that also writes the DAC sends the previous sample.
        uint16_t sample_before = input_sample;
        if (r.flags & F_INPUT) {
            clock_input(r.input);
        }
        uint32_t bus = 0;
        switch (r.bus_kind) {
            case K_MEMW:
                bus = uint16_t(rr);
                memory[uint16_t(cpc + r.low)] = uint16_t(bus);
                break;
            case K_MEMR:
                bus = memory[uint16_t(cpc + r.low)];
                break;
            case K_RR:
                bus = uint16_t(rr);
                break;
            case K_XREG:
                bus = xreg_from_cpu;
                break;
            case K_ADC:
                bus = input_sample;
                break;
            default:
                break;
        }
        if (r.flags & F_DAC) {
            to_dac(r.bus_kind == K_ADC ? sample_before : uint16_t(bus), r.channels);
        }
        if (r.flags & F_XREG) {
            xreg_to_cpu = uint16_t(bus);
        }
        return bus;
    }

    // Keep-shifting: the multiplicand register shifts on from where the
    // last multiply left it (operand = y >> 2 after a row; two more clocks
    // to this row's load edge) instead of loading.
    int32_t shifted_product(const Row &r, int32_t &operand) {
        unsigned pc = unsigned(&r - rows);
        unsigned c = coefficient[pc];
        int32_t y = operand >> 4;
        int32_t p = int32_t(c >> 5 & 1) * y + int32_t(c >> 4 & 1) * (y >> 1) + int32_t(c >> 3 & 1) * (y >> 2) +
                    int32_t(c >> 2 & 1) * (y >> 3) + int32_t(c >> 1 & 1) * (y >> 4) + int32_t(c & 1) * (y >> 5);
        operand = y >> 2;
        return negative[pc] ? -p : p;
    }

    // The FPC timing ROM (lexicon224x.hpp timing_rom), the parts used here.
    static bool rom_load(unsigned a) {
        return a < 100 && a % 50 >= 38 && a % 50 < 40;
    }
    static bool rom_ch1(unsigned a) {
        if (a >= 100) return false;
        unsigned position = (a + 1) % 100;
        return position >= 4 && position < 54;
    }

    // The converter's data-independent control over a steady pass: the
    // scan address of each row, the input actions, and which WR_DA words
    // reach the DAC (a word waiting in the latch can be overwritten).
    void plan_converter() {
        // Scan addresses. A steady pass with a RESET: row k scans address k
        // (the flush row's clock restarts the count). Without one the count
        // saturates and the input path never loads.
        // Input actions: the clock at address a loads if rom_load(a); the
        // multiplexer follows CH1 as the previous clock published it.
        for (unsigned k = 0; k < length; k++) {
            unsigned a = has_reset ? k : 255;
            Row &r = rows[k];
            r.flags &= uint8_t(~F_INPUT);
            r.input = IN_HOLD;
            if (a < 255 && rom_load(a)) {
                bool ch1 = a > 0 ? rom_ch1(a - 1) : rom_ch1(length - 1);
                // The first of the two load clocks finds the gain counter idle
                // (a nibble shift); the second loads the code.
                r.input = ch1 ? IN_LOAD_R : IN_LOAD_L;
                r.flags |= F_INPUT;
            } else if (a < 255 && a % 50 >= 40 && a % 50 < 44 && a < 100) {
                r.input = IN_SHIFT;
                r.flags |= F_INPUT;
            }
        }
        // The DAC side: busy for 22 clocks after a word is taken; a word
        // written while one waits replaces it. Run three passes so the
        // state wraps, and mark the WR_DA rows of the last whose word is taken.
        bool busy = false, waiting = false;
        unsigned age = 0;
        int waiting_pass = -1, waiting_row = -1;
        bool taken[128] = {};
        unsigned start_age[4] = {};
        bool start_busy[4] = {}, start_waiting[4] = {};
        for (int pass = 0; pass < 4; pass++) {
            start_age[pass] = age;
            start_busy[pass] = busy;
            start_waiting[pass] = waiting;
            for (unsigned k = 0; k < length; k++) {
                uint32_t w = wcs[k];
                bool wr_da = bits(w, 17, 16) == 1 && (w >> 7 & 1);
                // clock_converter: start a waiting word, or advance.
                if (!busy && waiting) {
                    busy = true;
                    age = 0;
                    waiting = false;
                    if (waiting_pass == 2) taken[waiting_row] = true;
                } else if (busy) {
                    age++;
                    if (age == 22) busy = false;
                }
                if (wr_da) {
                    waiting = true;
                    waiting_pass = pass;
                    waiting_row = int(k);
                }
            }
        }
        // A program that writes the DAC faster than it converts drifts from
        // pass to pass: no fixed plan fits it (no factory program does this).
        converter_periodic = start_age[2] == start_age[3] && start_busy[2] == start_busy[3] &&
                             start_waiting[2] == start_waiting[3];
        for (unsigned k = 0; k < length; k++) {
            if (taken[k]) rows[k].flags |= F_DAC;
            else rows[k].flags &= uint8_t(~F_DAC);
            mark_special(rows[k]);
        }
    }

    // move_input and the gain counter, on the rows that can change them.
    FAST224X_HOT void clock_input(uint8_t action) {
        bool shifting = (input_gain >> 2) & 1;
        if (action == IN_SHIFT) {
            if (shifting) {
                input_sample = uint16_t(input_sample << 1);
                input_gain = uint8_t((input_gain + 1) & 15);
            }
            return;
        }
        // A load clock (IN_LOAD_L / IN_LOAD_R): the first of the pair finds the
        // gain counter idle and nibble-shifts; the second loads the code.
        bool right = action == IN_LOAD_R;
        unsigned adc = right ? adc_right : adc_left;
        unsigned g = right ? gain_right : gain_left;
        if (shifting) {
            input_sample = uint16_t(int16_t(uint16_t(adc << 4)) >> 4);
        } else {
            input_sample = uint16_t(0x8888 | (input_sample >> 1 & 0x7777));
        }
        input_gain = uint8_t(12 | g);
    }

public:
    // The DAC: a word normalized by up to three left shifts (shifting in ones).
    FAST224X_HOT void to_dac(uint16_t word, uint8_t channels) {
        uint16_t v = word;
        uint8_t g = 12;
        while (g < 15 && ((v >> 15) & 1) == ((v >> 14) & 1)) {
            v = uint16_t(v << 1 | 1);
            g++;
        }
        Dac d;
        d.code = uint16_t((!((v >> 15) & 1)) << 11 | ((v >> 4) & 0x7ff));
        d.gain = g;
        for (unsigned c = 0; c < 4; c++) {
            if (channels >> c & 1) {
                dac[c] = d;
                dac_written |= uint8_t(1u << c);
#ifdef FAST224X_LOG
                FAST224X_LOG(c, d);
#endif
            }
        }
    }
};

}  // namespace fast224x
