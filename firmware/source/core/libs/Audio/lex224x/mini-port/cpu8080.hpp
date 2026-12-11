// An instruction-at-a-time Intel 8080, for the Mini's 224X host
// (fast_host.hpp). The flags follow ../8080/i8080.h (ported from m8080),
// so the firmware sees the same results; cpu8080_test.cpp runs both in
// lockstep on the 224X firmware. Bus timing is not modelled: an
// instruction returns its clock states (the 8080 data sheet's counts).
//
//   template <class Bus> unsigned step(Bus &bus);   // one instruction (or an interrupt)
//   Bus: uint8_t read(uint16_t), void write(uint16_t, uint8_t),
//        uint8_t in(uint8_t), void out(uint8_t, uint8_t)
#pragma once
#include <cstdint>

// Optional placement of step() and interrupt() (e.g. a fast RAM section).
#ifndef CPU8080_HOT
#define CPU8080_HOT
#endif
// The same for the small non-template helpers (a section attribute works there).
#ifndef CPU8080_HELPER
#define CPU8080_HELPER
#endif

namespace cpu8080 {

enum : uint8_t { CF = 1, PF = 4, HF = 16, ZF = 64, SF = 128 };

struct Parity {
    uint8_t szp[256];
    constexpr Parity() : szp() {
        for (unsigned v = 0; v < 256; v++) {
            unsigned p = v;
            p ^= p >> 4;
            p ^= p >> 2;
            p ^= p >> 1;
            uint8_t f = uint8_t(v & SF);
            if (v == 0) f |= ZF;
            if (!(p & 1)) f |= PF;
            szp[v] = f;
        }
    }
};
inline constexpr Parity parity{};

struct Cpu {
    uint8_t a = 0, f = 2, b = 0, c = 0, d = 0, e = 0, h = 0, l = 0;
    uint16_t sp = 0, pc = 0;
    bool inte = false, halted = false;
    bool ei_pending = false;     // EI enables interrupts after the next instruction
    uint8_t last_opcode = 0;

    uint16_t bc() const { return uint16_t(b << 8 | c); }
    uint16_t de() const { return uint16_t(d << 8 | e); }
    uint16_t hl() const { return uint16_t(h << 8 | l); }
    void set_bc(unsigned v) { b = uint8_t(v >> 8); c = uint8_t(v); }
    void set_de(unsigned v) { d = uint8_t(v >> 8); e = uint8_t(v); }
    void set_hl(unsigned v) { h = uint8_t(v >> 8); l = uint8_t(v); }

    // Whether an interrupt request would be taken before the next instruction.
    bool can_interrupt() const { return inte && last_opcode != 0xFB; }

    // Take an interrupt: the SBC's 8238 answers INTA with RST 7.
    template <class Bus> CPU8080_HOT unsigned interrupt(Bus &bus, uint8_t rst_opcode = 0xFF) {
        inte = false;
        halted = false;
        push(bus, pc);
        pc = uint16_t(rst_opcode & 0x38);
        last_opcode = rst_opcode;
        return 11;
    }

