#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#if defined(__clang__) && (defined(__x86_64__) || defined(_M_X64) || defined(__aarch64__) || defined(_M_ARM64)) && defined(__has_attribute)
#if __has_attribute(preserve_most)
#define NL3_COLD_ABI __attribute__((noinline, cold, preserve_most))
#endif
#endif
#ifndef NL3_COLD_ABI
#if defined(__GNUC__) || defined(__clang__)
#define NL3_COLD_ABI __attribute__((noinline, cold))
#else
#define NL3_COLD_ABI
#endif
#endif

namespace nl3 {

class Dsp56362JitX64;
struct Dsp56362JitBridge;

// Clean-room Motorola DSP56362 24-bit fixed-point DSP core with HI08, ESAI, and DMA0/DMA1.
// Implements the complete instruction set and hardware architecture required to execute the
// Lead 3 6-DSP synthesis firmware unmodified at native 24-bit precision.
class Dsp56362 {
    friend class Dsp56362JitX64;
    friend struct Dsp56362JitBridge;
public:
    static constexpr uint32_t kMemSize = 0x4000; // 16K words each for P, X, Y internal RAM
    static constexpr uint32_t kMask24  = 0x00FFFFFFu;

    // 6-bit register indices per Motorola DSP56300 ISA
    enum Reg : uint8_t {
        REG_X0  = 0x04, REG_X1  = 0x05, REG_Y0  = 0x06, REG_Y1  = 0x07,
        REG_A0  = 0x08, REG_B0  = 0x09, REG_A2  = 0x0A, REG_B2  = 0x0B,
        REG_A1  = 0x0C, REG_B1  = 0x0D, REG_A   = 0x0E, REG_B   = 0x0F,
        REG_R0  = 0x10, REG_R1  = 0x11, REG_R2  = 0x12, REG_R3  = 0x13,
        REG_R4  = 0x14, REG_R5  = 0x15, REG_R6  = 0x16, REG_R7  = 0x17,
        REG_N0  = 0x18, REG_N1  = 0x19, REG_N2  = 0x1A, REG_N3  = 0x1B,
        REG_N4  = 0x1C, REG_N5  = 0x1D, REG_N6  = 0x1E, REG_N7  = 0x1F,
        REG_M0  = 0x20, REG_M1  = 0x21, REG_M2  = 0x22, REG_M3  = 0x23,
        REG_M4  = 0x24, REG_M5  = 0x25, REG_M6  = 0x26, REG_M7  = 0x27,
        REG_EP  = 0x2A,
        REG_VBA = 0x30, REG_SC  = 0x31,
        REG_SZ  = 0x38, REG_SR  = 0x39, REG_OMR = 0x3A, REG_SP  = 0x3B,
        REG_SSH = 0x3C, REG_SSL = 0x3D, REG_LA  = 0x3E, REG_LC  = 0x3F
    };

    // SR bits
    static constexpr uint32_t SR_C  = 1u << 0;
    static constexpr uint32_t SR_V  = 1u << 1;
    static constexpr uint32_t SR_Z  = 1u << 2;
    static constexpr uint32_t SR_N  = 1u << 3;
    static constexpr uint32_t SR_U  = 1u << 4;
    static constexpr uint32_t SR_E  = 1u << 5;
    static constexpr uint32_t SR_L  = 1u << 6;
    static constexpr uint32_t SR_S  = 1u << 7;
    static constexpr uint32_t SR_S0 = 1u << 10;
    static constexpr uint32_t SR_S1 = 1u << 11;
    static constexpr uint32_t SR_LF = 1u << 15;
    static constexpr uint32_t SR_FV = 1u << 16;
    static constexpr uint32_t SR_RM = 1u << 21;

    // 56-bit signed accumulators (stored sign-extended in int64_t)
    int64_t a = 0;
    int64_t b = 0;

    // 24-bit Data ALU input registers (stored both as named refs or flat array via xyPtr)
    union {
        struct { uint32_t x0, x1, y0, y1; };
        uint32_t xy[4];
    };

