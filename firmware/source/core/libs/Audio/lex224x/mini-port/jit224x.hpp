// The 224X pass compiled to Thumb-2 (Cortex-M7, ARMv7E-M), for the Mini.
//
// fast224x::Machine::run_rows() interprets a pass: about 40 instructions a
// row on the M7. Here each row becomes straight-line code, about 13
// instructions for a memory row, with no dispatch. Per-row data that the
// firmware rewrites while a program runs (the coefficients, and the delay
// offsets of modulated taps) is read from a table, so a WCS write that
// changes only those updates the table and leaves the code alone. Any other
// change (a program load) recompiles the pass.
//
// Converter, DAC and XREG rows run without a call: the input path does not
// depend on the data, so run() clocks the converter for a range's rows
// before the code runs and leaves each ADC/XREG row's bus in a slot the
// code loads; a row whose bus goes to the DAC or XREG stores it to its slot,
// and run() sends those in row order after the code. Keep-shifting rows (and
// the row before one) call back into the interpreter for that one row; a
// range is split at such a row when it is also a converter row, so the
// side effects stay in order.
//
// Registers inside a pass:
//   r1-r4  R0..R3 (sign-extended)   r5 ACC   r6 the pending product   r7 RR
//   r8     delay memory base         r9 CPC   r12 the context (Jit*)
//   r0, r10, r11, lr  scratch
//
// A range of rows [a, b) runs by entering at row a and, for b < length,
// patching row b's first instruction (always a 32-bit LDRD) into a branch
// to the exit for the call. jit224x_test.cpp checks it against the
// interpreter under qemu-arm.
#pragma once
#include "fast224x.hpp"
#include <cstddef>
#include <cstdint>

namespace fast224x {

class Jit {
public:
    // Laid out for the generated code: the row table first (LDRD reaches
    // 1020 bytes), then the state block (LDM/STM).
    struct RowData {
        uint32_t low_c0;    // bits 0-15 the offset + 1, bits 16-31 +-c0
        uint32_t m_c1;      // bits 0-15 +-m, bits 16-31 +-c1
    };
    RowData table[128];
    // The bus of each converter/XREG row (offset 1024: in LDRSH/STRH reach).
    int16_t slot[128];
    // State, in register order r1..r9 (stm/ldm): R0-R3, ACC, pending, RR, memory, CPC.
    int32_t r[4];
    int32_t acc, pend, rr;
    uint16_t *mem;
    uint32_t cpc;
    // For the callback.
    Machine *machine;
    void (*callback)(Jit *, unsigned row);
    uint32_t (*rare)(Machine *, unsigned row, int32_t rr);
    uint32_t exit_address;

    // code: executable RAM (ITCM on the Mini), `capacity` bytes, 4-aligned.
    void attach(Machine &m, uint16_t *code, size_t capacity) {
        machine = &m;
        buffer = code;
        capacity_halfwords = capacity / 2;
        callback = &Jit::run_one_row;
        rare = &Jit::rare_bus;
    }

    // How many rows of the pass are converter/XREG rows handled without a call.
    unsigned deferred_rows() const {
        return special_count;
    }

    // Compile the machine's current pass. False if it does not fit.
    bool compile() {
        const Machine &m = *machine;
        n = 0;
        ok = true;
        stale = false;
        length = m.length;
        special_count = 0;
        for (unsigned i = 0; i < length; i++) {
            if (is_rare(m.rows[i])) {
                special_index[special_count++] = uint8_t(i);
            }
        }
        special_index[special_count] = 128;
        for (unsigned i = 0; i < 128; i++) {
            baked[i] = m.wcs[i] & kBakedBits;
            update_row(i);
        }
        // Entry: push {r4-r11, lr}; r12 = r0 (ctx); lr = r1 (row address);
        // ldm state; bx lr.
        entry_offset = n;
        emit16(0xE92D); emit16(0x4FF8);                // push.w {r3-r11, lr} (8-byte aligned)
        emit16(0x4684);                                // mov r12, r0
        emit16(0x468E);                                // mov lr, r1
        add_imm(0, 12, offsetof(Jit, r));              // r0 = &r[0]
        emit16(0xE890); emit16(0x03FE);                // ldmia r0, {r1-r9}
        emit16(0x4770);                                // bx lr
        align4();
        // Exit: stm state; pop.
        exit_offset = n;
        add_imm(0, 12, offsetof(Jit, r));
        emit16(0xE880); emit16(0x03FE);                // stmia r0, {r1-r9}
        emit16(0xE8BD); emit16(0x8FF8);                // pop.w {r3-r11, pc}
        align4();
        for (unsigned i = 0; i < length && ok; i++) {
            row_offset[i] = n;
            emit_row(i);
        }
        row_offset[length] = n;
        branch_to_exit();                              // the pass end
        exit_address = uint32_t(reinterpret_cast<uintptr_t>(buffer + exit_offset)) | 1;
        return ok;
    }