    template <class Bus> CPU8080_HOT unsigned step(Bus &bus) {
        if (halted) {
            return 4;
        }
        uint8_t op = bus.read(pc++);
        last_opcode = op;
        switch (op) {
            // ---- data moves -------------------------------------------------
            case 0x40: case 0x41: case 0x42: case 0x43: case 0x44: case 0x45: case 0x47:
            case 0x48: case 0x49: case 0x4A: case 0x4B: case 0x4C: case 0x4D: case 0x4F:
            case 0x50: case 0x51: case 0x52: case 0x53: case 0x54: case 0x55: case 0x57:
            case 0x58: case 0x59: case 0x5A: case 0x5B: case 0x5C: case 0x5D: case 0x5F:
            case 0x60: case 0x61: case 0x62: case 0x63: case 0x64: case 0x65: case 0x67:
            case 0x68: case 0x69: case 0x6A: case 0x6B: case 0x6C: case 0x6D: case 0x6F:
            case 0x78: case 0x79: case 0x7A: case 0x7B: case 0x7C: case 0x7D: case 0x7F:
                reg(op >> 3 & 7) = reg(op & 7);
                return 5;
            case 0x46: case 0x4E: case 0x56: case 0x5E: case 0x66: case 0x6E: case 0x7E:
                reg(op >> 3 & 7) = bus.read(hl());
                return 7;
            case 0x70: case 0x71: case 0x72: case 0x73: case 0x74: case 0x75: case 0x77:
                bus.write(hl(), reg(op & 7));
                return 7;
            case 0x76:   // HLT
                halted = true;
                return 7;
            case 0x06: case 0x0E: case 0x16: case 0x1E: case 0x26: case 0x2E: case 0x3E:
                reg(op >> 3 & 7) = bus.read(pc++);
                return 7;
            case 0x36:
                bus.write(hl(), bus.read(pc++));
                return 10;
            case 0x01: set_bc(imm16(bus)); return 10;
            case 0x11: set_de(imm16(bus)); return 10;
            case 0x21: set_hl(imm16(bus)); return 10;
            case 0x31: sp = imm16(bus); return 10;
            case 0x3A: a = bus.read(imm16(bus)); return 13;
            case 0x32: bus.write(imm16(bus), a); return 13;
            case 0x2A: {
                uint16_t w = imm16(bus);
                l = bus.read(w);
                h = bus.read(uint16_t(w + 1));
                return 16;
            }
            case 0x22: {
                uint16_t w = imm16(bus);
                bus.write(w, l);
                bus.write(uint16_t(w + 1), h);
                return 16;
            }
            case 0x0A: a = bus.read(bc()); return 7;
            case 0x1A: a = bus.read(de()); return 7;
            case 0x02: bus.write(bc(), a); return 7;
            case 0x12: bus.write(de(), a); return 7;
            case 0xEB: {
                uint8_t t = h; h = d; d = t;
                t = l; l = e; e = t;
                return 5;
            }
            case 0xE3: {   // XTHL
                uint8_t lo = bus.read(sp), hi = bus.read(uint16_t(sp + 1));
                bus.write(sp, l);
                bus.write(uint16_t(sp + 1), h);
                l = lo;
                h = hi;
                return 18;
            }
            case 0xF9: sp = hl(); return 5;
            case 0xE9: pc = hl(); return 5;

            // ---- arithmetic and logic -----------------------------------------
            case 0x80: case 0x81: case 0x82: case 0x83: case 0x84: case 0x85: case 0x86: case 0x87:
            case 0x88: case 0x89: case 0x8A: case 0x8B: case 0x8C: case 0x8D: case 0x8E: case 0x8F:
            case 0x90: case 0x91: case 0x92: case 0x93: case 0x94: case 0x95: case 0x96: case 0x97:
            case 0x98: case 0x99: case 0x9A: case 0x9B: case 0x9C: case 0x9D: case 0x9E: case 0x9F:
            case 0xA0: case 0xA1: case 0xA2: case 0xA3: case 0xA4: case 0xA5: case 0xA6: case 0xA7:
            case 0xA8: case 0xA9: case 0xAA: case 0xAB: case 0xAC: case 0xAD: case 0xAE: case 0xAF:
            case 0xB0: case 0xB1: case 0xB2: case 0xB3: case 0xB4: case 0xB5: case 0xB6: case 0xB7:
            case 0xB8: case 0xB9: case 0xBA: case 0xBB: case 0xBC: case 0xBD: case 0xBE: case 0xBF: {
                unsigned src = op & 7;
                uint8_t v = src == 6 ? bus.read(hl()) : reg(src);
                alu(op >> 3 & 7, v);
                return src == 6 ? 7 : 4;
            }
            case 0xC6: case 0xCE: case 0xD6: case 0xDE: case 0xE6: case 0xEE: case 0xF6: case 0xFE:
                alu(op >> 3 & 7, bus.read(pc++));
                return 7;
            case 0x04: case 0x0C: case 0x14: case 0x1C: case 0x24: case 0x2C: case 0x3C:
                reg(op >> 3 & 7) = inr(reg(op >> 3 & 7));
                return 5;
            case 0x05: case 0x0D: case 0x15: case 0x1D: case 0x25: case 0x2D: case 0x3D:
                reg(op >> 3 & 7) = dcr(reg(op >> 3 & 7));
                return 5;
            case 0x34: bus.write(hl(), inr(bus.read(hl()))); return 10;
            case 0x35: bus.write(hl(), dcr(bus.read(hl()))); return 10;
            case 0x03: set_bc(bc() + 1); return 5;
            case 0x13: set_de(de() + 1); return 5;
            case 0x23: set_hl(hl() + 1); return 5;
            case 0x33: sp++; return 5;
            case 0x0B: set_bc(bc() - 1); return 5;
            case 0x1B: set_de(de() - 1); return 5;
            case 0x2B: set_hl(hl() - 1); return 5;
            case 0x3B: sp--; return 5;
            case 0x09: dad(bc()); return 10;
            case 0x19: dad(de()); return 10;
            case 0x29: dad(hl()); return 10;
            case 0x39: dad(sp); return 10;
            case 0x27: daa(); return 4;
            case 0x2F: a = uint8_t(~a); return 4;
            case 0x37: f |= CF; return 4;
            case 0x3F: f ^= CF; return 4;
            case 0x07: { uint8_t x = a; a = uint8_t(x << 1 | x >> 7); f = uint8_t((f & ~CF) | (x >> 7)); return 4; }
            case 0x0F: { uint8_t x = a; a = uint8_t(x >> 1 | x << 7); f = uint8_t((f & ~CF) | (x & 1)); return 4; }
            case 0x17: { uint8_t x = a; a = uint8_t(x << 1 | (f & CF)); f = uint8_t((f & ~CF) | (x >> 7)); return 4; }
            case 0x1F: { uint8_t x = a; a = uint8_t(x >> 1 | (f & CF) << 7); f = uint8_t((f & ~CF) | (x & 1)); return 4; }

            // ---- jumps, calls, returns ---------------------------------------
            case 0xC3: case 0xCB: pc = imm16(bus); return 10;
            case 0xC2: case 0xCA: case 0xD2: case 0xDA: case 0xE2: case 0xEA: case 0xF2: case 0xFA: {
                uint16_t w = imm16(bus);
                if (condition(op >> 3 & 7)) pc = w;
                return 10;
            }
            case 0xCD: case 0xDD: case 0xED: case 0xFD: {
                uint16_t w = imm16(bus);
                push(bus, pc);
                pc = w;
                return 17;
            }
            case 0xC4: case 0xCC: case 0xD4: case 0xDC: case 0xE4: case 0xEC: case 0xF4: case 0xFC: {
                uint16_t w = imm16(bus);
                if (condition(op >> 3 & 7)) {
                    push(bus, pc);
                    pc = w;
                    return 17;
                }
                return 11;
            }
            case 0xC9: case 0xD9: pc = pop(bus); return 10;
            case 0xC0: case 0xC8: case 0xD0: case 0xD8: case 0xE0: case 0xE8: case 0xF0: case 0xF8:
                if (condition(op >> 3 & 7)) {
                    pc = pop(bus);
                    return 11;
                }
                return 5;
            case 0xC7: case 0xCF: case 0xD7: case 0xDF: case 0xE7: case 0xEF: case 0xF7: case 0xFF:
                push(bus, pc);
                pc = uint16_t(op & 0x38);
                return 11;

            // ---- stack ---------------------------------------------------------
            case 0xC5: push(bus, bc()); return 11;
            case 0xD5: push(bus, de()); return 11;
            case 0xE5: push(bus, hl()); return 11;
            case 0xF5: push(bus, uint16_t(a << 8 | f)); return 11;
            case 0xC1: set_bc(pop(bus)); return 10;
            case 0xD1: set_de(pop(bus)); return 10;
            case 0xE1: set_hl(pop(bus)); return 10;
            case 0xF1: {
                uint16_t w = pop(bus);
                a = uint8_t(w >> 8);
                f = uint8_t((w & 0xD5) | 0x02);
                return 10;
            }

            // ---- I/O and control -----------------------------------------------
            case 0xDB: a = bus.in(bus.read(pc++)); return 10;
            case 0xD3: bus.out(bus.read(pc++), a); return 10;
            case 0xF3: inte = false; return 4;
            case 0xFB: inte = true; return 4;
            default:   // 0x00 NOP and its undocumented copies
                return 4;
        }
    }

private:
    uint8_t dummy = 0;
    CPU8080_HELPER uint8_t &reg(unsigned r) {
        switch (r) {
            case 0: return b;
            case 1: return c;
            case 2: return d;
            case 3: return e;
            case 4: return h;
            case 5: return l;
            case 7: return a;
            default: return dummy;
        }
    }
    template <class Bus> CPU8080_HOT uint16_t imm16(Bus &bus) {
        uint8_t lo = bus.read(pc++);
        uint8_t hi = bus.read(pc++);
        return uint16_t(hi << 8 | lo);
    }
    template <class Bus> CPU8080_HOT void push(Bus &bus, uint16_t v) {
        bus.write(--sp, uint8_t(v >> 8));
        bus.write(--sp, uint8_t(v));
    }
    template <class Bus> CPU8080_HOT uint16_t pop(Bus &bus) {
        uint8_t lo = bus.read(sp++);
        uint8_t hi = bus.read(sp++);
        return uint16_t(hi << 8 | lo);
    }
    CPU8080_HELPER bool condition(unsigned cc) const {
        switch (cc) {
            case 0: return !(f & ZF);
            case 1: return f & ZF;
            case 2: return !(f & CF);
            case 3: return f & CF;
            case 4: return !(f & PF);
            case 5: return f & PF;
            case 6: return !(f & SF);
            default: return f & SF;
        }
    }
    void add(uint8_t x, uint8_t y, unsigned cin, bool store) {
        unsigned res = unsigned(x) + y + cin;
        uint8_t fl = uint8_t(0x02 | parity.szp[res & 0xff]);
        if (res >> 8) fl |= CF;
        if (((x & 0x0F) + (y & 0x0F) + cin) >> 4) fl |= HF;
        f = fl;
        if (store) a = uint8_t(res);
    }
    void sub(uint8_t x, uint8_t y, unsigned bin, bool store) {
        int res = int(x) - int(y) - int(bin);
        int low = int(x & 0x0F) - int(y & 0x0F) - int(bin);
        uint8_t fl = uint8_t(0x02 | parity.szp[uint8_t(res)]);
        if (res < 0) fl |= CF;
        if (low >= 0) fl |= HF;
        f = fl;
        if (store) a = uint8_t(res);
    }
    CPU8080_HELPER void alu(unsigned kind, uint8_t t) {
        unsigned cy = f & CF;
        uint8_t x = a;
        switch (kind) {
            case 0: add(x, t, 0, true); break;
            case 1: add(x, t, cy, true); break;
            case 2: sub(x, t, 0, true); break;
            case 3: sub(x, t, cy, true); break;
            case 4:
                a = x & t;
                f = uint8_t(0x02 | parity.szp[a] | (((x | t) & 0x08) ? HF : 0));
                break;
            case 5: a = x ^ t; f = uint8_t(0x02 | parity.szp[a]); break;
            case 6: a = x | t; f = uint8_t(0x02 | parity.szp[a]); break;
            default: sub(x, t, 0, false); break;
        }
    }
    CPU8080_HELPER uint8_t inr(uint8_t v) {
        uint8_t r = uint8_t(v + 1);
        f = uint8_t((f & CF) | 0x02 | parity.szp[r] | ((r & 0x0F) == 0 ? HF : 0));
        return r;
    }
    CPU8080_HELPER uint8_t dcr(uint8_t v) {
        uint8_t r = uint8_t(v - 1);
        f = uint8_t((f & CF) | 0x02 | parity.szp[r] | ((r & 0x0F) != 0x0F ? HF : 0));
        return r;
    }
    CPU8080_HELPER void dad(uint16_t v) {
        unsigned r = unsigned(hl()) + v;
        set_hl(r);
        f = uint8_t((f & ~CF) | (r >> 16));
    }
    void daa() {
        uint8_t x = a;
        uint8_t cy = f & CF;
        uint8_t ac = f & HF;
        if (ac || (x & 0x0F) > 0x09) {
            cy |= uint8_t((x + 0x06) >> 8);
            ac = (((x & 0x0F) + 0x06) >> 4) ? HF : 0;
            x = uint8_t(x + 0x06);
        }
        if (cy || (x & 0xF0) > 0x90) {
            cy |= uint8_t((x + 0x60) >> 8);
            x = uint8_t(x + 0x60);
        }
        a = x;
        f = uint8_t(0x02 | parity.szp[x] | ac | cy);
    }
};

}  // namespace cpu8080