    // Address Generation Unit (AGU)
    std::array<uint32_t, 8> r{};
    std::array<uint32_t, 8> n{};
    std::array<uint32_t, 8> m{};
    std::array<uint32_t, 8> mBaseMask{}; // 0xFFFFFFFF = linear, 0 = bit-rev, else ~(p2 - 1)
    std::array<uint32_t, 8> mModVal{};   // m[i] & 0x7FFF when modulo
    void updateModCache(uint8_t idx) noexcept {
        const uint32_t mod = m[idx & 7u] & kMask24;
        if ((mod & 0xFFFFu) == 0xFFFFu) {
            mBaseMask[idx & 7u] = 0xFFFFFFFFu;
            mModVal[idx & 7u] = 0u;
            return;
        }
        const uint32_t mv = mod & 0x7FFFu;
        if (mod == 0u || mv == 0u) {
            mBaseMask[idx & 7u] = 0u;
            mModVal[idx & 7u] = 0u;
            return;
        }
        uint32_t p2 = 1u;
        while (p2 <= mv) p2 <<= 1;
        mBaseMask[idx & 7u] = ~(p2 - 1u);
        mModVal[idx & 7u] = mv;
    }

    // Program Control Unit (PCU)
    uint32_t pc  = 0;
    uint32_t sr  = 0x000300u; // IPL = 3 masked on reset
    uint32_t omr = 0x000000u;
    uint32_t la  = 0;
    uint32_t lc  = 0;
    uint32_t vba = 0;
    uint32_t ep  = 0;
    uint32_t sz  = 0;
    uint8_t  sp  = 0;
    std::array<uint32_t, 16> stackH{};
    std::array<uint32_t, 16> stackL{};

    // REP state
    bool     inRep   = false;
    uint32_t repLc   = 0;
    uint32_t savedLc = 0;

    // Internal P / X / Y RAM (24-bit words, heap-backed to keep object small on stack)
    std::vector<uint32_t> pMem;
    std::vector<uint32_t> xMem;
    std::vector<uint32_t> yMem;
    std::array<uint32_t, 256> sineRom{}; // DSP56362 built-in 256-word Y:$0100..$01FF Sine ROM

    // Pre-decoded instruction cache for fast real-time synthesis
    enum class DecKind : uint8_t {
        Uncompiled = 0,
        // Specialized zero-nested-switch super-hot ops:
        FastPm4RdX,
        FastPm4WrX,
        FastPm4RdY,
        FastPm4WrY,
        FastPm4Mpy,
        FastPm8NoAlu,
        FastPm8Mpy,
        FastPm2RegNoAlu,
        FastAluMpy,
        // General decoded parallel ops:
        ParNone,
        ParPm4Single,
        ParPm8Dual,
        ParPm1,
        ParPm2Reg,
        ParPm2Imm,
        ParPm2Ea,
        ParIfcc,
        ParLMove,
        ParPm0,
        ParGeneric,
        Nop,
        Rts,
        Jmp12,
        Jsr12,
        Jcc12,
        BraShort,
        BccShort,
        BccLong,
        BraLong,
        LuaOff7,
        MulShift,
        Tcc,
        AslAsrImm,
        Normf,
        MoveRnDisp,
        MoveLongDisp,
        DoImm,
        Mpyi,
        DmacMulti,
        Extractu,
        Clb,
        MovecImm,
        MovecAa,
        MovepReg,
        ImmAlu,
        AndiOri,
        BitOpConstAddr,
        BitOpEa,
        MovepImmPp,
        FrameSyncBrclr,
        JsrEa,
        Div,
        NonParFallback
    };
    enum class AluKind : uint8_t {
        Nop = 0,
        Mpy,
        AddSubAcc,
        AddSubXy,
        AddSubPair,
        TfrAcc,
        TfrXy,
        Clr,
        Shift1,
        LsrLsl1,
        AbsNeg,
        Cmpm,
        Maxm,
        Tst,
        Rnd,
        Generic
    };
    struct DecodedOp {
        const void* handler = nullptr;
        uint32_t raw     = 0;
        DecKind  kind    = DecKind::Uncompiled;
        AluKind  aluKind = AluKind::Nop;
        uint8_t  aluByte = 0;
        uint8_t  aluMeta = 0;
        uint8_t  a       = 0;
        uint8_t  b       = 0;
        uint8_t  c       = 0;
        uint8_t  d       = 0;
        uint8_t  stepPc  = 1;     // 1 + fused trailing NOP count (never crosses loop end)
        uint8_t  needCcr = 7;     // 3-bit liveness mask: bit0=NZV, bit1=EU, bit2=C (0=dead)
    };
    std::vector<DecodedOp> pCache;
    std::unique_ptr<Dsp56362JitX64> jit_;
    bool pCacheAnalyzed = false;
    bool pHandlersBound = false;
    void analyzeProgramCache();