    // Refresh one row's table entry (its coefficient or offset changed).
    FAST224X_HOT void update_row(unsigned i) {
        uint32_t w = machine->wcs[i];
        // Registers and XFER/ZERO are in the code: a change there means
        // compiling the pass again (before the next rows run).
        if ((w & kBakedBits) != baked[i]) {
            stale = true;
        }
        unsigned c = w >> 26 & 63;
        int sign = (w >> 23 & 1) ? -1 : 1;
        int m = sign * int(8 * (c >> 5 & 1) + 4 * (c >> 4 & 1) + 2 * (c >> 3 & 1) + (c >> 2 & 1));
        int c1 = sign * int(c >> 1 & 1);
        int c0 = sign * int(c & 1);
        table[i].low_c0 = uint32_t(uint16_t((w & 0xffff) + 1)) | uint32_t(uint16_t(int16_t(c0))) << 16;
        table[i].m_c1 = uint32_t(uint16_t(int16_t(m))) | uint32_t(uint16_t(int16_t(c1))) << 16;
    }

    // Run rows [a, b) of the compiled pass on the machine's state.
    FAST224X_HOT FAST224X_SMALL void run(unsigned a, unsigned b) {
        if (a >= b) {
            return;
        }
        if (stale) {
            compile();
        }
        FAST224X_START(t_run);
        // The converter/XREG rows in [a, b), in order; split after a
        // callback row that has converter work (the interpreter does it).
        unsigned k = 0;
        while (special_index[k] < a) k++;
        while (a < b) {
            unsigned first = k;
            unsigned end = b;
            while (special_index[k] < b) {
                unsigned i = special_index[k];
                if (via_callback[i]) {
                    // The rows before it first (their DAC/XREG writes come
                    // before its own), then it alone.
                    end = i > a ? i : i + 1;
                    break;
                }
                k++;
            }
            unsigned last = k;          // [first, last): deferred rows of this segment
            if (end < b && special_index[k] < end) k++;   // past the callback row
            Machine &m = *machine;
            for (unsigned s = first; s < last; s++) {
                unsigned i = special_index[s];
                const Row &row = m.rows[i];
                before[i] = m.input_sample;
                if (row.flags & F_INPUT) {
                    m.converter_clock(row.input);
                }
                unsigned base = row.kind == K_SPECIAL ? row.bus_kind : row.kind;
                if (base == K_ADC) slot[i] = int16_t(m.input_sample);
                else if (base == K_XREG) slot[i] = int16_t(m.xreg_from_cpu);
            }
            run_range(a, end);
            for (unsigned s = first; s < last; s++) {
                unsigned i = special_index[s];
                const Row &row = m.rows[i];
                if (row.kind != K_SPECIAL) continue;
                if (row.flags & F_DAC) {
                    m.to_dac(row.bus_kind == K_ADC ? before[i] : uint16_t(slot[i]), row.channels);
                }
                if (row.flags & F_XREG) {
                    m.xreg_to_cpu = uint16_t(slot[i]);
                }
            }
            a = end;
        }
        FAST224X_ADD(jit, t_run);
    }

    size_t code_bytes() const {
        return size_t(n) * 2;
    }

