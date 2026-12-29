#include "hw/Cpu68331.h"

#include <cstdio>

namespace nl3 {

namespace {

inline uint32_t sizeMask(uint8_t bytes) {
    if (bytes == 1) return 0x000000FFu;
    if (bytes == 2) return 0x0000FFFFu;
    return 0xFFFFFFFFu;
}

inline uint32_t signBit(uint8_t bytes) {
    if (bytes == 1) return 0x00000080u;
    if (bytes == 2) return 0x00008000u;
    return 0x80000000u;
}

inline int32_t signExtend(uint32_t val, uint8_t bytes) {
    if (bytes == 1) return static_cast<int32_t>(static_cast<int8_t>(val & 0xFFu));
    if (bytes == 2) return static_cast<int32_t>(static_cast<int16_t>(val & 0xFFFFu));
    return static_cast<int32_t>(val);
}

inline uint32_t writeLow(uint32_t orig, uint32_t val, uint8_t bytes) {
    if (bytes == 1) return (orig & 0xFFFFFF00u) | (val & 0xFFu);
    if (bytes == 2) return (orig & 0xFFFF0000u) | (val & 0xFFFFu);
    return val;
}

} // namespace

void Cpu68331::reset(uint32_t entryPc, uint32_t initialSp) {
    d.fill(0);
    a.fill(0);
    usp = 0;
    ssp = initialSp;
    a[7] = initialSp;
    pc  = entryPc;
    vbr = 0;
    sr  = 0x2700;
    stopped = false;
    halted  = false;
    totalCycles = 0;
    totalInsns  = 0;
    illegalCount = 0;
    lastIllegalPc = 0;
    lastIllegalOp = 0;
}

void Cpu68331::setSR(uint16_t newSr) {
    bool oldS = (sr & SR_S) != 0;
    bool newS = (newSr & SR_S) != 0;
    if (oldS != newS) {
        if (oldS) {
            ssp = a[7];
            a[7] = usp;
        } else {
            usp = a[7];
            a[7] = ssp;
        }
    }
    sr = newSr & 0xA71Fu;
}

bool Cpu68331::testCond(uint8_t cc) const {
    bool c = (sr & SR_C) != 0;
    bool v = (sr & SR_V) != 0;
    bool z = (sr & SR_Z) != 0;
    bool n = (sr & SR_N) != 0;
    switch (cc & 0xF) {
        case 0x0: return true;               // T
        case 0x1: return false;              // F
        case 0x2: return !c && !z;           // HI
        case 0x3: return c || z;             // LS
        case 0x4: return !c;                 // CC / HS
        case 0x5: return c;                  // CS / LO
        case 0x6: return !z;                 // NE
        case 0x7: return z;                  // EQ
        case 0x8: return !v;                 // VC
        case 0x9: return v;                  // VS
        case 0xA: return !n;                 // PL
        case 0xB: return n;                  // MI
        case 0xC: return n == v;             // GE
        case 0xD: return n != v;             // LT
        case 0xE: return !z && (n == v);     // GT
        case 0xF: return z || (n != v);      // LE
    }
    return false;
}

void Cpu68331::push16(Bus68k& bus, uint16_t v) {
    a[7] -= 2;
    busWrite16(bus, a[7], v);
}

void Cpu68331::push32(Bus68k& bus, uint32_t v) {
    a[7] -= 4;
    busWrite32(bus, a[7], v);
}

uint16_t Cpu68331::pop16(Bus68k& bus) {
    uint16_t v = busRead16(bus, a[7]);
    a[7] += 2;
    return v;
}

uint32_t Cpu68331::pop32(Bus68k& bus) {
    uint32_t v = busRead32(bus, a[7]);
    a[7] += 4;
    return v;
}

void Cpu68331::setNZ(uint32_t val, Size sz) {
    uint8_t b = static_cast<uint8_t>(sz);
    uint32_t m = val & sizeMask(b);
    sr &= static_cast<uint16_t>(~(SR_N | SR_Z | SR_V | SR_C));
    if (m == 0) sr |= SR_Z;
    if (m & signBit(b)) sr |= SR_N;
}

uint32_t Cpu68331::doAdd(uint32_t dst, uint32_t src, Size sz, bool withX, bool setX) {
    uint8_t b = static_cast<uint8_t>(sz);
    uint32_t mask = sizeMask(b);
    uint32_t sb   = signBit(b);
    uint64_t x = (withX && (sr & SR_X)) ? 1ULL : 0ULL;
    uint64_t s = src & mask;
    uint64_t dval = dst & mask;
    uint64_t res = dval + s + x;
    uint32_t r = static_cast<uint32_t>(res & mask);

    bool c = (res > mask);
    bool v = (((~(dval ^ s)) & (dval ^ r)) & sb) != 0;
    bool n = (r & sb) != 0;
    bool z = (r == 0);

    if (withX) {
        if (!z) sr &= static_cast<uint16_t>(~SR_Z);
    } else {
        if (z) sr |= SR_Z; else sr &= static_cast<uint16_t>(~SR_Z);
    }
    if (n) sr |= SR_N; else sr &= static_cast<uint16_t>(~SR_N);
    if (v) sr |= SR_V; else sr &= static_cast<uint16_t>(~SR_V);
    if (c) sr |= SR_C; else sr &= static_cast<uint16_t>(~SR_C);
    if (setX) {
        if (c) sr |= SR_X; else sr &= static_cast<uint16_t>(~SR_X);
    }
    return r;
}

uint32_t Cpu68331::doSub(uint32_t dst, uint32_t src, Size sz, bool withX, bool setX) {
    uint8_t b = static_cast<uint8_t>(sz);
    uint32_t mask = sizeMask(b);
    uint32_t sb   = signBit(b);
    uint64_t x = (withX && (sr & SR_X)) ? 1ULL : 0ULL;
    uint64_t s = src & mask;
    uint64_t dval = dst & mask;
    uint64_t res = dval - s - x;
    uint32_t r = static_cast<uint32_t>(res & mask);

    bool c = (dval < s + x);
    bool v = (((dval ^ s) & (dval ^ r)) & sb) != 0;
    bool n = (r & sb) != 0;
    bool z = (r == 0);

    if (withX) {
        if (!z) sr &= static_cast<uint16_t>(~SR_Z);
    } else {
        if (z) sr |= SR_Z; else sr &= static_cast<uint16_t>(~SR_Z);
    }
    if (n) sr |= SR_N; else sr &= static_cast<uint16_t>(~SR_N);
    if (v) sr |= SR_V; else sr &= static_cast<uint16_t>(~SR_V);
    if (c) sr |= SR_C; else sr &= static_cast<uint16_t>(~SR_C);
    if (setX) {
        if (c) sr |= SR_X; else sr &= static_cast<uint16_t>(~SR_X);
    }
    return r;
}

void Cpu68331::doCmp(uint32_t dst, uint32_t src, Size sz) {
    doSub(dst, src, sz, false, false);
}

uint32_t Cpu68331::decodeIndexExt(Bus68k& bus, uint32_t baseAddr, bool /*isPc*/) {
    uint16_t ext = fetch16(bus);
    uint8_t idxReg = (ext >> 12) & 7;
    bool idxIsA    = (ext & 0x8000u) != 0;
    bool idxLong   = (ext & 0x0800u) != 0;
    uint8_t scale  = (ext >> 9) & 3;

    uint32_t rawIdx = idxIsA ? a[idxReg] : d[idxReg];
    int32_t idxVal  = idxLong ? static_cast<int32_t>(rawIdx)
                              : static_cast<int32_t>(static_cast<int16_t>(rawIdx & 0xFFFFu));
    int32_t scaledIdx = static_cast<int32_t>(static_cast<uint32_t>(idxVal) << scale);

    if ((ext & 0x0100u) == 0) {
        // Brief Format Extension Word: (d8, An/PC, Xn.size*scale)
        int32_t disp = static_cast<int8_t>(ext & 0xFFu);
        return static_cast<uint32_t>(baseAddr + disp + scaledIdx);
    }

    // Full Format Extension Word (68020 / CPU32)
    bool bs = (ext & 0x0080u) != 0;
    bool is = (ext & 0x0040u) != 0;
    uint8_t bdSize = (ext >> 4) & 3;
    uint8_t iis    = ext & 7;

    int32_t bd = 0;
    if (bdSize == 2) {
        bd = static_cast<int16_t>(fetch16(bus));
    } else if (bdSize == 3) {
        bd = static_cast<int32_t>(fetch32(bus));
    }

    uint32_t base = bs ? 0u : baseAddr;
    int32_t idx   = is ? 0 : scaledIdx;

    if (iis == 0) {
        return static_cast<uint32_t>(base + bd + idx);
    }

    // Memory indirect modes
    int32_t od = 0;
    uint8_t odSize = iis & 3;
    if (odSize == 2) od = static_cast<int16_t>(fetch16(bus));
    else if (odSize == 3) od = static_cast<int32_t>(fetch32(bus));

    if (is || (iis < 4)) {
        // Pre-indexed or no-index memory indirect: ([bd, An, Xn], od)
        uint32_t ptr = busRead32(bus, static_cast<uint32_t>(base + bd + idx));
        return static_cast<uint32_t>(ptr + od);
    }
    // Post-indexed memory indirect: ([bd, An], Xn, od)
    uint32_t ptr = busRead32(bus, static_cast<uint32_t>(base + bd));
    return static_cast<uint32_t>(ptr + idx + od);
}

Cpu68331::EA Cpu68331::resolveEA(Bus68k& bus, uint8_t mode, uint8_t reg, Size sz, bool holdPredec) {
    EA ea;
    ea.mode = mode;
    ea.reg  = reg;
    uint32_t step = static_cast<uint32_t>(sz);
    if (step == 1 && reg == 7) step = 2;

    switch (mode) {
        case 0: // Dn
        case 1: // An
            break;
        case 2: // (An)
            ea.addr = a[reg];
            break;
        case 3: // (An)+
            ea.addr = a[reg];
            if (!holdPredec) a[reg] += step;
            break;
        case 4: // -(An)
            if (!holdPredec) a[reg] -= step;
            ea.addr = a[reg];
            break;
        case 5: { // d16(An)
            int16_t disp = static_cast<int16_t>(fetch16(bus));
            ea.addr = static_cast<uint32_t>(a[reg] + disp);
            break;
        }
        case 6: // (d8/full, An, Xn*scale)
            ea.addr = decodeIndexExt(bus, a[reg], false);
            break;
        case 7:
            switch (reg) {
                case 0: // xxx.W
                    ea.addr = static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(fetch16(bus))));
                    break;
                case 1: // xxx.L
                    ea.addr = fetch32(bus);
                    break;
                case 2: { // d16(PC)
                    uint32_t basePc = pc;
                    int16_t disp = static_cast<int16_t>(fetch16(bus));
                    ea.addr = static_cast<uint32_t>(basePc + disp);
                    break;
                }
                case 3: { // (d8/full, PC, Xn*scale)
                    uint32_t basePc = pc;
                    ea.addr = decodeIndexExt(bus, basePc, true);
                    break;
                }
                case 4: // #imm
                    if (sz == Size::Byte) ea.imm = fetch16(bus) & 0xFFu;
                    else if (sz == Size::Word) ea.imm = fetch16(bus);
                    else ea.imm = fetch32(bus);
                    break;
            }
            break;
    }
    return ea;
}