    // HI08 Host Interface state (mapped on 68331 bus at $0FF9F0..$0FF8F8)
    struct Hi08 {
        uint8_t  icr = 0;       // Host-side ICR (bit 3 = HF0, bit 4 = HF1)
        uint8_t  cvr = 0x12;    // Host-side CVR (bit 7 = HC, bits 6..0 = HV)
        uint8_t  isr = 0x06;    // Host-side ISR (bit 0 = RXDF, bit 1 = TXDE, bit 2 = TRDY, bit 3 = HF2, bit 4 = HF3)
        uint8_t  ivr = 0x0F;
        uint32_t hrx = 0;       // Host -> DSP 24-bit word
        uint32_t htx = 0;       // DSP -> Host 24-bit word
        bool     hrxFull = false;
        bool     htxFull = false;
        uint32_t hcr  = 0;      // DSP-side HCR ($FFFFC2)
        uint32_t hpcr = 0;      // DSP-side HPCR ($FFFFC4)

        // Built-in HI08 Bootstrap ROM state
        bool     booting      = true;
        uint8_t  bootStage    = 0; // 0=waiting count, 1=waiting addr, 2=receiving words
        uint32_t bootCount    = 0;
        uint32_t bootAddr     = 0;
        uint32_t bootLoaded   = 0;
        uint32_t cmdCount     = 0;
        uint8_t  lastHv       = 0;
    } hi08;

    // ESAI + DMA0/DMA1 Audio Interface state
    struct AudioIo {
        // ESAI registers ($FFFFA0..$FFFFBF)
        std::array<uint32_t, 32> esaiRegs{};
        bool tfsPulse = false;

        // DMA0 ($FFFFEC..$FFFFEF): RX1 -> X:$0000..$0003
        // DMA1 ($FFFFE8..$FFFFEB): Y:$0000..$0003 -> TX1
        uint32_t dcr0 = 0, dco0 = 0, ddr0 = 0, dsr0 = 0;
        uint32_t dcr1 = 0, dco1 = 0, ddr1 = 0, dsr1 = 0;

        // Incoming 2-frame RX queue (from upstream DSP's TX1)
        std::array<std::array<int32_t, 4>, 2> rxFrames{};
        int rxFrameIdx = 0;

        // Outgoing 2-frame TX queue (to downstream DSP's RX1 via DMA1)
        std::array<std::array<int32_t, 4>, 2> txFrames{};
        int txFrameCount = 0;

        // Direct ESAI TX0..TX3 output capture (used by DSP0 -> 4x 24-bit DACs)
        std::array<std::array<int32_t, 4>, 2> dacFrames{};
        std::array<int32_t, 4> curDac{};
        uint8_t dacWriteMask = 0;
        int dacFrameCount = 0;
    } audio;

    // Diagnostics / Telemetry
    int      dspId = 0;
    uint32_t silentPairs = 0;     // Consecutive silent pairs with no HI08 activity (for exact idle passthrough)
    uint64_t totalInsns = 0;
    uint32_t unknownOpCount = 0;
    uint32_t lastUnknownPc = 0;
    uint32_t lastUnknownOp = 0;
    bool     runningMainLoop = false;
    bool     waitingForFrame = false;
    bool     voiceSeenSinceSleep = true;