    // Make freshly written code visible to instruction fetch. ITCM has no
    // cache; a barrier is enough. Under qemu (the test), the kernel's
    // cacheflush call.
    static void sync_code(void *start, size_t bytes);

private:
    uint16_t *buffer = nullptr;
    size_t capacity_halfwords = 0;
    unsigned n = 0;              // halfwords emitted
    bool ok = true;
    unsigned length = 0;
    unsigned entry_offset = 0, exit_offset = 0;
    unsigned row_offset[129] = {};
    bool via_callback[128] = {};
    static constexpr uint32_t kBakedBits = 0xfu << 18 | 3u << 24;   // RA, WA, XFER, ZERO
    uint32_t baked[128] = {};
    bool stale = false;

    unsigned special_count = 0;
    uint8_t special_index[129] = {};
    uint16_t before[128] = {};

    static bool is_rare(const Row &r) {
        return r.kind == K_SPECIAL || r.kind == K_XREG || r.kind == K_ADC;
    }

    FAST224X_HOT void run_range(unsigned a, unsigned b) {
        load_state();
        uint16_t saved[2] = {0, 0};
        bool patched = b < length;
        if (patched) {
            uint16_t *at = buffer + row_offset[b];
            saved[0] = at[0];
            saved[1] = at[1];
            write_branch(row_offset[b], exit_offset);
            sync_code(at, 4);
        }
        using Entry = void (*)(Jit *, uint32_t);
        Entry entry = reinterpret_cast<Entry>(reinterpret_cast<uintptr_t>(buffer + entry_offset) | 1);
        FAST224X_START(t_code);
        entry(this, uint32_t(reinterpret_cast<uintptr_t>(buffer + row_offset[a])) | 1);
        FAST224X_ADD(code, t_code);
        if (patched) {
            uint16_t *at = buffer + row_offset[b];
            at[0] = saved[0];
            at[1] = saved[1];
            sync_code(at, 4);
        }
        store_state();
        // The multiplicand register after the last row: a compiled row leaves
        // it implicit (2 x its read register), a callback row has set it.
        const Row &last = machine->rows[b - 1];
        if (!via_callback[b - 1]) {
            machine->operand = int16_t(r[last.regs >> 4]) * 2;
        }
    }

    void load_state() {
        const Machine &m = *machine;
        for (int i = 0; i < 4; i++) r[i] = int16_t(m.R[i]);
        acc = m.ACC;
        pend = m.pending;
        rr = m.RR;
        mem = m.memory;
        cpc = m.cpc;
    }
    void store_state() {
        Machine &m = *machine;
        for (int i = 0; i < 4; i++) m.R[i] = uint16_t(r[i]);
        m.ACC = acc;
        m.pending = pend;
        m.RR = int16_t(rr);
        // The multiplicand register (for a keep-shifting row that follows):
        // the code leaves it implicit; the callback keeps it when needed.
    }

    // The callback: one row through the interpreter, on the state block.
    static void run_one_row(Jit *j, unsigned row) {
        Machine &m = *j->machine;
        for (int i = 0; i < 4; i++) m.R[i] = uint16_t(j->r[i]);
        m.ACC = j->acc;
        m.pending = j->pend;
        m.RR = int16_t(j->rr);
        m.run_rows(m.rows + row, m.rows + row + 1);
        for (int i = 0; i < 4; i++) j->r[i] = int16_t(m.R[i]);
        j->acc = m.ACC;
        j->pend = m.pending;
        j->rr = m.RR;
    }

    static uint32_t rare_bus(Machine *m, unsigned row, int32_t rr) {
        return m->rare_bus(row, rr);
    }