uint32_t Cpu68331::readEA(Bus68k& bus, const EA& ea, Size sz) {
    uint8_t b = static_cast<uint8_t>(sz);
    if (ea.mode == 0) return d[ea.reg] & sizeMask(b);
    if (ea.mode == 1) return a[ea.reg] & sizeMask(b);
    if (ea.mode == 7 && ea.reg == 4) return ea.imm & sizeMask(b);
    if (sz == Size::Byte) return busRead8(bus, ea.addr);
    if (sz == Size::Word) return busRead16(bus, ea.addr);
    return busRead32(bus, ea.addr);
}

void Cpu68331::writeEA(Bus68k& bus, const EA& ea, Size sz, uint32_t val) {
    uint8_t b = static_cast<uint8_t>(sz);
    if (ea.mode == 0) {
        d[ea.reg] = writeLow(d[ea.reg], val, b);
        return;
    }
    if (ea.mode == 1) {
        a[ea.reg] = (sz == Size::Word) ? static_cast<uint32_t>(signExtend(val, 2)) : val;
        return;
    }
    if (sz == Size::Byte) {
        busWrite8(bus, ea.addr, static_cast<uint8_t>(val & 0xFFu));
        return;
    }
    if (sz == Size::Word) {
        busWrite16(bus, ea.addr, static_cast<uint16_t>(val & 0xFFFFu));
        return;
    }
    busWrite32(bus, ea.addr, val);
}

void Cpu68331::raiseException(Bus68k& bus, uint8_t vectorNumber, int newIpl) {
    uint16_t savedSr = sr;
    uint32_t savedPc = pc;
    uint16_t targetSr = savedSr | SR_S;
    targetSr &= static_cast<uint16_t>(~0xC000u); // Clear trace bits
    if (newIpl >= 0) {
        targetSr = static_cast<uint16_t>((targetSr & ~SR_I_MASK) | ((newIpl & 7) << 8));
    }
    setSR(targetSr);
    stopped = false;
    // CPU32 Format $0 4-word stack frame: [SR, PC_hi, PC_lo, 0x0000 | (vec*4)]
    push16(bus, static_cast<uint16_t>(uint16_t(vectorNumber) << 2));
    push32(bus, savedPc);
    push16(bus, savedSr);
    pc = busRead32(bus, vbr + uint32_t(vectorNumber) * 4u);
}

bool Cpu68331::triggerInterrupt(Bus68k& bus, int level, uint8_t vectorNumber) {
    if (halted) return false;
    int mask = (sr >> 8) & 7;
    if (level < 7 && level <= mask) return false;
    raiseException(bus, vectorNumber, level);
    totalCycles += 44;
    return true;
}

int Cpu68331::execLine0(Bus68k& bus, uint16_t op) {
    // MOVEP: 0000 rrr 1mm 001 rrr
    if ((op & 0x0138u) == 0x0108u) {
        uint8_t dreg = (op >> 9) & 7;
        uint8_t areg = op & 7;
        uint8_t opmode = (op >> 6) & 7;
        int16_t disp = static_cast<int16_t>(fetch16(bus));
        uint32_t addr = static_cast<uint32_t>(a[areg] + disp);
        switch (opmode) {
            case 4: { // MOVEP.W d(An), Dn
                uint16_t hi = busRead8(bus, addr);
                uint16_t lo = busRead8(bus, addr + 2);
                d[dreg] = (d[dreg] & 0xFFFF0000u) | (hi << 8) | lo;
                return 16;
            }
            case 5: { // MOVEP.L d(An), Dn
                uint32_t v = (uint32_t(busRead8(bus, addr)) << 24) |
                             (uint32_t(busRead8(bus, addr + 2)) << 16) |
                             (uint32_t(busRead8(bus, addr + 4)) << 8) |
                             uint32_t(busRead8(bus, addr + 6));
                d[dreg] = v;
                return 24;
            }
            case 6: // MOVEP.W Dn, d(An)
                busWrite8(bus, addr,     static_cast<uint8_t>((d[dreg] >> 8) & 0xFFu));
                busWrite8(bus, addr + 2, static_cast<uint8_t>(d[dreg] & 0xFFu));
                return 16;
            case 7: // MOVEP.L Dn, d(An)
                busWrite8(bus, addr,     static_cast<uint8_t>((d[dreg] >> 24) & 0xFFu));
                busWrite8(bus, addr + 2, static_cast<uint8_t>((d[dreg] >> 16) & 0xFFu));
                busWrite8(bus, addr + 4, static_cast<uint8_t>((d[dreg] >> 8) & 0xFFu));
                busWrite8(bus, addr + 6, static_cast<uint8_t>(d[dreg] & 0xFFu));
                return 24;
        }
    }

    // Dynamic bit ops (Dn, <ea>): 0000 rrr 1tt mmm rrr
    if (op & 0x0100u) {
        uint8_t bitReg = (op >> 9) & 7;
        uint8_t kind   = (op >> 6) & 3;
        uint8_t mode   = (op >> 3) & 7;
        uint8_t reg    = op & 7;
        Size sz = (mode == 0) ? Size::Long : Size::Byte;
        uint32_t bit = d[bitReg] & (mode == 0 ? 31u : 7u);
        EA ea = resolveEA(bus, mode, reg, sz);
        uint32_t val = readEA(bus, ea, sz);
        if ((val & (1u << bit)) == 0) sr |= SR_Z; else sr &= static_cast<uint16_t>(~SR_Z);
        if (kind == 1) writeEA(bus, ea, sz, val ^ (1u << bit));      // BCHG
        else if (kind == 2) writeEA(bus, ea, sz, val & ~(1u << bit)); // BCLR
        else if (kind == 3) writeEA(bus, ea, sz, val | (1u << bit));  // BSET
        return 8;
    }

    // Static bit ops (#imm, <ea>): 0000 1000 tt mmm rrr
    if ((op & 0x0F00u) == 0x0800u) {
        uint8_t kind = (op >> 6) & 3;
        uint8_t mode = (op >> 3) & 7;
        uint8_t reg  = op & 7;
        uint16_t imm = fetch16(bus);
        Size sz = (mode == 0) ? Size::Long : Size::Byte;
        uint32_t bit = imm & (mode == 0 ? 31u : 7u);
        EA ea = resolveEA(bus, mode, reg, sz);
        uint32_t val = readEA(bus, ea, sz);
        if ((val & (1u << bit)) == 0) sr |= SR_Z; else sr &= static_cast<uint16_t>(~SR_Z);
        if (kind == 1) writeEA(bus, ea, sz, val ^ (1u << bit));
        else if (kind == 2) writeEA(bus, ea, sz, val & ~(1u << bit));
        else if (kind == 3) writeEA(bus, ea, sz, val | (1u << bit));
        return 10;
    }

    // Immediate ALU ops: ORI(0), ANDI(2), SUBI(4), ADDI(6), EORI(A), CMPI(C)
    uint8_t grp  = (op >> 9) & 7;
    uint8_t szc  = (op >> 6) & 3;
    uint8_t mode = (op >> 3) & 7;
    uint8_t reg  = op & 7;

    // Special: ORI/ANDI/EORI to CCR / SR (mode=7, reg=4)
    if (mode == 7 && reg == 4 && (grp == 0 || grp == 1 || grp == 5)) {
        uint16_t imm = fetch16(bus);
        uint16_t mask = (szc == 0) ? 0x001Fu : 0xFFFFu;
        uint16_t cur  = sr;
        uint16_t next = cur;
        if (grp == 0) next = (cur & ~mask) | ((cur | imm) & mask);
        else if (grp == 1) next = (cur & ~mask) | ((cur & imm) & mask);
        else if (grp == 5) next = (cur & ~mask) | ((cur ^ imm) & mask);
        setSR(next);
        return 16;
    }

    if (szc < 3) {
        Size sz = (szc == 0) ? Size::Byte : (szc == 1 ? Size::Word : Size::Long);
        uint32_t imm = (sz == Size::Long) ? fetch32(bus) : (fetch16(bus) & sizeMask(static_cast<uint8_t>(sz)));
        EA ea = resolveEA(bus, mode, reg, sz);
        uint32_t dst = readEA(bus, ea, sz);
        switch (grp) {
            case 0: { uint32_t r = dst | imm; writeEA(bus, ea, sz, r); setNZ(r, sz); return 8; } // ORI
            case 1: { uint32_t r = dst & imm; writeEA(bus, ea, sz, r); setNZ(r, sz); return 8; } // ANDI
            case 2: { uint32_t r = doSub(dst, imm, sz, false, true); writeEA(bus, ea, sz, r); return 8; } // SUBI
            case 3: { uint32_t r = doAdd(dst, imm, sz, false, true); writeEA(bus, ea, sz, r); return 8; } // ADDI
            case 5: { uint32_t r = dst ^ imm; writeEA(bus, ea, sz, r); setNZ(r, sz); return 8; } // EORI
            case 6: { doCmp(dst, imm, sz); return 8; } // CMPI
        }
    }

    ++illegalCount;
    lastIllegalPc = pc - 2;
    lastIllegalOp = op;
    return 4;
}