    static constexpr uint32_t kIdleThresholdPairs = 512u;
    void wakeFromHost() {
        silentPairs = 0;
    }
    bool hasActiveSynthVoice() const {
        if (pMem.size() < 0x01A7u || xMem.size() < 0x01FEu || yMem.size() < 0x02FCu) return true;
        // OS v1.20 DSP1..4 (P:$01A2) and DSP5 (P:$01A1) invoke P:$0300 with R1=$0200 (stride $51),
        // R4=$0180 (stride $20): Y:$0208+v*$51 is $FFFFFE when idle/released, while X:$019C/$019D
        // hold the filter and amp envelope levels across sustain and release tails.
        const auto matchLoopArgs = [&](uint32_t base) {
            return pMem[base] == 0x61F400u && pMem[base + 1] == 0x000200u &&
                   pMem[base + 2] == 0x64F400u && pMem[base + 3] == 0x000180u &&
                   pMem[base + 4] == 0x0D0300u;
        };
        if (!matchLoopArgs(0x01A2u) && !matchLoopArgs(0x01A1u) && !matchLoopArgs(0x018Du)) return true;
        for (uint32_t v = 0; v < 4; ++v) {
            if (yMem[0x0208u + v * 0x51u] != 0xFFFFFEu) return true;
            if ((xMem[0x019Cu + v * 0x20u] | xMem[0x019Du + v * 0x20u]) != 0u) return true;
        }
        return false;
    }
    bool canIdleSkip() const {
        if (!runningMainLoop || silentPairs < kIdleThresholdPairs) return false;
        if (hi08.hrxFull || hi08.htxFull) return false;
        return !hasActiveSynthVoice();
    }

    Dsp56362();
    ~Dsp56362();
    Dsp56362(Dsp56362&&) noexcept;
    Dsp56362& operator=(Dsp56362&&) noexcept;
    void reset(int id);

    // Host (MC68331) HI08 bus access (regOffset = 0..7)
    uint8_t  hostRead8(uint8_t regOffset);
    void     hostWrite8(uint8_t regOffset, uint8_t val);
    uint32_t hostRead32Data();
    void     hostWrite32Data(uint32_t val);

    // Step one DSP instruction; returns true if executed (false if stalled waiting for frame/HF0)
    bool step();

    // Run until DSP finishes booting and sets HF2 (ISR bit 3), up to maxInsns.
    void runUntilReady(int maxInsns = 4096);

    // Run one complete DO-FOREVER iteration (produces 2 audio frames of 4 channels each!).
    // Caller loads upstream rxFrames before calling; reads txFrames (DSP1..5) or dacFrames (DSP0) after.
    void runOneAudioPair(int maxInsns = 12000);

    // Direct memory access helpers (exposed for tests & inspector)
    uint32_t readP(uint32_t addr) const;
    void     writeP(uint32_t addr, uint32_t val);
    uint32_t readX(uint32_t addr);
    void     writeX(uint32_t addr, uint32_t val);
    uint32_t readY(uint32_t addr);
    void     writeY(uint32_t addr, uint32_t val);

private:
    static inline int64_t signExt56(int64_t v) {
        return (v << 8) >> 8;
    }
    static inline int32_t signExt24(uint32_t v) {
        int32_t s = static_cast<int32_t>((v & kMask24) << 8);
        return s >> 8;
    }