    // ---- emission --------------------------------------------------------------
    void emit16(uint32_t h) {
        if (n >= capacity_halfwords) {
            ok = false;
            return;
        }
        buffer[n++] = uint16_t(h);
    }
    void emit32(uint32_t first, uint32_t second) {
        emit16(first);
        emit16(second);
    }
    void align4() {
        if (n & 1) emit16(0xBF00);   // nop
    }
    // ADDW rd, rn, #imm12
    void add_imm(unsigned rd, unsigned rn, unsigned imm) {
        emit32(0xF200 | rn | ((imm >> 11) & 1) << 10, ((imm >> 8) & 7) << 12 | rd << 8 | (imm & 0xff));
    }
    void write_branch(unsigned from, unsigned to) {
        // B.W (T4): target = from + 4 + offset (bytes)
        int32_t offset = int32_t(to) * 2 - (int32_t(from) * 2 + 4);
        uint32_t s = offset < 0 ? 1 : 0;
        uint32_t imm11 = (uint32_t(offset) >> 1) & 0x7ff;
        uint32_t imm10 = (uint32_t(offset) >> 12) & 0x3ff;
        uint32_t i1 = (uint32_t(offset) >> 23) & 1, i2 = (uint32_t(offset) >> 22) & 1;
        uint32_t j1 = (~(i1 ^ s)) & 1, j2 = (~(i2 ^ s)) & 1;
        buffer[from] = uint16_t(0xF000 | s << 10 | imm10);
        buffer[from + 1] = uint16_t(0x9000 | j1 << 13 | j2 << 11 | imm11);
    }
    void branch_to_exit() {
        if (n + 2 > capacity_halfwords) {
            ok = false;
            return;
        }
        write_branch(n, exit_offset);
        n += 2;
    }

    // A row. Every row starts with the 32-bit LDRD r10, r11, [r12, #8*i]
    // (the patch point for a range end).
    void emit_row(unsigned i) {
        const Machine &m = *machine;
        const Row &row = m.rows[i];
        uint32_t w = m.wcs[i];
        bool keep_next = (m.rows[(i + 1) % length].flags & F_SHIFTING) != 0;   // (row 0 follows the last)
        if ((row.flags & F_SHIFTING) || keep_next) {
            via_callback[i] = true;
            // ldrd (patch point, unused); str r12 -> stack; stm state; call; ldm; restore r12.
            emit32(0xE9DC, 0xAB00 | (2 * i));                         // ldrd r10, r11, [r12, #8i]
            add_imm(0, 12, offsetof(Jit, r));
            emit32(0xE880, 0x03FE);                                    // stmia r0, {r1-r9}
            emit32(0xF84D, 0xCD08);                                    // str r12, [sp, #-8]!
            emit16(0x4660);                                            // mov r0, r12
            load_imm(1, i);                                            // r1 = row
            emit32(0xF8DC, 0x2000 | offsetof(Jit, callback));          // ldr r2, [r12, #callback]
            emit16(0x4790);                                            // blx r2
            emit32(0xF85D, 0xCB08);                                    // ldr r12, [sp], #8
            add_imm(0, 12, offsetof(Jit, r));
            emit32(0xE890, 0x03FE);                                    // ldmia r0, {r1-r9}
            return;
        }
        via_callback[i] = false;
        unsigned wa = 1 + (row.regs & 15), ra = 1 + (row.regs >> 4);
        emit32(0xE9DC, 0xAB00 | (2 * i));                             // ldrd r10, r11, [r12, #8i]
        switch (row.kind) {
            case K_MEMR:
                emit32(0xFA19, 0xF080 | 14 << 8 | 10);                 // uxtah lr, r9, r10
                emit32(0xFA1F, 0xF080 | 14 << 8 | 14);                 // uxth lr, lr
                emit32(0xF938, wa << 12 | 1 << 4 | 14);                // ldrsh rW, [r8, lr, lsl #1]
                break;
            case K_MEMW:
                emit32(0xFA19, 0xF080 | 14 << 8 | 10);                 // uxtah lr, r9, r10
                emit32(0xFA1F, 0xF080 | 14 << 8 | 14);                 // uxth lr, lr
                emit32(0xF828, 7 << 12 | 1 << 4 | 14);                 // strh r7, [r8, lr, lsl #1]
                emit32(0xEA4F, wa << 8 | 7);                           // mov.w rW, r7
                break;
            case K_RR:
                emit32(0xEA4F, wa << 8 | 7);                           // mov.w rW, r7
                break;
            case K_SPECIAL:
            case K_XREG:
            case K_ADC:
                emit_rare(i, row, wa);
                break;
            default:
                emit32(0xF04F, wa << 8);                               // mov.w rW, #0
                break;
        }
        emit32(0xEB05, 5 << 8 | 6);                                    // add.w r5, r5, r6
        emit32(0xF305, 5 << 8 | 18);                                   // ssat r5, #19, r5
        if (w >> 24 & 1) {
            emit32(0xEA4F, 7 << 8 | 3 << 6 | 2 << 4 | 5);              // asr.w r7, r5, #3
        }
        if (w >> 25 & 1) {
            emit32(0xF04F, 5 << 8);                                    // mov.w r5, #0
        }
        // pend = R*m + c1*(R>>1) + c0*(R>>2)
        emit32(0xFB10 | ra, 0xF000 | 6 << 8 | 11);                     // smulbb r6, rA, r11
        emit32(0xEA4F, 14 << 8 | 1 << 6 | 2 << 4 | ra);                // asr.w lr, rA, #1
        emit32(0xFB10 | 11, 6 << 12 | 6 << 8 | 1 << 5 | 14);           // smlatb r6, r11, lr, r6
        emit32(0xEA4F, 14 << 8 | 2 << 6 | 2 << 4 | ra);                // asr.w lr, rA, #2
        emit32(0xFB10 | 10, 6 << 12 | 6 << 8 | 1 << 5 | 14);           // smlatb r6, r10, lr, r6
    }