int Cpu68331::execMove(Bus68k& bus, uint16_t op, Size sz) {
    uint8_t srcMode = (op >> 3) & 7;
    uint8_t srcReg  = op & 7;
    uint8_t dstReg  = (op >> 9) & 7;
    uint8_t dstMode = (op >> 6) & 7;

    EA srcEa = resolveEA(bus, srcMode, srcReg, sz);
    uint32_t val = readEA(bus, srcEa, sz);

    if (dstMode == 1) {
        // MOVEA (does not affect CCR!)
        a[dstReg] = (sz == Size::Word) ? static_cast<uint32_t>(signExtend(val, 2)) : val;
        return 4;
    }

    EA dstEa = resolveEA(bus, dstMode, dstReg, sz);
    writeEA(bus, dstEa, sz, val);
    setNZ(val, sz);
    return 4;
}

int Cpu68331::execLine4(Bus68k& bus, uint16_t op) {
    // EXTB.L Dn (CPU32 / 68020): 0100 1001 1100 0rrr (must check BEFORE LEA!)
    if ((op & 0xFFF8u) == 0x49C0u) {
        uint8_t r = op & 7;
        d[r] = static_cast<uint32_t>(static_cast<int32_t>(static_cast<int8_t>(d[r] & 0xFFu)));
        setNZ(d[r], Size::Long);
        return 4;
    }

    // LEA: 0100 rrr 111 mmm rrr (control modes only: mode != 0, 1, 3, 4)
    if ((op & 0x01C0u) == 0x01C0u) {
        uint8_t mode = (op >> 3) & 7;
        if (mode == 2 || mode == 5 || mode == 6 || mode == 7) {
            uint8_t areg = (op >> 9) & 7;
            EA ea = resolveEA(bus, mode, op & 7, Size::Long);
            a[areg] = ea.addr;
            return 4;
        }
    }

    // CHK.W / CHK.L: 0100 rrr 1s0 mmm rrr (s=1 -> W, s=0 -> L)
    if ((op & 0x0140u) == 0x0100u && (op & 0x01C0u) != 0x01C0u) {
        uint8_t dreg = (op >> 9) & 7;
        Size sz = (op & 0x0080u) ? Size::Word : Size::Long;
        EA ea = resolveEA(bus, (op >> 3) & 7, op & 7, sz);
        int32_t bound = signExtend(readEA(bus, ea, sz), static_cast<uint8_t>(sz));
        int32_t val   = signExtend(d[dreg], static_cast<uint8_t>(sz));
        if (val < 0) {
            sr |= SR_N;
            raiseException(bus, 6);
        } else if (val > bound) {
            sr &= static_cast<uint16_t>(~SR_N);
            raiseException(bus, 6);
        }
        return 10;
    }

    // Exact special opcodes
    if (op == 0x4E71u) return 4; // NOP
    if (op == 0x4E75u) { pc = pop32(bus); return 12; } // RTS
    if (op == 0x4E77u) { // RTR
        uint16_t ccr = pop16(bus) & 0x001Fu;
        sr = static_cast<uint16_t>((sr & ~0x001Fu) | ccr);
        pc = pop32(bus);
        return 14;
    }
    if (op == 0x4E73u) { // RTE (CPU32 format $0: pop SR, PC, FormatWord)
        uint16_t newSr = pop16(bus);
        uint32_t newPc = pop32(bus);
        uint16_t fmt   = pop16(bus);
        (void)fmt;
        setSR(newSr);
        pc = newPc;
        return 20;
    }
    if (op == 0x4E72u) { // STOP #imm
        uint16_t newSr = fetch16(bus);
        setSR(newSr);
        stopped = true;
        return 8;
    }
    if (op == 0x4E70u) { // RESET
        return 132;
    }
    if (op == 0x4E7Au || op == 0x4E7Bu) { // MOVEC
        uint16_t ext = fetch16(bus);
        bool isA = (ext & 0x8000u) != 0;
        uint8_t r = (ext >> 12) & 7;
        uint16_t ctrl = ext & 0x0FFFu;
        uint32_t& gp = isA ? a[r] : d[r];
        if (op == 0x4E7Au) { // Rc -> Rn
            if (ctrl == 0x801u) gp = vbr;
            else if (ctrl == 0x800u) gp = usp;
            else gp = 0;
        } else { // Rn -> Rc
            if (ctrl == 0x801u) vbr = gp;
            else if (ctrl == 0x800u) usp = gp;
        }
        return 12;
    }

    // TRAP #vec: 0100 1110 0100 vvvv
    if ((op & 0xFFF0u) == 0x4E40u) {
        raiseException(bus, static_cast<uint8_t>(32 + (op & 0xFu)));
        return 34;
    }
    // LINK.W An, #d16: 0100 1110 0101 0rrr
    if ((op & 0xFFF8u) == 0x4E50u) {
        uint8_t reg = op & 7;
        int16_t disp = static_cast<int16_t>(fetch16(bus));
        push32(bus, a[reg]);
        a[reg] = a[7];
        a[7] = static_cast<uint32_t>(a[7] + disp);
        return 16;
    }
    // LINK.L An, #d32: 0100 1000 0000 1rrr
    if ((op & 0xFFF8u) == 0x4808u) {
        uint8_t reg = op & 7;
        int32_t disp = static_cast<int32_t>(fetch32(bus));
        push32(bus, a[reg]);
        a[reg] = a[7];
        a[7] = static_cast<uint32_t>(a[7] + disp);
        return 18;
    }
    // UNLK An: 0100 1110 0101 1rrr
    if ((op & 0xFFF8u) == 0x4E58u) {
        uint8_t reg = op & 7;
        a[7] = a[reg];
        a[reg] = pop32(bus);
        return 12;
    }
    // MOVE USP: 0100 1110 0110 drrr
    if ((op & 0xFFF0u) == 0x4E60u) {
        uint8_t reg = op & 7;
        if (op & 8u) a[reg] = usp; else usp = a[reg];
        return 4;
    }
    // JSR: 0100 1110 10 mmm rrr
    if ((op & 0xFFC0u) == 0x4E80u) {
        EA ea = resolveEA(bus, (op >> 3) & 7, op & 7, Size::Long);
        push32(bus, pc);
        pc = ea.addr;
        return 16;
    }
    // JMP: 0100 1110 11 mmm rrr
    if ((op & 0xFFC0u) == 0x4EC0u) {
        EA ea = resolveEA(bus, (op >> 3) & 7, op & 7, Size::Long);
        pc = ea.addr;
        return 8;
    }

    // MULU.L / MULS.L: 0100 1100 00 mmm rrr
    if ((op & 0xFFC0u) == 0x4C00u) {
        uint16_t ext = fetch16(bus);
        EA ea = resolveEA(bus, (op >> 3) & 7, op & 7, Size::Long);
        uint32_t src = readEA(bus, ea, Size::Long);
        uint8_t dl = (ext >> 12) & 7;
        uint8_t dh = ext & 7;
        bool isSigned = (ext & 0x0800u) != 0;
        bool is64     = (ext & 0x0400u) != 0;

        sr &= static_cast<uint16_t>(~(SR_N | SR_Z | SR_V | SR_C));
        if (isSigned) {
            int64_t prod = int64_t(int32_t(d[dl])) * int64_t(int32_t(src));
            d[dl] = static_cast<uint32_t>(prod & 0xFFFFFFFFULL);
            if (is64) {
                d[dh] = static_cast<uint32_t>((uint64_t(prod) >> 32) & 0xFFFFFFFFULL);
                if (prod < 0) sr |= SR_N;
                if (prod == 0) sr |= SR_Z;
            } else {
                if (prod < -2147483648LL || prod > 2147483647LL) sr |= SR_V;
                if (d[dl] & 0x80000000u) sr |= SR_N;
                if (d[dl] == 0) sr |= SR_Z;
            }
        } else {
            uint64_t prod = uint64_t(d[dl]) * uint64_t(src);
            d[dl] = static_cast<uint32_t>(prod & 0xFFFFFFFFULL);
            if (is64) {
                d[dh] = static_cast<uint32_t>((prod >> 32) & 0xFFFFFFFFULL);
                if (d[dh] & 0x80000000u) sr |= SR_N;
                if (prod == 0) sr |= SR_Z;
            } else {
                if ((prod >> 32) != 0) sr |= SR_V;
                if (d[dl] & 0x80000000u) sr |= SR_N;
                if (d[dl] == 0) sr |= SR_Z;
            }
        }
        return 28;
    }

    // DIVU.L / DIVS.L / DIVUL.L / DIVSL.L: 0100 1100 01 mmm rrr
    if ((op & 0xFFC0u) == 0x4C40u) {
        uint16_t ext = fetch16(bus);
        EA ea = resolveEA(bus, (op >> 3) & 7, op & 7, Size::Long);
        uint32_t divisor = readEA(bus, ea, Size::Long);
        uint8_t dq = (ext >> 12) & 7;
        uint8_t dr = ext & 7;
        bool isSigned = (ext & 0x0800u) != 0;
        bool is64     = (ext & 0x0400u) != 0;

        if (divisor == 0) {
            raiseException(bus, 5); // Zero Divide
            return 40;
        }

        sr &= static_cast<uint16_t>(~SR_C);
        if (isSigned) {
            int64_t dividend = is64
                ? ((int64_t(int32_t(d[dr])) << 32) | uint64_t(d[dq]))
                : int64_t(int32_t(d[dq]));
            int64_t divS = int64_t(int32_t(divisor));
            if (dividend == (-9223372036854775807LL - 1LL) && divS == -1) {
                sr |= SR_V;
                return 44;
            }
            int64_t q = dividend / divS;
            int64_t r = dividend % divS;
            if (q < -2147483648LL || q > 2147483647LL) {
                sr |= SR_V;
            } else {
                uint32_t q32 = static_cast<uint32_t>(q);
                uint32_t r32 = static_cast<uint32_t>(r);
                if (dr != dq) d[dr] = r32;
                d[dq] = q32;
                setNZ(q32, Size::Long);
            }
        } else {
            uint64_t dividend = is64
                ? ((uint64_t(d[dr]) << 32) | uint64_t(d[dq]))
                : uint64_t(d[dq]);
            uint64_t q = dividend / uint64_t(divisor);
            uint64_t r = dividend % uint64_t(divisor);
            if (q > 0xFFFFFFFFULL) {
                sr |= SR_V;
            } else {
                uint32_t q32 = static_cast<uint32_t>(q);
                uint32_t r32 = static_cast<uint32_t>(r);
                if (dr != dq) d[dr] = r32;
                d[dq] = q32;
                setNZ(q32, Size::Long);
            }
        }
        return 44;
    }

    // MOVEM: 0100 1d00 1s mmm rrr (note: EXT/EXTB use mode==0, MOVEM uses mode!=0!)
    if ((op & 0xFB80u) == 0x4880u && ((op >> 3) & 7) != 0) {
        bool toReg  = (op & 0x0400u) != 0;
        Size sz     = (op & 0x0040u) ? Size::Long : Size::Word;
        uint8_t mode = (op >> 3) & 7;
        uint8_t reg  = op & 7;
        uint16_t mask = fetch16(bus);
        uint32_t step = static_cast<uint32_t>(sz);

        if (!toReg) {
            // Register to memory
            if (mode == 4) {
                // Predecrement: bit 0 = A7, ..., bit 7 = A0, bit 8 = D7, ..., bit 15 = D0
                uint32_t addr = a[reg];
                for (int i = 0; i < 16; ++i) {
                    if (mask & (1u << i)) {
                        addr -= step;
                        uint32_t val = (i < 8) ? a[7 - i] : d[15 - i];
                        if (sz == Size::Word) busWrite16(bus, addr, static_cast<uint16_t>(val));
                        if (sz != Size::Word) busWrite32(bus, addr, val);
                    }
                }
                a[reg] = addr;
                return 16;
            }
            EA ea = resolveEA(bus, mode, reg, sz);
            uint32_t addr = ea.addr;
            for (int i = 0; i < 16; ++i) {
                if (mask & (1u << i)) {
                    uint32_t val = (i < 8) ? d[i] : a[i - 8];
                    if (sz == Size::Word) busWrite16(bus, addr, static_cast<uint16_t>(val));
                    if (sz != Size::Word) busWrite32(bus, addr, val);
                    addr += step;
                }
            }
            return 16;
        }
        // Memory to register
        EA ea = resolveEA(bus, mode, reg, sz, true);
        uint32_t addr = ea.addr;
        for (int i = 0; i < 16; ++i) {
            if (mask & (1u << i)) {
                uint32_t val = (sz == Size::Word)
                    ? static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(busRead16(bus, addr))))
                    : busRead32(bus, addr);
                if (i < 8) d[i] = val;
                if (i >= 8) a[i - 8] = val;
                addr += step;
            }
        }
        if (mode == 3) a[reg] = addr;
        return 16;
    }

    // NBCD: 0100 1000 00 mmm rrr
    if ((op & 0xFFC0u) == 0x4800u) {
        EA ea = resolveEA(bus, (op >> 3) & 7, op & 7, Size::Byte);
        uint8_t v = static_cast<uint8_t>(readEA(bus, ea, Size::Byte));
        int lo = 0 - (v & 0x0F) - ((sr & SR_X) ? 1 : 0);
        int borrow = 0;
        if (lo < 0) { lo += 10; borrow = 1; }
        int hi = 0 - ((v >> 4) & 0x0F) - borrow;
        bool c = false;
        if (hi < 0) { hi += 10; c = true; }
        uint8_t res = static_cast<uint8_t>(((hi & 0x0F) << 4) | (lo & 0x0F));
        writeEA(bus, ea, Size::Byte, res);
        if (c) sr |= (SR_C | SR_X); else sr &= static_cast<uint16_t>(~(SR_C | SR_X));
        if (res != 0) sr &= static_cast<uint16_t>(~SR_Z);
        return 6;
    }
    // SWAP: 0100 1000 0100 0rrr
    if ((op & 0xFFF8u) == 0x4840u) {
        uint8_t r = op & 7;
        d[r] = (d[r] << 16) | (d[r] >> 16);
        setNZ(d[r], Size::Long);
        return 4;
    }
    // EXT.W / EXT.L / EXTB.L
    if ((op & 0xFFF8u) == 0x4880u) { // EXT.W
        uint8_t r = op & 7;
        int16_t v = static_cast<int8_t>(d[r] & 0xFFu);
        d[r] = (d[r] & 0xFFFF0000u) | static_cast<uint16_t>(v);
        setNZ(d[r], Size::Word);
        return 4;
    }
    if ((op & 0xFFF8u) == 0x48C0u) { // EXT.L
        uint8_t r = op & 7;
        d[r] = static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(d[r] & 0xFFFFu)));
        setNZ(d[r], Size::Long);
        return 4;
    }
    if ((op & 0xFFF8u) == 0x49C0u) { // EXTB.L (CPU32 / 68020)
        uint8_t r = op & 7;
        d[r] = static_cast<uint32_t>(static_cast<int32_t>(static_cast<int8_t>(d[r] & 0xFFu)));
        setNZ(d[r], Size::Long);
        return 4;
    }
    // PEA: 0100 1000 01 mmm rrr (mode != 0)
    if ((op & 0xFFC0u) == 0x4840u && ((op >> 3) & 7) != 0) {
        EA ea = resolveEA(bus, (op >> 3) & 7, op & 7, Size::Long);
        push32(bus, ea.addr);
        return 12;
    }

    // MOVE from SR: 0100 0000 11 mmm rrr
    if ((op & 0xFFC0u) == 0x40C0u) {
        EA ea = resolveEA(bus, (op >> 3) & 7, op & 7, Size::Word);
        writeEA(bus, ea, Size::Word, sr);
        return 6;
    }
    // MOVE from CCR: 0100 0010 11 mmm rrr
    if ((op & 0xFFC0u) == 0x42C0u) {
        EA ea = resolveEA(bus, (op >> 3) & 7, op & 7, Size::Word);
        writeEA(bus, ea, Size::Word, sr & 0x001Fu);
        return 6;
    }
    // MOVE to CCR: 0100 0100 11 mmm rrr
    if ((op & 0xFFC0u) == 0x44C0u) {
        EA ea = resolveEA(bus, (op >> 3) & 7, op & 7, Size::Word);
        uint16_t v = static_cast<uint16_t>(readEA(bus, ea, Size::Word));
        sr = static_cast<uint16_t>((sr & ~0x001Fu) | (v & 0x001Fu));
        return 12;
    }
    // MOVE to SR: 0100 0110 11 mmm rrr
    if ((op & 0xFFC0u) == 0x46C0u) {
        EA ea = resolveEA(bus, (op >> 3) & 7, op & 7, Size::Word);
        uint16_t v = static_cast<uint16_t>(readEA(bus, ea, Size::Word));
        setSR(v);
        return 12;
    }

    // TAS: 0100 1010 11 mmm rrr
    if ((op & 0xFFC0u) == 0x4AC0u) {
        EA ea = resolveEA(bus, (op >> 3) & 7, op & 7, Size::Byte);
        uint32_t v = readEA(bus, ea, Size::Byte);
        setNZ(v, Size::Byte);
        writeEA(bus, ea, Size::Byte, v | 0x80u);
        return 10;
    }

    // NEGX(40), CLR(42), NEG(44), NOT(46), TST(4A)
    uint8_t top = (op >> 8) & 0xFFu;
    uint8_t szc = (op >> 6) & 3;
    if (szc < 3 && (top == 0x40 || top == 0x42 || top == 0x44 || top == 0x46 || top == 0x4A)) {
        Size sz = (szc == 0) ? Size::Byte : (szc == 1 ? Size::Word : Size::Long);
        EA ea = resolveEA(bus, (op >> 3) & 7, op & 7, sz);
        if (top == 0x42) { // CLR
            writeEA(bus, ea, sz, 0);
            sr &= static_cast<uint16_t>(~(SR_N | SR_V | SR_C));
            sr |= SR_Z;
            return 6;
        }
        uint32_t v = readEA(bus, ea, sz);
        if (top == 0x4A) { // TST
            setNZ(v, sz);
            return 4;
        } else if (top == 0x46) { // NOT
            uint32_t r = ~v;
            writeEA(bus, ea, sz, r);
            setNZ(r, sz);
            return 6;
        } else if (top == 0x44) { // NEG
            uint32_t r = doSub(0, v, sz, false, true);
            writeEA(bus, ea, sz, r);
            return 6;
        } else if (top == 0x40) { // NEGX
            uint32_t r = doSub(0, v, sz, true, true);
            writeEA(bus, ea, sz, r);
            return 6;
        }
    }

    ++illegalCount;
    lastIllegalPc = pc - 2;
    lastIllegalOp = op;
    return 4;
}