    inline uint32_t fastReadX(uint32_t addr) {
        addr &= kMask24;
        if (addr < 0xFFFF80u) return xMem[addr & (kMemSize - 1)];
        return readPeriphX(addr);
    }
    inline void fastWriteX(uint32_t addr, uint32_t val) {
        addr &= kMask24;
        val &= kMask24;
        if (addr < 0xFFFF80u) { xMem[addr & (kMemSize - 1)] = val; return; }
        writePeriphX(addr, val);
    }
    inline uint32_t fastReadY(uint32_t addr) {
        addr &= kMask24;
        if (addr < 0xFFFF80u) return yMem[addr & (kMemSize - 1)];
        return readPeriphX(addr);
    }
    inline void fastWriteY(uint32_t addr, uint32_t val) {
        addr &= kMask24;
        val &= kMask24;
        if (addr < 0xFFFF80u) { yMem[addr & (kMemSize - 1)] = val; return; }
        writePeriphX(addr, val);
    }
    inline uint32_t readXyReg(uint8_t xyIdx) const {
        return xy[xyIdx & 3u];
    }
    inline uint32_t fastReadReg(uint8_t idx) {
        if (idx >= REG_X0 && idx <= REG_Y1) return xy[idx - REG_X0];
        if (idx >= REG_R0 && idx <= REG_R7) return r[idx - REG_R0];
        switch (idx) {
            case REG_A:  return fastReadAccLimited(a);
            case REG_B:  return fastReadAccLimited(b);
            case REG_A1: return static_cast<uint32_t>((a >> 24) & kMask24);
            case REG_B1: return static_cast<uint32_t>((b >> 24) & kMask24);
            case REG_A0: return static_cast<uint32_t>(a & kMask24);
            case REG_B0: return static_cast<uint32_t>(b & kMask24);
            default:     return readReg(idx);
        }
    }
    inline void fastWriteReg(uint8_t idx, uint32_t val) {
        val &= kMask24;
        if (idx >= REG_X0 && idx <= REG_Y1) { xy[idx - REG_X0] = val; return; }
        if (idx >= REG_R0 && idx <= REG_R7) { r[idx - REG_R0] = val; return; }
        switch (idx) {
            case REG_A:  a = int64_t(signExt24(val)) << 24; return;
            case REG_B:  b = int64_t(signExt24(val)) << 24; return;
            case REG_A1: a = signExt56((a & ~0x0000FFFFFF000000LL) | (int64_t(val) << 24)); return;
            case REG_B1: b = signExt56((b & ~0x0000FFFFFF000000LL) | (int64_t(val) << 24)); return;
            case REG_A0: a = signExt56((a & ~int64_t(kMask24)) | int64_t(val)); return;
            case REG_B0: b = signExt56((b & ~int64_t(kMask24)) | int64_t(val)); return;
            default:     writeReg(idx, val); return;
        }
    }
    inline uint32_t fastReadAccLimited(int64_t acc) {
        if (sr & (SR_S0 | SR_S1)) return readAccLimited(acc);
        int64_t ext = acc >> 47;
        if (ext != 0 && ext != -1) {
            sr |= SR_L;
            return (acc >= 0) ? 0x7FFFFFu : 0x800000u;
        }
        return static_cast<uint32_t>((acc >> 24) & kMask24);
    }
    inline void fastReadAcc48Limited(int64_t acc, uint32_t& hi, uint32_t& lo) {
        if ((sr & (SR_S0 | SR_S1)) != 0) {
            if (sr & SR_S1) acc = static_cast<int64_t>(static_cast<uint64_t>(acc) << 1);
            else            acc >>= 1;
        }
        int64_t ext = acc >> 47;
        if (ext != 0 && ext != -1) {
            sr |= SR_L;
            if (acc >= 0) { hi = 0x7FFFFFu; lo = 0xFFFFFFu; }
            else          { hi = 0x800000u; lo = 0x000000u; }
            return;
        }
        hi = static_cast<uint32_t>((acc >> 24) & kMask24);
        lo = static_cast<uint32_t>(acc & kMask24);
    }
    inline void fastUpdateCcr(int64_t res56) {
        uint32_t s = sr & ~(SR_N | SR_Z | SR_E | SR_U | SR_V);
        if (res56 == 0) s |= SR_Z;
        if (res56 < 0)  s |= SR_N;
        int64_t v = res56;
        if ((s & (SR_S0 | SR_S1)) != 0) v = (s & SR_S1) ? (v << 1) : (v >> 1);
        int64_t ext = v >> 47;
        if (ext != 0 && ext != -1) s |= SR_E;
        if (((v ^ (v << 1)) & (1LL << 47)) == 0) s |= SR_U;
        sr = s;
    }
    inline void fastUpdateAddrReg(uint8_t regIdx, int32_t delta) {
        uint32_t mod = m[regIdx];
        if (mod == 0xFFFFFFu || mod == 0x00FFFFu) {
            r[regIdx] = static_cast<uint32_t>(r[regIdx] + delta) & kMask24;
            return;
        }
        updateAddrReg(regIdx, delta);
    }
    inline uint32_t fastCalcEaNoExt(uint8_t eaMode) {
        uint8_t mode = (eaMode >> 3) & 7u;
        uint8_t reg  = eaMode & 7u;
        uint32_t addr = r[reg];
        switch (mode) {
            case 4: return addr;
            case 3: fastUpdateAddrReg(reg, +1); return addr;
            case 2: fastUpdateAddrReg(reg, -1); return addr;
            case 1: fastUpdateAddrReg(reg, signExt24(n[reg])); return addr;
            case 0: fastUpdateAddrReg(reg, -signExt24(n[reg])); return addr;
            case 7: fastUpdateAddrReg(reg, -1); return r[reg];
            default: {
                bool isImm = false, usedExt = false; uint32_t extW = 0;
                return calcEa(eaMode, isImm, extW, usedExt, false);
            }
        }
    }