    // A converter/XREG row: an ADC or XREG bus comes from its slot (run()
    // filled it); any other bus is made as usual and stored to the slot
    // when the DAC or XREG takes it.
    void emit_rare(unsigned i, const Row &row, unsigned wa) {
        unsigned base = row.kind == K_SPECIAL ? row.bus_kind : row.kind;
        unsigned at = offsetof(Jit, slot) + 2 * i;
        switch (base) {
            case K_ADC:
            case K_XREG:
                emit32(0xF9B0 | 12, wa << 12 | at);                    // ldrsh.w rW, [r12, #slot+2i]
                return;
            case K_MEMR:
                emit32(0xFA19, 0xF080 | 14 << 8 | 10);                 // uxtah lr, r9, r10
                emit32(0xFA1F, 0xF080 | 14 << 8 | 14);                 // uxth lr, lr
                emit32(0xF938, wa << 12 | 1 << 4 | 14);                // ldrsh rW, [r8, lr, lsl #1]
                break;
            case K_MEMW:
                emit32(0xFA19, 0xF080 | 14 << 8 | 10);                 // uxtah lr, r9, r10
                emit32(0xFA1F, 0xF080 | 14 << 8 | 14);                 // uxth lr, lr
                emit32(0xF828, 7 << 12 | 1 << 4 | 14);                 // strh r7, [r8, lr, lsl #1]
                emit32(0xEA4F, wa << 8 | 7);                           // mov.w rW, r7
                break;
            case K_RR:
                emit32(0xEA4F, wa << 8 | 7);                           // mov.w rW, r7
                break;
            default:
                emit32(0xF04F, wa << 8);                               // mov.w rW, #0
                break;
        }
        if (row.flags & (F_DAC | F_XREG)) {
            emit32(0xF8A0 | 12, wa << 12 | at);                        // strh.w rW, [r12, #slot+2i]
        }
    }

    void load_imm(unsigned rd, unsigned v) {
        emit32(0xF04F | ((v >> 11) & 1) << 10, ((v >> 8) & 7) << 12 | rd << 8 | (v & 0xff));   // mov.w rd, #v (v < 256)
    }

};

#if defined(JIT224X_QEMU)
// Linux on ARM (the qemu test): the kernel's cacheflush.
inline void Jit::sync_code(void *start, size_t bytes) {
    register long r0 __asm__("r0") = long(start);
    register long r1 __asm__("r1") = long(start) + long(bytes);
    register long r2 __asm__("r2") = 0;
    register long r7 __asm__("r7") = 0xf0002;
    __asm__ volatile("svc 0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r7) : "memory");
}
#elif defined(__arm__)
// The Mini: code in ITCM (no cache between the data and instruction sides).
inline void Jit::sync_code(void *, size_t) {
    __asm__ volatile("dsb\n isb" ::: "memory");
}
#else
// Not an ARM build: the Jit is never run (the host uses the interpreter).
inline void Jit::sync_code(void *, size_t) {}
#endif

}  // namespace fast224x