int Cpu68331::execLine5(Bus68k& bus, uint16_t op) {
    uint8_t szc = (op >> 6) & 3;
    if (szc == 3) {
        uint8_t cc   = (op >> 8) & 0xF;
        uint8_t mode = (op >> 3) & 7;
        uint8_t reg  = op & 7;
        if (mode == 1) {
            // DBcc Dn, d16
            uint32_t basePc = pc;
            int16_t disp = static_cast<int16_t>(fetch16(bus));
            if (!testCond(cc)) {
                uint16_t cnt = static_cast<uint16_t>((d[reg] & 0xFFFFu) - 1u);
                d[reg] = (d[reg] & 0xFFFF0000u) | cnt;
                if (cnt != 0xFFFFu) {
                    pc = static_cast<uint32_t>(basePc + disp);
                    return 10;
                }
            }
            return 12;
        }
        // Scc <ea>
        EA ea = resolveEA(bus, mode, reg, Size::Byte);
        writeEA(bus, ea, Size::Byte, testCond(cc) ? 0xFFu : 0x00u);
        return 6;
    }

    // ADDQ / SUBQ
    uint32_t imm = (op >> 9) & 7;
    if (imm == 0) imm = 8;
    bool isSub = (op & 0x0100u) != 0;
    Size sz = (szc == 0) ? Size::Byte : (szc == 1 ? Size::Word : Size::Long);
    uint8_t mode = (op >> 3) & 7;
    uint8_t reg  = op & 7;

    if (mode == 1) {
        // ADDQ/SUBQ to An always operates on full 32 bits, no flags!
        a[reg] = isSub ? (a[reg] - imm) : (a[reg] + imm);
        return 4;
    }

    EA ea = resolveEA(bus, mode, reg, sz);
    uint32_t dst = readEA(bus, ea, sz);
    uint32_t r = isSub ? doSub(dst, imm, sz, false, true) : doAdd(dst, imm, sz, false, true);
    writeEA(bus, ea, sz, r);
    return 6;
}