    NL3_COLD_ABI uint8_t  computeLinearMask() const noexcept;
    NL3_COLD_ABI const DecodedOp& getDecoded(uint32_t addr);
    NL3_COLD_ABI void     decodeSlot(uint32_t addr);
    NL3_COLD_ABI void     execDecoded(const DecodedOp& dec);
    inline void execAluFast(const DecodedOp& dec, int64_t& aOut, int64_t& bOut, bool& wA, bool& wB);

    NL3_COLD_ABI uint32_t readReg(uint8_t regIdx);
    NL3_COLD_ABI void     writeReg(uint8_t regIdx, uint32_t val);
    NL3_COLD_ABI uint32_t readAccLimited(int64_t acc); // Read A/B with 24-bit saturation + SR_L flag
    int64_t  readAcc56(int idx) const { return idx == 0 ? a : b; }
    void     writeAcc56(int idx, int64_t v) { if (idx == 0) a = signExt56(v); else b = signExt56(v); }

    void     updateCcrFromAcc(int64_t rawBeforeMask, int64_t res56, bool updateC = false, bool carry = false, bool updateV = false, bool overflow = false);
    bool     evalCond(uint8_t cc) const;
    NL3_COLD_ABI uint32_t calcEa(uint8_t eaMode, bool& isImm, uint32_t& extWord, bool& usedExt, bool fetchExt = true);
    NL3_COLD_ABI void     updateAddrReg(uint8_t regIdx, int32_t delta);

    inline void pushStack(uint32_t hi, uint32_t lo) {
        stackH[sp & 15] = hi & kMask24;
        stackL[sp & 15] = lo & kMask24;
        sp = static_cast<uint8_t>((sp + 1) & 15);
    }
    inline void popStack(uint32_t& hi, uint32_t& lo) {
        sp = static_cast<uint8_t>((sp - 1) & 15);
        hi = stackH[sp & 15];
        lo = stackL[sp & 15];
    }
    NL3_COLD_ABI void     checkLoopEnd();

    // Execute a single opcode word (used both by step() and by HI08 fast interrupt vectors)
    void     execInstruction(uint32_t op, bool inFastInt);
    void     serviceHostCommand();

    NL3_COLD_ABI void     execParallel(uint32_t op, uint8_t moveType);
    NL3_COLD_ABI void     execParallelAlu(uint8_t aluByte, int64_t& aOut, int64_t& bOut, bool& writeA, bool& writeB, bool updateCcr = true);
    NL3_COLD_ABI void     execNonParallel(uint32_t op);

    NL3_COLD_ABI uint32_t readPeriphX(uint32_t addr);
    NL3_COLD_ABI void     writePeriphX(uint32_t addr, uint32_t val);
    void     triggerDma0();
    void     triggerDma1();

    void     initSineRom();
};

} // namespace nl3