int Cpu68331::execLine6(Bus68k& bus, uint16_t op) {
    uint8_t cc = (op >> 8) & 0xF;
    uint32_t basePc = pc;
    int32_t disp = static_cast<int8_t>(op & 0xFFu);
    if (disp == 0) {
        disp = static_cast<int16_t>(fetch16(bus));
    } else if (disp == -1) {
        disp = static_cast<int32_t>(fetch32(bus)); // CPU32 / 68020 32-bit branch!
    }

    if (cc == 0) { // BRA
        pc = static_cast<uint32_t>(basePc + disp);
        return 8;
    }
    if (cc == 1) { // BSR
        push32(bus, pc);
        pc = static_cast<uint32_t>(basePc + disp);
        return 16;
    }
    if (testCond(cc)) {
        pc = static_cast<uint32_t>(basePc + disp);
        return 8;
    }
    return 6;
}

int Cpu68331::execLine8(Bus68k& bus, uint16_t op) {
    uint8_t dreg = (op >> 9) & 7;
    uint8_t opmode = (op >> 6) & 7;
    uint8_t mode = (op >> 3) & 7;
    uint8_t reg  = op & 7;

    if (opmode == 3 || opmode == 7) {
        // DIVU.W (3) / DIVS.W (7)
        EA ea = resolveEA(bus, mode, reg, Size::Word);
        uint16_t div16 = static_cast<uint16_t>(readEA(bus, ea, Size::Word));
        if (div16 == 0) {
            raiseException(bus, 5);
            return 40;
        }
        sr &= static_cast<uint16_t>(~SR_C);
        if (opmode == 3) {
            uint32_t q = d[dreg] / div16;
            uint32_t r = d[dreg] % div16;
            if (q > 0xFFFFu) {
                sr |= SR_V;
            } else {
                d[dreg] = (r << 16) | (q & 0xFFFFu);
                setNZ(q, Size::Word);
            }
        } else {
            int32_t num = static_cast<int32_t>(d[dreg]);
            int32_t den = static_cast<int16_t>(div16);
            if (num == static_cast<int32_t>(0x80000000u) && den == -1) {
                sr |= SR_V;
            } else {
                int32_t q = num / den;
                int32_t r = num % den;
                if (q < -32768 || q > 32767) {
                    sr |= SR_V;
                } else {
                    d[dreg] = (uint32_t(uint16_t(r)) << 16) | uint16_t(q);
                    setNZ(static_cast<uint32_t>(q), Size::Word);
                }
            }
        }
        return 40;
    }

    // SBCD: 1000 xxx 1 0000 m yyy
    if ((op & 0x01F0u) == 0x0100u) {
        const bool isMem = (op & 0x0008u) != 0;
        uint32_t dstAddr = 0;
        uint8_t src = 0, dst = 0;
        if (isMem) {
            a[reg] -= (reg == 7) ? 2u : 1u;
            src = busRead8(bus, a[reg]);
            a[dreg] -= (dreg == 7) ? 2u : 1u;
            dstAddr = a[dreg];
            dst = busRead8(bus, dstAddr);
        }
        if (!isMem) {
            src = static_cast<uint8_t>(d[reg] & 0xFFu);
            dst = static_cast<uint8_t>(d[dreg] & 0xFFu);
        }
        int lo = (dst & 0x0F) - (src & 0x0F) - ((sr & SR_X) ? 1 : 0);
        int borrow = 0;
        if (lo < 0) { lo += 10; borrow = 1; }
        int hi = ((dst >> 4) & 0x0F) - ((src >> 4) & 0x0F) - borrow;
        bool c = false;
        if (hi < 0) { hi += 10; c = true; }
        uint8_t res = static_cast<uint8_t>(((hi & 0x0F) << 4) | (lo & 0x0F));
        if (isMem) busWrite8(bus, dstAddr, res);
        if (!isMem) d[dreg] = (d[dreg] & 0xFFFFFF00u) | res;
        if (c) sr |= (SR_C | SR_X); else sr &= static_cast<uint16_t>(~(SR_C | SR_X));
        if (res != 0) sr &= static_cast<uint16_t>(~SR_Z);
        return isMem ? 18 : 6;
    }

    // OR
    Size sz = ((opmode & 3) == 0) ? Size::Byte : ((opmode & 3) == 1 ? Size::Word : Size::Long);
    EA ea = resolveEA(bus, mode, reg, sz);
    uint32_t r = d[dreg] | readEA(bus, ea, sz);
    if (opmode < 4) {
        d[dreg] = writeLow(d[dreg], r, static_cast<uint8_t>(sz));
    } else {
        writeEA(bus, ea, sz, r);
    }
    setNZ(r, sz);
    return 6;
}

int Cpu68331::execLine9D(Bus68k& bus, uint16_t op, bool isAdd) {
    uint8_t regX   = (op >> 9) & 7;
    uint8_t opmode = (op >> 6) & 7;
    uint8_t mode   = (op >> 3) & 7;
    uint8_t regY   = op & 7;

    // ADDA / SUBA
    if (opmode == 3 || opmode == 7) {
        Size sz = (opmode == 3) ? Size::Word : Size::Long;
        EA ea = resolveEA(bus, mode, regY, sz);
        uint32_t src = readEA(bus, ea, sz);
        int32_t s32 = (sz == Size::Word) ? signExtend(src, 2) : static_cast<int32_t>(src);
        a[regX] = isAdd ? static_cast<uint32_t>(a[regX] + s32) : static_cast<uint32_t>(a[regX] - s32);
        return 6;
    }

    // ADDX / SUBX: 1x01 rrr 1ss 00m rrr
    if ((opmode >= 4) && (mode == 0 || mode == 1)) {
        Size sz = ((opmode & 3) == 0) ? Size::Byte : ((opmode & 3) == 1 ? Size::Word : Size::Long);
        if (mode == 0) {
            uint32_t r = isAdd ? doAdd(d[regX], d[regY], sz, true, true)
                               : doSub(d[regX], d[regY], sz, true, true);
            d[regX] = writeLow(d[regX], r, static_cast<uint8_t>(sz));
            return 4;
        } else {
            EA srcEa = resolveEA(bus, 4, regY, sz);
            uint32_t src = readEA(bus, srcEa, sz);
            EA dstEa = resolveEA(bus, 4, regX, sz);
            uint32_t dst = readEA(bus, dstEa, sz);
            uint32_t r = isAdd ? doAdd(dst, src, sz, true, true) : doSub(dst, src, sz, true, true);
            writeEA(bus, dstEa, sz, r);
            return 16;
        }
    }

    // ADD / SUB
    Size sz = ((opmode & 3) == 0) ? Size::Byte : ((opmode & 3) == 1 ? Size::Word : Size::Long);
    EA ea = resolveEA(bus, mode, regY, sz);
    uint32_t eaVal = readEA(bus, ea, sz);
    if (opmode < 4) {
        uint32_t r = isAdd ? doAdd(d[regX], eaVal, sz, false, true)
                           : doSub(d[regX], eaVal, sz, false, true);
        d[regX] = writeLow(d[regX], r, static_cast<uint8_t>(sz));
    } else {
        uint32_t r = isAdd ? doAdd(eaVal, d[regX], sz, false, true)
                           : doSub(eaVal, d[regX], sz, false, true);
        writeEA(bus, ea, sz, r);
    }
    return 6;
}

int Cpu68331::execLineB(Bus68k& bus, uint16_t op) {
    uint8_t regX   = (op >> 9) & 7;
    uint8_t opmode = (op >> 6) & 7;
    uint8_t mode   = (op >> 3) & 7;
    uint8_t regY   = op & 7;

    if (opmode == 3 || opmode == 7) {
        // CMPA
        Size sz = (opmode == 3) ? Size::Word : Size::Long;
        EA ea = resolveEA(bus, mode, regY, sz);
        uint32_t src = readEA(bus, ea, sz);
        uint32_t s32 = (sz == Size::Word) ? static_cast<uint32_t>(signExtend(src, 2)) : src;
        doCmp(a[regX], s32, Size::Long);
        return 6;
    }

    Size sz = ((opmode & 3) == 0) ? Size::Byte : ((opmode & 3) == 1 ? Size::Word : Size::Long);
    if (opmode < 4) {
        // CMP <ea>, Dn
        EA ea = resolveEA(bus, mode, regY, sz);
        doCmp(d[regX], readEA(bus, ea, sz), sz);
        return 6;
    }
    if (mode == 1) {
        // CMPM (Ay)+, (Ax)+
        EA srcEa = resolveEA(bus, 3, regY, sz);
        uint32_t src = readEA(bus, srcEa, sz);
        EA dstEa = resolveEA(bus, 3, regX, sz);
        uint32_t dst = readEA(bus, dstEa, sz);
        doCmp(dst, src, sz);
        return 12;
    }
    // EOR Dn, <ea>
    EA ea = resolveEA(bus, mode, regY, sz);
    uint32_t r = readEA(bus, ea, sz) ^ d[regX];
    writeEA(bus, ea, sz, r);
    setNZ(r, sz);
    return 6;
}

int Cpu68331::execLineC(Bus68k& bus, uint16_t op) {
    uint8_t regX   = (op >> 9) & 7;
    uint8_t opmode = (op >> 6) & 7;
    uint8_t mode   = (op >> 3) & 7;
    uint8_t regY   = op & 7;

    if (opmode == 3 || opmode == 7) {
        // MULU.W (3) / MULS.W (7)
        EA ea = resolveEA(bus, mode, regY, Size::Word);
        uint16_t src = static_cast<uint16_t>(readEA(bus, ea, Size::Word));
        uint32_t r = (opmode == 3)
            ? (uint32_t(d[regX] & 0xFFFFu) * uint32_t(src))
            : static_cast<uint32_t>(int32_t(int16_t(d[regX] & 0xFFFFu)) * int32_t(int16_t(src)));
        d[regX] = r;
        setNZ(r, Size::Long);
        return 28;
    }

    // ABCD: 1100 xxx 1 0000 m yyy
    if ((op & 0x01F0u) == 0x0100u) {
        const bool isMem = (op & 0x0008u) != 0;
        uint32_t dstAddr = 0;
        uint8_t src = 0, dst = 0;
        if (isMem) {
            a[regY] -= (regY == 7) ? 2u : 1u;
            src = busRead8(bus, a[regY]);
            a[regX] -= (regX == 7) ? 2u : 1u;
            dstAddr = a[regX];
            dst = busRead8(bus, dstAddr);
        }
        if (!isMem) {
            src = static_cast<uint8_t>(d[regY] & 0xFFu);
            dst = static_cast<uint8_t>(d[regX] & 0xFFu);
        }
        int lo = (dst & 0x0F) + (src & 0x0F) + ((sr & SR_X) ? 1 : 0);
        int carry = 0;
        if (lo > 9) { lo -= 10; carry = 1; }
        int hi = ((dst >> 4) & 0x0F) + ((src >> 4) & 0x0F) + carry;
        bool c = false;
        if (hi > 9) { hi -= 10; c = true; }
        uint8_t res = static_cast<uint8_t>(((hi & 0x0F) << 4) | (lo & 0x0F));
        if (isMem) busWrite8(bus, dstAddr, res);
        if (!isMem) d[regX] = (d[regX] & 0xFFFFFF00u) | res;
        if (c) sr |= (SR_C | SR_X); else sr &= static_cast<uint16_t>(~(SR_C | SR_X));
        if (res != 0) sr &= static_cast<uint16_t>(~SR_Z);
        return isMem ? 18 : 6;
    }

    // EXG: 1100 xxx 1 01000 yyy (Dx,Dy), 1100 xxx 1 01001 yyy (Ax,Ay), 1100 xxx 1 10001 yyy (Dx,Ay)
    if ((op & 0x01F8u) == 0x0140u) { std::swap(d[regX], d[regY]); return 6; }
    if ((op & 0x01F8u) == 0x0148u) { std::swap(a[regX], a[regY]); return 6; }
    if ((op & 0x01F8u) == 0x0188u) { std::swap(d[regX], a[regY]); return 6; }

    // AND
    Size sz = ((opmode & 3) == 0) ? Size::Byte : ((opmode & 3) == 1 ? Size::Word : Size::Long);
    EA ea = resolveEA(bus, mode, regY, sz);
    uint32_t r = d[regX] & readEA(bus, ea, sz);
    if (opmode < 4) {
        d[regX] = writeLow(d[regX], r, static_cast<uint8_t>(sz));
    } else {
        writeEA(bus, ea, sz, r);
    }
    setNZ(r, sz);
    return 6;
}

int Cpu68331::execLineE(Bus68k& bus, uint16_t op) {
    uint8_t szc = (op >> 6) & 3;
    auto doShift = [&](uint32_t val, uint32_t cnt, Size sz, bool left, uint8_t kind) -> uint32_t {
        uint8_t b = static_cast<uint8_t>(sz);
        uint32_t mask = sizeMask(b);
        uint32_t sb   = signBit(b);
        val &= mask;

        bool oldX = (sr & SR_X) != 0;
        sr &= static_cast<uint16_t>(~(SR_N | SR_Z | SR_V | SR_C));
        if (cnt == 0) {
            if (kind == 2 && oldX) sr |= SR_C; // ROXL/ROXR cnt=0 copies X to C
            if (val == 0) sr |= SR_Z;
            if (val & sb) sr |= SR_N;
            return val;
        }

        bool lastOut = false;
        bool overflow = false;
        uint32_t cur = val;
        bool curX = oldX;

        for (uint32_t i = 0; i < cnt; ++i) {
            if (kind == 0) { // ASd
                if (left) {
                    bool msbBefore = (cur & sb) != 0;
                    lastOut = msbBefore;
                    cur = (cur << 1) & mask;
                    bool msbAfter = (cur & sb) != 0;
                    if (msbBefore != msbAfter) overflow = true;
                } else {
                    lastOut = (cur & 1u) != 0;
                    uint32_t sign = cur & sb;
                    cur = (cur >> 1) | sign;
                }
            } else if (kind == 1) { // LSd
                if (left) {
                    lastOut = (cur & sb) != 0;
                    cur = (cur << 1) & mask;
                } else {
                    lastOut = (cur & 1u) != 0;
                    cur >>= 1;
                }
            } else if (kind == 2) { // ROXd
                if (left) {
                    lastOut = (cur & sb) != 0;
                    cur = ((cur << 1) | (curX ? 1u : 0u)) & mask;
                    curX = lastOut;
                } else {
                    lastOut = (cur & 1u) != 0;
                    cur = (cur >> 1) | (curX ? sb : 0u);
                    curX = lastOut;
                }
            } else { // ROd
                if (left) {
                    lastOut = (cur & sb) != 0;
                    cur = ((cur << 1) | (lastOut ? 1u : 0u)) & mask;
                } else {
                    lastOut = (cur & 1u) != 0;
                    cur = (cur >> 1) | (lastOut ? sb : 0u);
                }
            }
        }

        if (cur == 0) sr |= SR_Z;
        if (cur & sb) sr |= SR_N;
        if (lastOut) sr |= SR_C;
        if (overflow) sr |= SR_V;
        if (kind != 3) {
            if (lastOut) sr |= SR_X; else sr &= static_cast<uint16_t>(~SR_X);
        }
        return cur;
    };

    if (szc == 3) {
        // Memory shift/rotate by 1 (Word): 1110 0tt d 11 mmm rrr
        uint8_t kind = (op >> 9) & 3;
        bool left    = (op & 0x0100u) != 0;
        EA ea = resolveEA(bus, (op >> 3) & 7, op & 7, Size::Word);
        uint32_t v = readEA(bus, ea, Size::Word);
        uint32_t r = doShift(v, 1, Size::Word, left, kind);
        writeEA(bus, ea, Size::Word, r);
        return 8;
    }

    // Register shift/rotate: 1110 ccc d ss i tt rrr
    Size sz = (szc == 0) ? Size::Byte : (szc == 1 ? Size::Word : Size::Long);
    bool left  = (op & 0x0100u) != 0;
    bool ir    = (op & 0x0020u) != 0;
    uint8_t kind = (op >> 3) & 3;
    uint8_t reg  = op & 7;
    uint32_t cnt = ir ? (d[(op >> 9) & 7] & 63u) : (((op >> 9) & 7) == 0 ? 8u : ((op >> 9) & 7));
    uint32_t r = doShift(d[reg], cnt, sz, left, kind);
    d[reg] = writeLow(d[reg], r, static_cast<uint8_t>(sz));
    return 6 + static_cast<int>(cnt);
}

int Cpu68331::step(Bus68k& bus) {
    if (halted || stopped) {
        totalCycles += 4;
        return 4;
    }

    uint16_t op = fetch16(bus);
    ++totalInsns;
    int cyc = 4;

    switch (op >> 12) {
        case 0x0: cyc = execLine0(bus, op); break;
        case 0x1: cyc = execMove(bus, op, Size::Byte); break;
        case 0x2: cyc = execMove(bus, op, Size::Long); break;
        case 0x3: cyc = execMove(bus, op, Size::Word); break;
        case 0x4: cyc = execLine4(bus, op); break;
        case 0x5: cyc = execLine5(bus, op); break;
        case 0x6: cyc = execLine6(bus, op); break;
        case 0x7: { // MOVEQ
            uint8_t reg = (op >> 9) & 7;
            uint32_t v = static_cast<uint32_t>(static_cast<int32_t>(static_cast<int8_t>(op & 0xFFu)));
            d[reg] = v;
            setNZ(v, Size::Long);
            cyc = 4;
            break;
        }
        case 0x8: cyc = execLine8(bus, op); break;
        case 0x9: cyc = execLine9D(bus, op, false); break;
        case 0xB: cyc = execLineB(bus, op); break;
        case 0xC: cyc = execLineC(bus, op); break;
        case 0xD: cyc = execLine9D(bus, op, true); break;
        case 0xE: cyc = execLineE(bus, op); break;
        case 0xF: {
            // Motorola CPU32 extensions: TBLS/TBLSN/TBLU/TBLUN (0xF800..0xF83F) and LPSTOP
            if ((op & 0xFFC0u) == 0xF800u) {
                uint16_t ext = fetch16(bus);
                if (op == 0xF800u && ext == 0x01C0u) {
                    // LPSTOP #imm16
                    uint16_t newSr = fetch16(bus);
                    setSR(newSr);
                    stopped = true;
                    cyc = 12;
                    break;
                }
                uint8_t dx   = (ext >> 12) & 7;
                bool isSigned  = (ext & 0x0800u) != 0;
                bool noRound   = (ext & 0x0400u) != 0;
                bool isTable   = (ext & 0x0100u) != 0;
                uint8_t szCode = (ext >> 6) & 3;
                Size sz = (szCode == 0) ? Size::Byte : (szCode == 1 ? Size::Word : Size::Long);
                uint8_t b = static_cast<uint8_t>(sz);

                uint32_t frac = d[dx] & 0xFFu;
                int64_t e0 = 0, e1 = 0;

                if (isTable) {
                    uint32_t idx = (d[dx] >> 8) & 0xFFu;
                    EA ea = resolveEA(bus, (op >> 3) & 7, op & 7, sz);
                    uint32_t base = ea.addr;
                    auto readElem = [&](uint32_t addr) -> int64_t {
                        if (sz == Size::Byte) {
                            uint8_t v = busRead8(bus, addr);
                            return isSigned ? int64_t(int8_t(v)) : int64_t(v);
                        }
                        if (sz == Size::Word) {
                            uint16_t v = busRead16(bus, addr);
                            return isSigned ? int64_t(int16_t(v)) : int64_t(v);
                        }
                        uint32_t v = busRead32(bus, addr);
                        return isSigned ? int64_t(int32_t(v)) : int64_t(v);
                    };
                    e0 = readElem(base + idx * b);
                    e1 = readElem(base + (idx + 1u) * b);
                } else {
                    uint8_t dym = op & 7;
                    uint8_t dyn = ext & 7;
                    auto maskReg = [&](uint32_t v) -> int64_t {
                        if (sz == Size::Byte) return isSigned ? int64_t(int8_t(v)) : int64_t(v & 0xFFu);
                        if (sz == Size::Word) return isSigned ? int64_t(int16_t(v)) : int64_t(v & 0xFFFFu);
                        return isSigned ? int64_t(int32_t(v)) : int64_t(v);
                    };
                    e0 = maskReg(d[dym]);
                    e1 = maskReg(d[dyn]);
                }

                int64_t interp = (e0 << 8) + (e1 - e0) * int64_t(frac);
                int64_t res = 0;
                if (!noRound) {
                    // CPU32 round-to-nearest (add +/-128 based on sign of remainder)
                    res = (interp >= 0) ? ((interp + 128) >> 8) : -((-interp + 128) >> 8);
                    d[dx] = writeLow(d[dx], static_cast<uint32_t>(res), b);
                    setNZ(static_cast<uint32_t>(res), sz);
                } else {
                    res = interp;
                    Size dstSz = (sz == Size::Byte) ? Size::Word : Size::Long;
                    d[dx] = writeLow(d[dx], static_cast<uint32_t>(res), static_cast<uint8_t>(dstSz));
                    setNZ(static_cast<uint32_t>(res), dstSz);
                }
                cyc = 28;
                break;
            }
            ++illegalCount;
            lastIllegalPc = pc - 2;
            lastIllegalOp = op;
            cyc = 8;
            break;
        }
        default:
            ++illegalCount;
            lastIllegalPc = pc - 2;
            lastIllegalOp = op;
            cyc = 4;
            break;
    }

    totalCycles += static_cast<uint64_t>(cyc);
    return cyc;
}

int Cpu68331::stepBatch(Bus68k& bus, int maxCycles) {
    if (halted || stopped) {
        const int cyc = (maxCycles > 4) ? ((maxCycles + 3) & ~3) : 4;
        totalCycles += static_cast<uint64_t>(cyc);
        return cyc;
    }

    uint8_t* const sram = fastSram_;
    if (sram == nullptr) {
        int elapsed = 0;
        while (elapsed < maxCycles && !halted && !stopped) {
            elapsed += step(bus);
        }
        return elapsed;
    }

    auto rd8 = [&](uint32_t addr) -> uint8_t {
        const uint32_t off = (addr & 0x00FFFFFFu) - 0x00100000u;
        if (off < 0x00040000u) return sram[off];
        return busRead8(bus, addr);
    };
    auto rd16 = [&](uint32_t addr) -> uint16_t {
        const uint32_t off = (addr & 0x00FFFFFFu) - 0x00100000u;
        if (off < 0x0003FFFFu) return loadBe16(sram + off);
        return busRead16(bus, addr);
    };
    auto rd32 = [&](uint32_t addr) -> uint32_t {
        const uint32_t off = (addr & 0x00FFFFFFu) - 0x00100000u;
        if (off < 0x0003FFFDu) return loadBe32(sram + off);
        return busRead32(bus, addr);
    };
    auto wr8 = [&](uint32_t addr, uint8_t val) {
        const uint32_t off = (addr & 0x00FFFFFFu) - 0x00100000u;
        if (off < 0x00040000u) { sram[off] = val; return; }
        busWrite8(bus, addr, val);
    };
    auto wr16 = [&](uint32_t addr, uint16_t val) {
        const uint32_t off = (addr & 0x00FFFFFFu) - 0x00100000u;
        if (off < 0x0003FFFFu) { storeBe16(sram + off, val); return; }
        busWrite16(bus, addr, val);
    };
    auto wr32 = [&](uint32_t addr, uint32_t val) {
        const uint32_t off = (addr & 0x00FFFFFFu) - 0x00100000u;
        if (off < 0x0003FFFDu) { storeBe32(sram + off, val); return; }
        busWrite32(bus, addr, val);
    };

    int elapsed = 0;
    while (elapsed < maxCycles && !halted && !stopped) {
        const uint32_t pOff = (pc & 0x00FFFFFFu) - 0x00100000u;
        if (pOff >= 0x0003FFF0u) {
            elapsed += step(bus);
            continue;
        }

        const uint8_t* const ip = sram + pOff;
        const uint16_t op = loadBe16(ip);
        switch (op >> 12) {
            case 0x7: { // MOVEQ #imm8, Dn
                const uint32_t v = static_cast<uint32_t>(static_cast<int32_t>(static_cast<int8_t>(op & 0xFFu)));
                d[(op >> 9) & 7u] = v;
                sr = static_cast<uint16_t>((sr & ~(SR_N | SR_Z | SR_V | SR_C))
                    | ((v == 0u) ? SR_Z : 0u)
                    | ((v & 0x80000000u) ? SR_N : 0u));
                pc += 2u;
                ++totalInsns;
                totalCycles += 4u;
                elapsed += 4;
                continue;
            }
            case 0x6: { // BRA / BSR / Bcc
                const uint8_t cc = static_cast<uint8_t>((op >> 8) & 0xFu);
                const uint32_t basePc = pc + 2u;
                uint32_t nextPc = basePc;
                int32_t disp = static_cast<int8_t>(op & 0xFFu);
                if (disp == 0) {
                    disp = static_cast<int16_t>(loadBe16(ip + 2));
                    nextPc += 2u;
                } else if (disp == -1) {
                    disp = static_cast<int32_t>(loadBe32(ip + 2));
                    nextPc += 4u;
                }
                int cyc = 6;
                if (cc == 0u) {
                    pc = static_cast<uint32_t>(basePc + disp);
                    cyc = 8;
                } else if (cc == 1u) {
                    a[7] -= 4u;
                    wr32(a[7], nextPc);
                    pc = static_cast<uint32_t>(basePc + disp);
                    cyc = 16;
                } else if (testCond(cc)) {
                    pc = static_cast<uint32_t>(basePc + disp);
                    cyc = 8;
                } else {
                    pc = nextPc;
                }
                ++totalInsns;
                totalCycles += static_cast<uint64_t>(cyc);
                elapsed += cyc;
                continue;
            }
            case 0x5: { // DBcc / ADDQ / SUBQ
                const uint8_t szc = static_cast<uint8_t>((op >> 6) & 3u);
                const uint8_t mode = static_cast<uint8_t>((op >> 3) & 7u);
                const uint8_t reg = static_cast<uint8_t>(op & 7u);
                if (szc == 3u && mode == 1u) {
                    const uint8_t cc = static_cast<uint8_t>((op >> 8) & 0xFu);
                    const uint32_t basePc = pc + 2u;
                    const int16_t disp = static_cast<int16_t>(loadBe16(ip + 2));
                    int cyc = 12;
                    pc = basePc + 2u;
                    if (!testCond(cc)) {
                        const uint16_t cnt = static_cast<uint16_t>((d[reg] & 0xFFFFu) - 1u);
                        d[reg] = (d[reg] & 0xFFFF0000u) | cnt;
                        if (cnt != 0xFFFFu) {
                            pc = static_cast<uint32_t>(basePc + disp);
                            cyc = 10;
                        }
                    }
                    ++totalInsns;
                    totalCycles += static_cast<uint64_t>(cyc);
                    elapsed += cyc;
                    continue;
                }
                if (szc < 3u && mode == 1u) {
                    uint32_t imm = (op >> 9) & 7u;
                    if (imm == 0u) imm = 8u;
                    a[reg] = (op & 0x0100u) ? (a[reg] - imm) : (a[reg] + imm);
                    pc += 2u;
                    ++totalInsns;
                    totalCycles += 4u;
                    elapsed += 4;
                    continue;
                }
                if (szc == 2u && mode == 0u) {
                    uint32_t imm = (op >> 9) & 7u;
                    if (imm == 0u) imm = 8u;
                    pc += 2u;
                    d[reg] = (op & 0x0100u) ? doSub(d[reg], imm, Size::Long, false, true)
                                            : doAdd(d[reg], imm, Size::Long, false, true);
                    ++totalInsns;
                    totalCycles += 6u;
                    elapsed += 6;
                    continue;
                }
                break;
            }
            case 0x1:
            case 0x2:
            case 0x3: { // MOVE.B / MOVE.L / MOVE.W & MOVEA.L / MOVEA.W (modes 0..5 + #imm/xxx.L)
                const uint8_t srcMode = static_cast<uint8_t>((op >> 3) & 7u);
                const uint8_t srcReg  = static_cast<uint8_t>(op & 7u);
                const uint8_t dstReg  = static_cast<uint8_t>((op >> 9) & 7u);
                const uint8_t dstMode = static_cast<uint8_t>((op >> 6) & 7u);
                const uint8_t topNib  = static_cast<uint8_t>(op >> 12);
                const uint8_t bytes   = (topNib == 1u) ? 1u : ((topNib == 3u) ? 2u : 4u);
                const bool srcOk = (srcMode <= 5u && !(bytes == 1u && srcMode == 1u)) ||
                                   (srcMode == 7u && (srcReg == 1u || srcReg == 4u));
                const bool dstOk = (dstMode <= 5u && !(bytes == 1u && dstMode == 1u)) ||
                                   (dstMode == 7u && dstReg == 1u);
                if (srcOk && dstOk) {
                    uint32_t curOff = 2u;
                    uint32_t val = 0u;
                    if (srcMode == 0u) {
                        val = d[srcReg];
                    } else if (srcMode == 1u) {
                        val = a[srcReg];
                    } else if (srcMode == 7u && srcReg == 4u) {
                        if (bytes == 4u) { val = loadBe32(ip + curOff); curOff += 4u; }
                        else             { val = loadBe16(ip + curOff); curOff += 2u; }
                    } else {
                        uint32_t sAddr = 0u;
                        const uint32_t sStep = (bytes == 1u && srcReg == 7u) ? 2u : bytes;
                        if (srcMode == 2u)      { sAddr = a[srcReg]; }
                        else if (srcMode == 3u) { sAddr = a[srcReg]; a[srcReg] += sStep; }
                        else if (srcMode == 4u) { a[srcReg] -= sStep; sAddr = a[srcReg]; }
                        else if (srcMode == 5u) { sAddr = static_cast<uint32_t>(a[srcReg] + static_cast<int16_t>(loadBe16(ip + curOff))); curOff += 2u; }
                        else                    { sAddr = loadBe32(ip + curOff); curOff += 4u; }
                        val = (bytes == 1u) ? rd8(sAddr) : ((bytes == 2u) ? rd16(sAddr) : rd32(sAddr));
                    }

                    if (dstMode == 1u) {
                        a[dstReg] = (bytes == 2u) ? static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(val & 0xFFFFu))) : val;
                    } else {
                        if (dstMode == 0u) {
                            if (bytes == 4u)      d[dstReg] = val;
                            else if (bytes == 2u) d[dstReg] = (d[dstReg] & 0xFFFF0000u) | (val & 0xFFFFu);
                            else                  d[dstReg] = (d[dstReg] & 0xFFFFFF00u) | (val & 0xFFu);
                        } else {
                            uint32_t dAddr = 0u;
                            const uint32_t dStep = (bytes == 1u && dstReg == 7u) ? 2u : bytes;
                            if (dstMode == 2u)      { dAddr = a[dstReg]; }
                            else if (dstMode == 3u) { dAddr = a[dstReg]; a[dstReg] += dStep; }
                            else if (dstMode == 4u) { a[dstReg] -= dStep; dAddr = a[dstReg]; }
                            else if (dstMode == 5u) { dAddr = static_cast<uint32_t>(a[dstReg] + static_cast<int16_t>(loadBe16(ip + curOff))); curOff += 2u; }
                            else                    { dAddr = loadBe32(ip + curOff); curOff += 4u; }
                            if (bytes == 1u)      wr8(dAddr, static_cast<uint8_t>(val));
                            else if (bytes == 2u) wr16(dAddr, static_cast<uint16_t>(val));
                            else                  wr32(dAddr, val);
                        }
                        const uint32_t m = (bytes == 1u) ? (val & 0xFFu) : ((bytes == 2u) ? (val & 0xFFFFu) : val);
                        const uint32_t sb = (bytes == 1u) ? 0x80u : ((bytes == 2u) ? 0x8000u : 0x80000000u);
                        sr = static_cast<uint16_t>((sr & ~(SR_N | SR_Z | SR_V | SR_C))
                            | ((m == 0u) ? SR_Z : 0u)
                            | ((m & sb) ? SR_N : 0u));
                    }
                    pc += curOff;
                    ++totalInsns;
                    totalCycles += 4u;
                    elapsed += 4;
                    continue;
                }
                break;
            }
            case 0x4: { // RTS, NOP, LEA d16(An)/(An)/xxx.L, TST Dn
                if (op == 0x4E75u) {
                    pc = rd32(a[7]);
                    a[7] += 4u;
                    ++totalInsns;
                    totalCycles += 12u;
                    elapsed += 12;
                    continue;
                }
                if (op == 0x4E71u) {
                    pc += 2u;
                    ++totalInsns;
                    totalCycles += 4u;
                    elapsed += 4;
                    continue;
                }
                if ((op & 0xFF00u) == 0x4A00u && ((op >> 6) & 3u) < 3u && ((op >> 3) & 7u) == 0u) {
                    const uint8_t szc = static_cast<uint8_t>((op >> 6) & 3u);
                    setNZ(d[op & 7u], (szc == 0u) ? Size::Byte : ((szc == 1u) ? Size::Word : Size::Long));
                    pc += 2u;
                    ++totalInsns;
                    totalCycles += 4u;
                    elapsed += 4;
                    continue;
                }
                if ((op & 0x01C0u) == 0x01C0u) {
                    const uint8_t mode = static_cast<uint8_t>((op >> 3) & 7u);
                    const uint8_t reg  = static_cast<uint8_t>(op & 7u);
                    const uint8_t areg = static_cast<uint8_t>((op >> 9) & 7u);
                    if (mode == 2u) {
                        a[areg] = a[reg];
                        pc += 2u;
                        ++totalInsns; totalCycles += 4u; elapsed += 4;
                        continue;
                    }
                    if (mode == 5u) {
                        a[areg] = static_cast<uint32_t>(a[reg] + static_cast<int16_t>(loadBe16(ip + 2)));
                        pc += 4u;
                        ++totalInsns; totalCycles += 4u; elapsed += 4;
                        continue;
                    }
                    if (mode == 7u && reg == 1u) {
                        a[areg] = loadBe32(ip + 2);
                        pc += 6u;
                        ++totalInsns; totalCycles += 4u; elapsed += 4;
                        continue;
                    }
                }
                break;
            }
            case 0xB: { // CMP Dn / CMPA Ry, Ax
                const uint8_t regX   = static_cast<uint8_t>((op >> 9) & 7u);
                const uint8_t opmode = static_cast<uint8_t>((op >> 6) & 7u);
                const uint8_t mode   = static_cast<uint8_t>((op >> 3) & 7u);
                const uint8_t regY   = static_cast<uint8_t>(op & 7u);
                if (opmode < 3u && mode == 0u) {
                    const Size sz = (opmode == 0u) ? Size::Byte : ((opmode == 1u) ? Size::Word : Size::Long);
                    pc += 2u;
                    doCmp(d[regX], d[regY], sz);
                    ++totalInsns; totalCycles += 6u; elapsed += 6;
                    continue;
                }
                if ((opmode == 3u || opmode == 7u) && mode <= 1u) {
                    uint32_t src = (mode == 0u) ? d[regY] : a[regY];
                    if (opmode == 3u) src = static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(src & 0xFFFFu)));
                    pc += 2u;
                    doCmp(a[regX], src, Size::Long);
                    ++totalInsns; totalCycles += 6u; elapsed += 6;
                    continue;
                }
                break;
            }
            default:
                break;
        }
        elapsed += step(bus);
    }
    return elapsed;
}

} // namespace nl3
