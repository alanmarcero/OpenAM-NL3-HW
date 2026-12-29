#include "hw/Dsp56362.h"
#include "hw/Dsp56362JitX64.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace nl3 {

namespace {

constexpr uint8_t kJjRegs[4] = {
    Dsp56362::REG_X0, Dsp56362::REG_Y0, Dsp56362::REG_X1, Dsp56362::REG_Y1
};
constexpr uint8_t kMulShiftRegs[4] = {
    Dsp56362::REG_Y1, Dsp56362::REG_X0, Dsp56362::REG_Y0, Dsp56362::REG_X1
};
constexpr uint8_t kQqqMpy[8][2] = {
    { Dsp56362::REG_X0, Dsp56362::REG_X0 },
    { Dsp56362::REG_Y0, Dsp56362::REG_Y0 },
    { Dsp56362::REG_X1, Dsp56362::REG_X0 },
    { Dsp56362::REG_Y1, Dsp56362::REG_Y0 },
    { Dsp56362::REG_X0, Dsp56362::REG_Y1 },
    { Dsp56362::REG_Y0, Dsp56362::REG_X0 },
    { Dsp56362::REG_X1, Dsp56362::REG_Y0 },
    { Dsp56362::REG_Y1, Dsp56362::REG_X1 },
};
constexpr uint8_t kQqqqMpy[16][2] = {
    { Dsp56362::REG_X0, Dsp56362::REG_X0 },
    { Dsp56362::REG_Y0, Dsp56362::REG_Y0 },
    { Dsp56362::REG_X1, Dsp56362::REG_X0 },
    { Dsp56362::REG_Y1, Dsp56362::REG_Y0 },
    { Dsp56362::REG_X0, Dsp56362::REG_Y1 },
    { Dsp56362::REG_Y0, Dsp56362::REG_X0 },
    { Dsp56362::REG_X1, Dsp56362::REG_Y0 },
    { Dsp56362::REG_Y1, Dsp56362::REG_X1 },
    { Dsp56362::REG_X1, Dsp56362::REG_X1 },
    { Dsp56362::REG_Y1, Dsp56362::REG_Y1 },
    { Dsp56362::REG_X0, Dsp56362::REG_X1 },
    { Dsp56362::REG_Y0, Dsp56362::REG_Y1 },
    { Dsp56362::REG_Y1, Dsp56362::REG_X0 },
    { Dsp56362::REG_X0, Dsp56362::REG_Y0 },
    { Dsp56362::REG_Y0, Dsp56362::REG_X1 },
    { Dsp56362::REG_X1, Dsp56362::REG_Y1 },
};
constexpr uint8_t kTccPairs[16][2] = {
    { Dsp56362::REG_B,  Dsp56362::REG_A },
    { Dsp56362::REG_A,  Dsp56362::REG_B },
    { 0, 0 }, { 0, 0 }, { 0, 0 }, { 0, 0 }, { 0, 0 }, { 0, 0 },
    { Dsp56362::REG_X0, Dsp56362::REG_A },
    { Dsp56362::REG_X0, Dsp56362::REG_B },
    { Dsp56362::REG_Y0, Dsp56362::REG_A },
    { Dsp56362::REG_Y0, Dsp56362::REG_B },
    { Dsp56362::REG_X1, Dsp56362::REG_A },
    { Dsp56362::REG_X1, Dsp56362::REG_B },
    { Dsp56362::REG_Y1, Dsp56362::REG_A },
    { Dsp56362::REG_Y1, Dsp56362::REG_B },
};

inline uint8_t decodeSssReg(uint8_t sss) {
    switch (sss & 7) {
        case 2: return Dsp56362::REG_A1;
        case 3: return Dsp56362::REG_B1;
        case 4: return Dsp56362::REG_X0;
        case 5: return Dsp56362::REG_Y0;
        case 6: return Dsp56362::REG_X1;
        case 7: return Dsp56362::REG_Y1;
        default: return 0;
    }
}

inline int64_t roundAcc56(int64_t acc, uint32_t srFlags) {
    const bool twoComplementRound = (srFlags & 0x00200000u) != 0; // SR_RM
#if defined(__clang__) || defined(__GNUC__)
    if (__builtin_expect((srFlags & 0x00000C00u) != 0u, 0)) {
#else
    if ((srFlags & 0x00000C00u) != 0u) {
#endif
        const int64_t half = (srFlags & 0x00000800u) ? 0x00400000LL : 0x01000000LL; // SR_S1: bit 22, SR_S0: bit 24
        const int64_t mask = (half << 1) - 1;
        int64_t res = acc + half;
        if (!twoComplementRound && (res & mask) == 0) res &= ~(mask + 1);
        return res & ~mask;
    }
    constexpr int64_t kHalf = 0x0000000000800000LL;
    int64_t res = acc + kHalf;
    if (!twoComplementRound && (res & 0x00FFFFFFLL) == 0) res &= ~0x01000000LL;
    return res & ~0x00FFFFFFLL;
}

} // namespace

Dsp56362::Dsp56362()
    : pMem(kMemSize, 0), xMem(kMemSize, 0), yMem(kMemSize, 0), pCache(kMemSize),
      jit_(std::make_unique<Dsp56362JitX64>()) {
    initSineRom();
    reset(0);
}

Dsp56362::~Dsp56362() = default;
Dsp56362::Dsp56362(Dsp56362&&) noexcept = default;
Dsp56362& Dsp56362::operator=(Dsp56362&&) noexcept = default;

void Dsp56362::initSineRom() {
    constexpr double kTwoPi = 6.283185307179586476925286766559;
    for (int i = 0; i < 256; ++i) {
        double s = std::sin(kTwoPi * double(i) / 256.0);
        int32_t v = static_cast<int32_t>(std::llround(s * 8388607.0));
        if (v > 8388607) v = 8388607;
        if (v < -8388608) v = -8388608;
        sineRom[size_t(i)] = static_cast<uint32_t>(v) & kMask24;
    }
}

void Dsp56362::reset(int id) {
    dspId = id;
    a = 0;
    b = 0;
    x0 = x1 = y0 = y1 = 0;
    r.fill(0);
    n.fill(0);
    m.fill(0xFFFFFFu); // Linear addressing on reset
    mBaseMask.fill(0xFFFFFFFFu);
    mModVal.fill(0u);
    pc  = 0;
    sr  = 0x000300u;
    omr = 0x000000u;
    la  = 0;
    lc  = 0;
    vba = 0;
    ep  = 0;
    sz  = 0;
    sp  = 0;
    stackH.fill(0);
    stackL.fill(0);
    inRep = false;
    repLc = savedLc = 0;

    pMem.assign(kMemSize, 0);
    xMem.assign(kMemSize, 0);
    yMem.assign(kMemSize, 0);
    pCache.assign(kMemSize, DecodedOp{});
    if (jit_) jit_->invalidate();
    pCacheAnalyzed = false;
    pHandlersBound = false;

    hi08 = Hi08{};
    audio = AudioIo{};

    silentPairs = 0;
    totalInsns = 0;
    unknownOpCount = 0;
    lastUnknownPc = 0;
    lastUnknownOp = 0;
    runningMainLoop = false;
    waitingForFrame = false;
    voiceSeenSinceSleep = true;
}

uint32_t Dsp56362::readP(uint32_t addr) const {
    return pMem[addr & (kMemSize - 1)];
}

void Dsp56362::writeP(uint32_t addr, uint32_t val) {
    uint32_t idx = addr & (kMemSize - 1);
    pMem[idx] = val & kMask24;
    pCache[idx].kind = DecKind::Uncompiled;
    pCache[idx].handler = nullptr;
    if (jit_) jit_->invalidate();
    pCacheAnalyzed = false;
    pHandlersBound = false;
}

uint32_t Dsp56362::readX(uint32_t addr) {
    addr &= kMask24;
    if (addr >= 0xFFFF80u) return readPeriphX(addr);
    return xMem[addr & (kMemSize - 1)];
}

void Dsp56362::writeX(uint32_t addr, uint32_t val) {
    addr &= kMask24;
    val &= kMask24;
    if (addr >= 0xFFFF80u) {
        writePeriphX(addr, val);
        return;
    }
    xMem[addr & (kMemSize - 1)] = val;
}

uint32_t Dsp56362::readY(uint32_t addr) {
    addr &= kMask24;
    if (addr >= 0xFFFF80u) return readPeriphX(addr);
    return yMem[addr & (kMemSize - 1)];
}

void Dsp56362::writeY(uint32_t addr, uint32_t val) {
    addr &= kMask24;
    val &= kMask24;
    if (addr >= 0xFFFF80u) {
        writePeriphX(addr, val);
        return;
    }
    yMem[addr & (kMemSize - 1)] = val;
}

// -----------------------------------------------------------------------------
// HI08 Host Interface (MC68331 <-> DSP56362)
// -----------------------------------------------------------------------------
uint8_t Dsp56362::hostRead8(uint8_t regOffset) {
    switch (regOffset & 7) {
        case 0: return hi08.icr;
        case 1: return hi08.cvr;
        case 2: {
            uint8_t isr = 0;
            if (hi08.htxFull) isr |= 0x01u; // RXDF
            if (!hi08.hrxFull) isr |= 0x02u; // TXDE
            if (!hi08.hrxFull) isr |= 0x04u; // TRDY
            if (hi08.hcr & 0x08u) isr |= 0x08u; // HF2 (HCR bit 3 -> ISR bit 3)
            if (hi08.hcr & 0x10u) isr |= 0x10u; // HF3 (HCR bit 4 -> ISR bit 4)
            return isr;
        }
        case 3: return hi08.ivr;
        case 4: return 0;
        case 5: return static_cast<uint8_t>((hi08.htx >> 16) & 0xFFu);
        case 6: return static_cast<uint8_t>((hi08.htx >> 8) & 0xFFu);
        case 7:
            hi08.htxFull = false;
            return static_cast<uint8_t>(hi08.htx & 0xFFu);
    }
    return 0;
}

uint32_t Dsp56362::hostRead32Data() {
    uint32_t v = hi08.htx & kMask24;
    hi08.htxFull = false;
    return v;
}

void Dsp56362::hostWrite8(uint8_t regOffset, uint8_t val) {
    wakeFromHost();
    switch (regOffset & 7) {
        case 0:
            hi08.icr = val;
            break;
        case 1:
            hi08.cvr = val;
            if ((val & 0x80u) && !hi08.booting) {
                ++hi08.cmdCount;
                hi08.lastHv = val & 0x7Fu;
                serviceHostCommand();
            }
            break;
        case 3:
            hi08.ivr = val;
            break;
        case 5:
            hi08.hrx = (hi08.hrx & 0x00FFFFu) | (uint32_t(val) << 16);
            break;
        case 6:
            hi08.hrx = (hi08.hrx & 0xFF00FFu) | (uint32_t(val) << 8);
            break;
        case 7:
            hi08.hrx = (hi08.hrx & 0xFFFF00u) | uint32_t(val);
            hostWrite32Data(hi08.hrx);
            break;
    }
}

void Dsp56362::hostWrite32Data(uint32_t val) {
    wakeFromHost();
    val &= kMask24;
    if (hi08.booting) {
        // Motorola DSP56362 HI08 Bootstrap ROM protocol:
        // Word 0: number of 24-bit P-memory words
        // Word 1: starting P-memory address
        // Words 2..N+1: P-memory program words -> then jump to startAddr
        if (hi08.bootStage == 0) {
            hi08.bootCount = val;
            hi08.bootStage = 1;
        } else if (hi08.bootStage == 1) {
            hi08.bootAddr = val;
            hi08.bootLoaded = 0;
            hi08.bootStage = 2;
        } else if (hi08.bootStage == 2) {
            writeP((hi08.bootAddr + hi08.bootLoaded) & kMask24, val);
            hi08.bootLoaded++;
            if (hi08.bootLoaded >= hi08.bootCount) {
                hi08.booting = false;
                pc = hi08.bootAddr & kMask24;
                // Immediately run DSP boot initialization until it sets HF2!
                runUntilReady(4096);
            }
        }
        return;
    }

    hi08.hrx = val;
    hi08.hrxFull = true;
}

void Dsp56362::serviceHostCommand() {
    // Motorola DSP56300 Host Command Vector:
    // HV = CVR[6:0], vector address = VBA + (HV << 1)
    uint32_t hv = hi08.cvr & 0x7Fu;
    uint32_t vecAddr = (vba + (hv << 1)) & kMask24;
    hi08.cvr &= 0x7Fu; // Clear HC immediately as vector is dispatched

    uint32_t w0 = readP(vecAddr);
    uint32_t w1 = readP(vecAddr + 1);

    // Check if vector is a long interrupt (JSR / BSR / JScc / BScc at w0)
    // In NL3 DSP: P:$007C = 0BF080 000285 (JSR $0285), P:$007E = 0BF080 000289 (JSR $0289)!
    if ((w0 & 0xFFF000u) == 0x0BF000u && (w0 & 0x000FFFu) == 0x000080u) {
        // JSR >xxxx (long interrupt handler ending in RTI!)
        uint32_t savedPc = pc;
        uint32_t savedSr = sr;
        pushStack(savedPc, savedSr);
        pc = w1 & kMask24;
        uint8_t baseSp = sp;
        for (int guard = 0; guard < 128; ++guard) {
            uint32_t op = readP(pc);
            pc = (pc + 1) & kMask24;
            execInstruction(op, false);
            if (sp < baseSp) break; // RTI returned!
        }
        return;
    }

    // Fast interrupt (2-word vector executed without touching PC/SR/stack!)
    // Handle possible 2-word instruction at vecAddr (e.g. P:$0090 = 087086 FFFFC7!)
    uint32_t savedPc = pc;
    pc = (vecAddr + 1) & kMask24;
    execInstruction(w0, true);
    if (pc == ((vecAddr + 1) & kMask24)) {
        // w0 was a 1-word instruction -> also execute w1
        pc = (vecAddr + 2) & kMask24;
        if (w1 != 0) execInstruction(w1, true);
    }
    pc = savedPc;
}

// -----------------------------------------------------------------------------
// DSP56362 Peripherals ($FFFF80..$FFFFFF): ESAI, HI08, DMA0/1, PLL
// -----------------------------------------------------------------------------
NL3_COLD_ABI uint32_t Dsp56362::readPeriphX(uint32_t addr) {
    if (addr >= 0xFFFFA0u && addr <= 0xFFFFBFu) {
        uint32_t idx = addr - 0xFFFFA0u;
        if (addr == 0xFFFFB3u) { // SAISR
            uint32_t v = audio.esaiRegs[idx] | 0x0000C0u; // TDE=1, RDF=1
            if (audio.tfsPulse) {
                v |= (1u << 13);          // TFS (bit 13)
                if (runningMainLoop) audio.tfsPulse = false; // Auto-clear after sync passes!
            }
            return v;
        }
        return audio.esaiRegs[idx];
    }
    switch (addr) {
        case 0xFFFFC2u: return hi08.hcr;
        case 0xFFFFC3u: { // HSR (Host Status Register)
            uint32_t hsr = 0x000002u; // HTDE=1 (always ready for DSP->Host)
            if (hi08.hrxFull) hsr |= 0x01u; // HRDF
            if (hi08.icr & 0x08u) hsr |= 0x08u; // HF0 (ICR bit 3 -> HSR bit 3!)
            if (hi08.icr & 0x10u) hsr |= 0x10u; // HF1 (ICR bit 4 -> HSR bit 4!)
            if (hi08.cvr & 0x80u) hsr |= 0x04u; // HCP
            return hsr;
        }
        case 0xFFFFC4u: return hi08.hpcr;
        case 0xFFFFC6u: // HRX (Host Receive Data)
            hi08.hrxFull = false;
            return hi08.hrx & kMask24;
        case 0xFFFFC7u: return hi08.htx & kMask24;
        case 0xFFFFE8u: return audio.dcr1;
        case 0xFFFFE9u: return audio.dco1;
        case 0xFFFFEAu: return audio.ddr1;
        case 0xFFFFEBu: return audio.dsr1;
        case 0xFFFFECu: return audio.dcr0;
        case 0xFFFFEDu: return audio.dco0;
        case 0xFFFFEEu: return audio.ddr0;
        case 0xFFFFEFu: return audio.dsr0;
        default: return 0;
    }
}

NL3_COLD_ABI void Dsp56362::writePeriphX(uint32_t addr, uint32_t val) {
    val &= kMask24;
    if (addr >= 0xFFFFA0u && addr <= 0xFFFFBFu) {
        uint32_t idx = addr - 0xFFFFA0u;
        audio.esaiRegs[idx] = val;
        // Direct ESAI TX0..TX3 capture (DSP0 writes final 4-channel DAC audio here!)
        if (addr >= 0xFFFFA0u && addr <= 0xFFFFA3u && runningMainLoop) {
            int ch = static_cast<int>(addr - 0xFFFFA0u);
            audio.curDac[size_t(ch)] = signExt24(val);
            audio.dacWriteMask |= static_cast<uint8_t>(1u << ch);
            if (audio.dacWriteMask == 0x0Fu) {
                if (audio.dacFrameCount < 2) {
                    audio.dacFrames[size_t(audio.dacFrameCount)] = audio.curDac;
                    audio.dacFrameCount++;
                }
                audio.dacWriteMask = 0;
            }
        }
        return;
    }
    switch (addr) {
        case 0xFFFFC2u: hi08.hcr  = val; break;
        case 0xFFFFC4u: hi08.hpcr = val; break;
        case 0xFFFFC7u: // HTX (DSP -> Host Transmit Data)
            hi08.htx = val;
            hi08.htxFull = true;
            break;
        case 0xFFFFE8u:
            audio.dcr1 = val;
            if (val & 0x800000u) triggerDma1();
            break;
        case 0xFFFFE9u: audio.dco1 = val; break;
        case 0xFFFFEAu: audio.ddr1 = val; break;
        case 0xFFFFEBu: audio.dsr1 = val; break;
        case 0xFFFFECu:
            audio.dcr0 = val;
            if (val & 0x800000u) triggerDma0();
            break;
        case 0xFFFFEDu: audio.dco0 = val; break;
        case 0xFFFFEEu: audio.ddr0 = val; break;
        case 0xFFFFEFu: audio.dsr0 = val; break;
        default: break;
    }
}

void Dsp56362::triggerDma0() {
    // DMA0: ESAI RX1 ($FFFFA9) -> X:(ddr0..ddr0+dco0) (4 words = 4 TDM audio channels)
    uint32_t count = (audio.dco0 & 0xFFu) + 1u;
    if (count > 4) count = 4;
    uint32_t dstSpace = (audio.dcr0 >> 2) & 3u;
    uint32_t dst = audio.ddr0 & (kMemSize - 1);
    int fi = (audio.rxFrameIdx < 2) ? audio.rxFrameIdx : 1;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t w = static_cast<uint32_t>(audio.rxFrames[size_t(fi)][i]) & kMask24;
        if (dstSpace == 1) yMem[(dst + i) & (kMemSize - 1)] = w;
        else               xMem[(dst + i) & (kMemSize - 1)] = w;
    }
    if (audio.rxFrameIdx < 2) audio.rxFrameIdx++;
    audio.dcr0 &= ~0x800000u; // Clear DE upon completion
}

void Dsp56362::triggerDma1() {
    // DMA1: Y:(dsr1..dsr1+dco1) -> ESAI TX1 ($FFFFA1) (4 words = 4 TDM audio channels)
    uint32_t count = (audio.dco1 & 0xFFu) + 1u;
    if (count > 4) count = 4;
    uint32_t srcSpace = audio.dcr1 & 3u;
    uint32_t src = audio.dsr1 & (kMemSize - 1);
    std::array<int32_t, 4> frame{};
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t w = (srcSpace == 1) ? yMem[(src + i) & (kMemSize - 1)]
                                     : xMem[(src + i) & (kMemSize - 1)];
        frame[i] = signExt24(w);
    }
    if (audio.txFrameCount < 2) {
        audio.txFrames[size_t(audio.txFrameCount)] = frame;
        audio.txFrameCount++;
    }
    audio.dcr1 &= ~0x800000u; // Clear DE upon completion
}

// -----------------------------------------------------------------------------
// Register Read / Write & Accumulator Limiting / CCR
// -----------------------------------------------------------------------------
NL3_COLD_ABI uint32_t Dsp56362::readAccLimited(int64_t acc) {
    // Apply scaling mode (S0=scale down >>1, S1=scale up <<1)
    if (sr & SR_S1) acc <<= 1;
    else if (sr & SR_S0) acc >>= 1;

    int64_t ext = acc >> 47;
    if (ext != 0 && ext != -1) {
        sr |= SR_L;
        return (acc >= 0) ? 0x7FFFFFu : 0x800000u;
    }
    return static_cast<uint32_t>((acc >> 24) & kMask24);
}

NL3_COLD_ABI uint32_t Dsp56362::readReg(uint8_t idx) {
    switch (idx & 0x3Fu) {
        case REG_X0: return x0;
        case REG_X1: return x1;
        case REG_Y0: return y0;
        case REG_Y1: return y1;
        case REG_A0: return static_cast<uint32_t>(a & kMask24);
        case REG_B0: return static_cast<uint32_t>(b & kMask24);
        case REG_A2: return static_cast<uint32_t>(static_cast<int32_t>(static_cast<int8_t>((a >> 48) & 0xFFu))) & kMask24;
        case REG_B2: return static_cast<uint32_t>(static_cast<int32_t>(static_cast<int8_t>((b >> 48) & 0xFFu))) & kMask24;
        case REG_A1: return static_cast<uint32_t>((a >> 24) & kMask24);
        case REG_B1: return static_cast<uint32_t>((b >> 24) & kMask24);
        case REG_A:  return readAccLimited(a);
        case REG_B:  return readAccLimited(b);
        case REG_R0: case REG_R1: case REG_R2: case REG_R3:
        case REG_R4: case REG_R5: case REG_R6: case REG_R7:
            return r[idx - REG_R0];
        case REG_N0: case REG_N1: case REG_N2: case REG_N3:
        case REG_N4: case REG_N5: case REG_N6: case REG_N7:
            return n[idx - REG_N0];
        case REG_M0: case REG_M1: case REG_M2: case REG_M3:
        case REG_M4: case REG_M5: case REG_M6: case REG_M7:
            return m[idx - REG_M0];
        case REG_EP:  return ep;
        case REG_VBA: return vba;
        case REG_SC:  return sp & 0x1Fu;
        case REG_SZ:  return sz;
        case REG_SR:  return sr & 0xFBEFFFu;
        case REG_OMR: return omr & 0xFFFFDFu;
        case REG_SP:  return sp & 0x3Fu;
        case REG_SSH: {
            uint32_t v = (sp > 0) ? stackH[(sp - 1) & 15] : 0;
            if (sp > 0) --sp;
            return v;
        }
        case REG_SSL: return (sp > 0) ? stackL[(sp - 1) & 15] : 0;
        case REG_LA:  return la;
        case REG_LC:  return lc;
        default: return 0;
    }
}

NL3_COLD_ABI void Dsp56362::writeReg(uint8_t idx, uint32_t val) {
    val &= kMask24;
    switch (idx & 0x3Fu) {
        case REG_X0: x0 = val; break;
        case REG_X1: x1 = val; break;
        case REG_Y0: y0 = val; break;
        case REG_Y1: y1 = val; break;
        case REG_A0: a = signExt56((a & ~int64_t(kMask24)) | int64_t(val)); break;
        case REG_B0: b = signExt56((b & ~int64_t(kMask24)) | int64_t(val)); break;
        case REG_A2: a = signExt56((a & 0x0000FFFFFFFFFFFFLL) | (int64_t(val & 0xFFu) << 48)); break;
        case REG_B2: b = signExt56((b & 0x0000FFFFFFFFFFFFLL) | (int64_t(val & 0xFFu) << 48)); break;
        case REG_A1: a = signExt56((a & ~0x0000FFFFFF000000LL) | (int64_t(val) << 24)); break;
        case REG_B1: b = signExt56((b & ~0x0000FFFFFF000000LL) | (int64_t(val) << 24)); break;
        case REG_A:  a = int64_t(signExt24(val)) << 24; break;
        case REG_B:  b = int64_t(signExt24(val)) << 24; break;
        case REG_R0: case REG_R1: case REG_R2: case REG_R3:
        case REG_R4: case REG_R5: case REG_R6: case REG_R7:
            r[idx - REG_R0] = val; break;
        case REG_N0: case REG_N1: case REG_N2: case REG_N3:
        case REG_N4: case REG_N5: case REG_N6: case REG_N7:
            n[idx - REG_N0] = val; break;
        case REG_M0: case REG_M1: case REG_M2: case REG_M3:
        case REG_M4: case REG_M5: case REG_M6: case REG_M7:
            m[idx - REG_M0] = val;
            updateModCache(static_cast<uint8_t>(idx - REG_M0));
            break;
        case REG_EP:  ep  = val; break;
        case REG_VBA: vba = val & 0xFFFF00u; break;
        case REG_SZ:  sz  = val; break;
        case REG_SR:  sr  = val & 0xFBEFFFu; break;
        case REG_OMR: omr = val & 0xFFFFDFu; break;
        case REG_SP:  sp  = static_cast<uint8_t>(val & 0x3Fu); break;
        case REG_SSH: pushStack(val, 0); break;
        case REG_SSL: if (sp > 0) stackL[(sp - 1) & 15] = val; break;
        case REG_LA:  la  = val; break;
        case REG_LC:  lc  = val; break;
        default: break;
    }
}

void Dsp56362::updateCcrFromAcc(int64_t /*raw*/, int64_t res56, bool updateC, bool carry, bool updateV, bool overflow) {
    // Update N, Z, E, U, and optionally V, L, C
    uint32_t clearMask = SR_N | SR_Z | SR_E | SR_U;
    if (updateV) clearMask |= SR_V;
    if (updateC) clearMask |= SR_C;
    sr &= ~clearMask;

    if (res56 == 0) sr |= SR_Z;
    if (res56 < 0)  sr |= SR_N;

    // Extension (E) & Unnormalized (U) depend on scaling mode S1:S0 (DSP56300FM)
    int64_t v = res56;
    if ((sr & (SR_S0 | SR_S1)) != 0) v = (sr & SR_S1) ? (v << 1) : (v >> 1);
    int64_t ext = v >> 47;
    if (ext != 0 && ext != -1) sr |= SR_E;
    if (((v ^ (v << 1)) & (1LL << 47)) == 0) sr |= SR_U;

    if (updateV && overflow) {
        sr |= (SR_V | SR_L);
    }
    if (updateC && carry) {
        sr |= SR_C;
    }
}

bool Dsp56362::evalCond(uint8_t cc) const {
    bool c = (sr & SR_C) != 0;
    bool v = (sr & SR_V) != 0;
    bool z = (sr & SR_Z) != 0;
    bool n = (sr & SR_N) != 0;
    bool u = (sr & SR_U) != 0;
    bool e = (sr & SR_E) != 0;
    bool l = (sr & SR_L) != 0;
    switch (cc & 0xFu) {
        case 0x0: return !c;                 // CC (HS)
        case 0x1: return n == v;             // GE
        case 0x2: return !z;                 // NE
        case 0x3: return !n;                 // PL
        case 0x4: return !(z || (!u && !e)); // NN
        case 0x5: return !e;                 // EC
        case 0x6: return !l;                 // LC
        case 0x7: return !z && (n == v);     // GT
        case 0x8: return c;                  // CS (LO)
        case 0x9: return n != v;             // LT
        case 0xA: return z;                  // EQ
        case 0xB: return n;                  // MI
        case 0xC: return z || (!u && !e);    // NR
        case 0xD: return e;                  // ES
        case 0xE: return l;                  // LS
        case 0xF: return z || (n != v);      // LE
    }
    return false;
}

NL3_COLD_ABI uint8_t Dsp56362::computeLinearMask() const noexcept {
    uint8_t mask = 0u;
    for (uint8_t i = 0u; i < 8u; ++i) {
        if ((m[i] & 0xFFFFu) == 0xFFFFu)
            mask |= static_cast<uint8_t>(1u << i);
    }
    return mask;
}

NL3_COLD_ABI void Dsp56362::updateAddrReg(uint8_t regIdx, int32_t delta) {
    uint32_t mod = m[regIdx] & kMask24;
    uint32_t cur = r[regIdx] & kMask24;
    if (mod == 0xFFFFFFu || mod == 0x00FFFFu) {
        r[regIdx] = static_cast<uint32_t>(cur + delta) & kMask24;
        return;
    }
    if (mod == 0) {
        // Bit-reverse carry add (16-bit/24-bit reverse carry)
        uint32_t revC = 0, revD = 0;
        uint32_t d = static_cast<uint32_t>(delta);
        for (int bIdx = 0; bIdx < 16; ++bIdx) {
            revC = (revC << 1) | ((cur >> bIdx) & 1u);
            revD = (revD << 1) | ((d >> bIdx) & 1u);
        }
        uint32_t sum = (revC + revD) & 0xFFFFu;
        uint32_t out = 0;
        for (int bIdx = 0; bIdx < 16; ++bIdx) {
            out = (out << 1) | ((sum >> bIdx) & 1u);
        }
        r[regIdx] = (cur & 0xFF0000u) | out;
        return;
    }
    // Modulo (mod + 1) arithmetic (for 1 <= mod <= 0x7FFF)
    uint32_t mVal = mod & 0x7FFFu;
#if defined(__GNUC__) || defined(__clang__)
    uint32_t p2 = (mVal != 0u) ? (1u << (32 - __builtin_clz(mVal))) : 1u;
#else
    uint32_t p2 = 1;
    while (p2 <= mVal) p2 <<= 1;
#endif
    uint32_t base  = cur & ~(p2 - 1u);
    int32_t  lo    = static_cast<int32_t>(base);
    int32_t  hi    = static_cast<int32_t>(base + mVal);
    int32_t  span  = static_cast<int32_t>(mVal + 1u);
    int32_t  next  = static_cast<int32_t>(cur) + delta;
    if (next > hi) next -= span;
    else if (next < lo) next += span;
    r[regIdx] = static_cast<uint32_t>(next) & kMask24;
}

NL3_COLD_ABI uint32_t Dsp56362::calcEa(uint8_t eaMode, bool& isImm, uint32_t& extWord, bool& usedExt, bool fetchExt) {
    isImm = false;
    usedExt = false;
    uint8_t mode = (eaMode >> 3) & 7u;
    uint8_t reg  = eaMode & 7u;
    uint32_t addr = r[reg];

    switch (mode) {
        case 0: // (Rn)-Nn
            updateAddrReg(reg, -signExt24(n[reg]));
            return addr;
        case 1: // (Rn)+Nn
            updateAddrReg(reg, signExt24(n[reg]));
            return addr;
        case 2: // (Rn)-
            updateAddrReg(reg, -1);
            return addr;
        case 3: // (Rn)+
            updateAddrReg(reg, +1);
            return addr;
        case 4: // (Rn)
            return addr;
        case 5: { // (Rn+Nn) — does NOT modify Rn!
            uint32_t saved = r[reg];
            updateAddrReg(reg, signExt24(n[reg]));
            uint32_t eff = r[reg];
            r[reg] = saved;
            return eff;
        }
        case 6: // Absolute address (reg==0) or Immediate (reg==4)
            usedExt = true;
            if (fetchExt) {
                extWord = readP(pc);
                pc = (pc + 1) & kMask24;
            }
            if ((reg & 4u) != 0) {
                isImm = true;
                return extWord;
            }
            return extWord;
        case 7: // -(Rn)
            updateAddrReg(reg, -1);
            return r[reg];
    }
    return addr;
}

NL3_COLD_ABI void Dsp56362::checkLoopEnd() {
    if ((sr & SR_LF) == 0) return;
    // Note: pc has already advanced past the instruction at `la` -> check if `(pc - 1) == la`
    // Actually we check right after executing the instruction whose end is `la`!
    // Caller passes whether lastPc == la or checks pc == (la + 1).
    if (pc == ((la + 1) & kMask24)) {
        if (sr & SR_FV) {
            // DO FOREVER: loop back to top of stack (SSH) unconditionally!
            pc = stackH[(sp - 1) & 15];
            return;
        }
        if (lc > 1) {
            --lc;
            pc = stackH[(sp - 1) & 15];
        } else {
            // End of hardware DO loop! Pop SSH/SSL (start addr, saved SR), then LA/LC!
            uint32_t dummyH, savedSr;
            popStack(dummyH, savedSr);
            popStack(la, lc);
            sr = (sr & ~(SR_LF | SR_FV)) | (savedSr & (SR_LF | SR_FV));
        }
    }
}

// -----------------------------------------------------------------------------
// Parallel ALU Execution (bits 7..0 of parallel instructions)
// -----------------------------------------------------------------------------
NL3_COLD_ABI void Dsp56362::execParallelAlu(uint8_t aluByte, int64_t& aOut, int64_t& bOut,
                                           bool& writeA, bool& writeB, bool updateCcr) {
    writeA = false;
    writeB = false;
    aOut = a;
    bOut = b;
    if (aluByte == 0x00) return; // MOVE (ALU NOP)

    auto setDest = [&](int dIdx, int64_t val) {
        val = signExt56(val);
        if (dIdx == 0) { aOut = val; writeA = true; }
        else           { bOut = val; writeB = true; }
    };

    if (aluByte & 0x80u) {
        // Multiply / MAC: 1 QQQ d kkk
        uint8_t qqq  = (aluByte >> 4) & 7u;
        int dIdx     = (aluByte >> 3) & 1;
        bool negate  = ((aluByte >> 2) & 1u) != 0;
        uint8_t kind = aluByte & 3u; // 0=MPY, 1=MPYR, 2=MAC, 3=MACR

        int64_t s1 = signExt24(readReg(kQqqMpy[qqq][0]));
        int64_t s2 = signExt24(readReg(kQqqMpy[qqq][1]));
        int64_t prod = (s1 * s2) << 1;
        if (negate) prod = -prod;

        int64_t res = (kind >= 2) ? (readAcc56(dIdx) + prod) : prod;
        if (kind == 1 || kind == 3) {
            res = roundAcc56(res, sr);
        }
        int64_t res56 = signExt56(res);
        bool ovf = (res != res56);
        setDest(dIdx, res56);
        if (updateCcr) updateCcrFromAcc(res, res56, false, false, true, ovf);
        return;
    }

    uint8_t jjj = (aluByte >> 4) & 7u;
    int dIdx    = (aluByte >> 3) & 1;
    int sIdx    = dIdx ^ 1;
    uint8_t kkk = aluByte & 7u;
    int64_t accD = readAcc56(dIdx);
    int64_t accS = readAcc56(sIdx);

    auto doAdd56 = [&](int64_t dst, int64_t src, bool isSub, uint64_t cin = 0) {
        // 56-bit add/sub with exact carry and signed overflow (handles cin with src=-1 and CMPM -2^55)
        const uint64_t uDst = static_cast<uint64_t>(dst) & 0x00FFFFFFFFFFFFFFULL;
        const uint64_t uSrc = static_cast<uint64_t>(src) & 0x00FFFFFFFFFFFFFFULL;
        const uint64_t uRes = isSub ? (uDst - uSrc - cin) : (uDst + uSrc + cin);
        const bool carry = isSub ? (uDst < uSrc + cin) : ((uRes >> 56) != 0);
        const int64_t full = isSub ? (dst - src - static_cast<int64_t>(cin)) : (dst + src + static_cast<int64_t>(cin));
        const int64_t res56 = signExt56(static_cast<int64_t>(uRes));
        const bool ovf = (full != res56);
        if (updateCcr) updateCcrFromAcc(res56, res56, true, carry, true, ovf);
        return res56;
    };

    switch (jjj) {
        case 0:
            switch (kkk) {
                case 1: // TFR S, D
                    setDest(dIdx, accS);
                    return;
                case 2: // ADDR S, D -> (D >> 1) + S
                    setDest(dIdx, doAdd56(accD >> 1, accS, false));
                    return;
                case 3: // TST D
                    if (updateCcr) updateCcrFromAcc(accD, accD, false, false, true, false);
                    return;
                case 5: // CMP S, D
                    doAdd56(accD, accS, true);
                    return;
                case 6: // SUBR S, D -> (D >> 1) - S
                    setDest(dIdx, doAdd56(accD >> 1, accS, true));
                    return;
                case 7: { // CMPM S, D -> |D| - |S|
                    int64_t ad = (accD < 0) ? -accD : accD;
                    int64_t as = (accS < 0) ? -accS : accS;
                    doAdd56(ad, as, true);
                    return;
                }
            }
            return;

        case 1:
            switch (kkk) {
                case 0: // ADD S, D
                    setDest(dIdx, doAdd56(accD, accS, false));
                    return;
                case 1: { // RND D
                    int64_t res = roundAcc56(accD, sr);
                    int64_t res56 = signExt56(res);
                    setDest(dIdx, res56);
                    if (updateCcr) updateCcrFromAcc(res, res56, false, false, true, res != res56);
                    return;
                }
                case 2: { // ADDL S, D -> (D << 1) + S
                    const int64_t rawDl = static_cast<int64_t>(static_cast<uint64_t>(accD) << 1);
                    const int64_t dl = signExt56(rawDl);
                    setDest(dIdx, doAdd56(dl, accS, false));
                    if (dl != rawDl) sr |= (SR_L | (updateCcr ? SR_V : 0u));
                    return;
                }
                case 3: // CLR D
                    setDest(dIdx, 0);
                    if (updateCcr) updateCcrFromAcc(0, 0, false, false, true, false);
                    return;
                case 4: // SUB S, D
                    setDest(dIdx, doAdd56(accD, accS, true));
                    return;
                case 5: // MAX A,B (0x1D) / MAXM A,B (0x15)
                    if (aluByte == 0x1D) {
                        bool takeA = (a >= b);
                        if (takeA) { bOut = a; writeB = true; }
                        if (updateCcr) {
                            if (takeA) sr |= SR_C; else sr &= ~SR_C;
                        }
                    } else if (aluByte == 0x15) {
                        int64_t aa = (a < 0) ? -a : a;
                        int64_t ab = (b < 0) ? -b : b;
                        bool takeA = (aa >= ab);
                        if (takeA) { bOut = a; writeB = true; }
                        if (updateCcr) {
                            if (takeA) sr |= SR_C; else sr &= ~SR_C;
                        }
                    }
                    return;
                case 6: { // SUBL S, D -> (D << 1) - S
                    const int64_t rawDl = static_cast<int64_t>(static_cast<uint64_t>(accD) << 1);
                    const int64_t dl = signExt56(rawDl);
                    setDest(dIdx, doAdd56(dl, accS, true));
                    if (dl != rawDl) sr |= (SR_L | (updateCcr ? SR_V : 0u));
                    return;
                }
                case 7: { // NOT D (complements D1 bits 47..24!)
                    uint32_t d1 = (~static_cast<uint32_t>((accD >> 24) & kMask24)) & kMask24;
                    int64_t res = signExt56((accD & ~0x0000FFFFFF000000LL) | (int64_t(d1) << 24));
                    setDest(dIdx, res);
                    if (updateCcr) {
                        sr &= ~(SR_N | SR_Z | SR_V);
                        if (d1 == 0) sr |= SR_Z;
                        if (d1 & 0x800000u) sr |= SR_N;
                    }
                    return;
                }
            }
            return;

        case 2: // X pair (x1:x0) & shifts/ABS/ROR
        case 3: { // Y pair (y1:y0) & shifts/NEG/ROL
            uint32_t hi = (jjj == 2) ? x1 : y1;
            uint32_t lo = (jjj == 2) ? x0 : y0;
            int64_t xy56 = (int64_t(signExt24(hi)) << 24) | int64_t(lo & kMask24);
            switch (kkk) {
                case 0: // ADD X/Y, D
                    setDest(dIdx, doAdd56(accD, xy56, false));
                    return;
                case 1: { // ADC X/Y, D
                    const uint64_t cVal = (sr & SR_C) ? 1ULL : 0ULL;
                    setDest(dIdx, doAdd56(accD, xy56, false, cVal));
                    return;
                }
                case 2:
                    if (jjj == 2) { // ASR D
                        bool c = (accD & 1LL) != 0;
                        int64_t res = accD >> 1;
                        setDest(dIdx, res);
                        if (updateCcr) updateCcrFromAcc(res, res, true, c, true, false);
                    } else { // ASL D
                        bool c = ((accD >> 55) & 1LL) != 0;
                        int64_t res = signExt56(accD << 1);
                        bool ovf = (((accD >> 55) & 1LL) != ((accD >> 54) & 1LL));
                        setDest(dIdx, res);
                        if (updateCcr) updateCcrFromAcc(res, res, true, c, true, ovf);
                    }
                    return;
                case 3:
                    if (jjj == 2) { // LSR D (operates on D1!)
                        uint32_t d1 = static_cast<uint32_t>((accD >> 24) & kMask24);
                        bool c = (d1 & 1u) != 0;
                        d1 >>= 1;
                        int64_t res = signExt56((accD & ~0x0000FFFFFF000000LL) | (int64_t(d1) << 24));
                        setDest(dIdx, res);
                        if (updateCcr) {
                            sr &= ~(SR_C | SR_V | SR_Z | SR_N);
                            if (c) sr |= SR_C;
                            if (d1 == 0) sr |= SR_Z;
                        }
                    } else { // LSL D (operates on D1!)
                        uint32_t d1 = static_cast<uint32_t>((accD >> 24) & kMask24);
                        bool c = (d1 & 0x800000u) != 0;
                        d1 = (d1 << 1) & kMask24;
                        int64_t res = signExt56((accD & ~0x0000FFFFFF000000LL) | (int64_t(d1) << 24));
                        setDest(dIdx, res);
                        if (updateCcr) {
                            sr &= ~(SR_C | SR_V | SR_Z | SR_N);
                            if (c) sr |= SR_C;
                            if (d1 == 0) sr |= SR_Z;
                            if (d1 & 0x800000u) sr |= SR_N;
                        }
                    }
                    return;
                case 4: // SUB X/Y, D
                    setDest(dIdx, doAdd56(accD, xy56, true));
                    return;
                case 5: { // SBC X/Y, D
                    const uint64_t cVal = (sr & SR_C) ? 1ULL : 0ULL;
                    setDest(dIdx, doAdd56(accD, xy56, true, cVal));
                    return;
                }
                case 6:
                    if (jjj == 2) { // ABS D
                        int64_t res = (accD < 0) ? signExt56(-accD) : accD;
                        bool ovf = (accD == (-36028797018963968LL)); // -2^55
                        setDest(dIdx, res);
                        if (updateCcr) updateCcrFromAcc(res, res, false, false, true, ovf);
                    } else { // NEG D
                        int64_t res = signExt56(-accD);
                        bool ovf = (accD == (-36028797018963968LL));
                        setDest(dIdx, res);
                        if (updateCcr) updateCcrFromAcc(res, res, false, false, true, ovf);
                    }
                    return;
                case 7:
                    if (jjj == 2) { // ROR D (on D1 through C)
                        uint32_t d1 = static_cast<uint32_t>((accD >> 24) & kMask24);
                        bool newC = (d1 & 1u) != 0;
                        d1 = (d1 >> 1) | ((sr & SR_C) ? 0x800000u : 0u);
                        int64_t res = signExt56((accD & ~0x0000FFFFFF000000LL) | (int64_t(d1) << 24));
                        setDest(dIdx, res);
                        if (updateCcr) {
                            sr &= ~(SR_C | SR_V | SR_Z | SR_N);
                            if (newC) sr |= SR_C;
                            if (d1 == 0) sr |= SR_Z;
                            if (d1 & 0x800000u) sr |= SR_N;
                        }
                    } else { // ROL D (on D1 through C)
                        uint32_t d1 = static_cast<uint32_t>((accD >> 24) & kMask24);
                        bool newC = (d1 & 0x800000u) != 0;
                        d1 = ((d1 << 1) | ((sr & SR_C) ? 1u : 0u)) & kMask24;
                        int64_t res = signExt56((accD & ~0x0000FFFFFF000000LL) | (int64_t(d1) << 24));
                        setDest(dIdx, res);
                        if (updateCcr) {
                            sr &= ~(SR_C | SR_V | SR_Z | SR_N);
                            if (newC) sr |= SR_C;
                            if (d1 == 0) sr |= SR_Z;
                            if (d1 & 0x800000u) sr |= SR_N;
                        }
                    }
                    return;
            }
            return;
        }

        case 4: case 5: case 6: case 7: { // Single register X0/Y0/X1/Y1
            uint32_t s24 = readReg(kJjRegs[jjj & 3u]);
            int64_t s56 = int64_t(signExt24(s24)) << 24;
            uint32_t d1 = static_cast<uint32_t>((accD >> 24) & kMask24);
            switch (kkk) {
                case 0: // ADD S, D
                    setDest(dIdx, doAdd56(accD, s56, false));
                    return;
                case 1: // TFR S, D
                    setDest(dIdx, s56);
                    return;
                case 2: { // OR S, D1
                    uint32_t r24 = (d1 | s24) & kMask24;
                    setDest(dIdx, (accD & ~0x0000FFFFFF000000LL) | (int64_t(r24) << 24));
                    if (updateCcr) {
                        sr &= ~(SR_N | SR_Z | SR_V);
                        if (r24 == 0) sr |= SR_Z;
                        if (r24 & 0x800000u) sr |= SR_N;
                    }
                    return;
                }
                case 3: { // EOR S, D1
                    uint32_t r24 = (d1 ^ s24) & kMask24;
                    setDest(dIdx, (accD & ~0x0000FFFFFF000000LL) | (int64_t(r24) << 24));
                    if (updateCcr) {
                        sr &= ~(SR_N | SR_Z | SR_V);
                        if (r24 == 0) sr |= SR_Z;
                        if (r24 & 0x800000u) sr |= SR_N;
                    }
                    return;
                }
                case 4: // SUB S, D
                    setDest(dIdx, doAdd56(accD, s56, true));
                    return;
                case 5: // CMP S, D
                    doAdd56(accD, s56, true);
                    return;
                case 6: { // AND S, D1
                    uint32_t r24 = (d1 & s24) & kMask24;
                    setDest(dIdx, (accD & ~0x0000FFFFFF000000LL) | (int64_t(r24) << 24));
                    if (updateCcr) {
                        sr &= ~(SR_N | SR_Z | SR_V);
                        if (r24 == 0) sr |= SR_Z;
                        if (r24 & 0x800000u) sr |= SR_N;
                    }
                    return;
                }
                case 7: { // CMPM S, D
                    int64_t ad = (accD < 0) ? -accD : accD;
                    int64_t as = (s56 < 0) ? -s56 : s56;
                    doAdd56(ad, as, true);
                    return;
                }
            }
            return;
        }
    }
}

// -----------------------------------------------------------------------------
// Parallel Move + ALU Execution (Pm0, Pm1, Pm2/3, Pm4/5, Pm8)
// -----------------------------------------------------------------------------
NL3_COLD_ABI void Dsp56362::execParallel(uint32_t op, uint8_t moveType) {
    uint8_t aluByte = static_cast<uint8_t>(op & 0xFFu);

    // Special case: IFcc / IFcc.U inside Pm2 (0x202c..0x203f)
    if (moveType == 2) {
        uint32_t upper = (op >> 8) & 0xFFFFu;
        if ((upper & 0xFFE0u) == 0x2020u) {
            bool updateCcr = (upper & 0x0010u) != 0;
            uint8_t cc = static_cast<uint8_t>(upper & 0x0Fu);
            if (evalCond(cc)) {
                int64_t aOut = a, bOut = b;
                bool wA = false, wB = false;
                execParallelAlu(aluByte, aOut, bOut, wA, wB, updateCcr);
                if (wA) a = aOut;
                if (wB) b = bOut;
            }
            return;
        }
    }

    // 1. Evaluate ALU on OLD register state (do not commit yet!)
    int64_t aOut = a, bOut = b;
    bool wA = false, wB = false;
    execParallelAlu(aluByte, aOut, bOut, wA, wB, true);

    bool moveWroteA = false;
    bool moveWroteB = false;
    auto markDst = [&](uint8_t reg) {
        if (reg == REG_A || reg == REG_A0 || reg == REG_A1 || reg == REG_A2) moveWroteA = true;
        if (reg == REG_B || reg == REG_B0 || reg == REG_B1 || reg == REG_B2) moveWroteB = true;
    };

    // 2. Perform parallel move (reading OLD registers before ALU commit!)
    if (moveType == 0) {
        // Pm0: A/B -> X/Y:ea, X0/Y0 -> A/B
        uint8_t memspace = static_cast<uint8_t>((op >> 15) & 1u);
        uint8_t regAcc   = static_cast<uint8_t>(REG_A + ((op >> 16) & 1u));
        uint8_t eaMode   = static_cast<uint8_t>((op >> 8) & 0x3Fu);
        bool isImm = false, usedExt = false;
        uint32_t extW = 0;
        uint32_t addr = calcEa(eaMode, isImm, extW, usedExt);
        uint32_t accVal = readReg(regAcc);
        uint32_t src2Val = readReg(memspace ? REG_Y0 : REG_X0);
        if (memspace) writeY(addr, accVal); else writeX(addr, accVal);
        writeReg(regAcc, src2Val);
        markDst(regAcc);
    } else if (moveType == 1) {
        // Pm1: X/Y:ea <-> D + R -> R
        uint8_t memspace = static_cast<uint8_t>((op >> 14) & 1u);
        bool isRead      = ((op >> 15) & 1u) != 0;
        uint8_t eaMode   = static_cast<uint8_t>((op >> 8) & 0x3Fu);
        bool isImm = false, usedExt = false;
        uint32_t extW = 0;
        uint32_t addr = calcEa(eaMode, isImm, extW, usedExt);

        if (memspace == 1) {
            static constexpr uint8_t kD2[4] = { REG_Y0, REG_Y1, REG_A, REG_B };
            uint8_t d2 = kD2[(op >> 16) & 3u];
            uint8_t s1 = static_cast<uint8_t>(REG_A  + ((op >> 19) & 1u));
            uint8_t d1 = static_cast<uint8_t>(REG_X0 + ((op >> 18) & 1u));
            uint32_t vS1 = readReg(s1);
            if (isRead) {
                uint32_t vMem = isImm ? addr : readY(addr);
                writeReg(d1, vS1); markDst(d1);
                writeReg(d2, vMem); markDst(d2);
            } else {
                uint32_t vD2 = readReg(d2);
                writeReg(d1, vS1); markDst(d1);
                writeY(addr, vD2);
            }
        } else {
            static constexpr uint8_t kD1[4] = { REG_X0, REG_X1, REG_A, REG_B };
            uint8_t d1 = kD1[(op >> 18) & 3u];
            uint8_t s2 = static_cast<uint8_t>(REG_A  + ((op >> 17) & 1u));
            uint8_t d2 = static_cast<uint8_t>(REG_Y0 + ((op >> 16) & 1u));
            uint32_t vS2 = readReg(s2);
            if (isRead) {
                uint32_t vMem = isImm ? addr : readX(addr);
                writeReg(d1, vMem); markDst(d1);
                writeReg(d2, vS2);  markDst(d2);
            } else {
                uint32_t vD1 = readReg(d1);
                writeX(addr, vD1);
                writeReg(d2, vS2); markDst(d2);
            }
        }
    } else if (moveType == 2 || moveType == 3) {
        uint32_t upper = (op >> 8) & 0xFFFFu;
        if (upper == 0x2000u) {
            // ALU only, no parallel move
        } else if ((upper & 0xFFE0u) == 0x2040u) {
            // Address register update (EA -> Rn)
            uint8_t eaMode = static_cast<uint8_t>((op >> 8) & 0x1Fu);
            bool isImm = false, usedExt = false; uint32_t extW = 0;
            (void)calcEa(eaMode, isImm, extW, usedExt, false);
        } else if ((upper & 0xFC00u) == 0x2000u) {
            // Register to register
            uint8_t src = static_cast<uint8_t>((op >> 13) & 0x1Fu);
            uint8_t dst = static_cast<uint8_t>((op >> 8) & 0x1Fu);
            uint32_t v = readReg(src);
            writeReg(dst, v);
            markDst(dst);
        } else {
            // DSP56300FM MOVE #xx, D: only X0..Y1 and A/B take the 8-bit immediate as a signed
            // fraction in bits 23..16; A0..B2 and R0..N7 receive an unsigned integer in bits 7..0.
            uint8_t dst = static_cast<uint8_t>((op >> 16) & 0x1Fu);
            uint32_t imm8 = (op >> 8) & 0xFFu;
            bool isFracDst = (dst >= REG_X0 && dst <= REG_Y1) || dst == REG_A || dst == REG_B;
            uint32_t val = isFracDst ? (imm8 << 16) : imm8;
            writeReg(dst, val);
            markDst(dst);
        }
    } else if (moveType == 4 || moveType == 5) {
        uint8_t value  = static_cast<uint8_t>(((op >> 16) & 7u) | ((op >> 17) & 0x18u));
        uint8_t eaMode = static_cast<uint8_t>((op >> 8) & 0x3Fu);
        bool isEa   = ((op >> 14) & 1u) != 0;
        bool isRead = ((op >> 15) & 1u) != 0;
        bool isImm = false, usedExt = false;
        uint32_t extW = 0;
        uint32_t addr = isEa ? calcEa(eaMode, isImm, extW, usedExt) : uint32_t(eaMode);

        if ((value >> 2) == 0) {
            // L: memory move (48-bit X:Y pair)
            uint8_t lreg = static_cast<uint8_t>(((op >> 16) & 3u) | ((op >> 17) & 4u));
            if (isRead) {
                uint32_t vx = readX(addr);
                uint32_t vy = readY(addr);
                switch (lreg) {
                    case 0: a = signExt56((a & 0xFF000000000000LL) | (int64_t(vx) << 24) | int64_t(vy)); moveWroteA = true; break; // A10 (preserves A2)
                    case 1: b = signExt56((b & 0xFF000000000000LL) | (int64_t(vx) << 24) | int64_t(vy)); moveWroteB = true; break; // B10 (preserves B2)
                    case 2: x1 = vx; x0 = vy; break; // X
                    case 3: y1 = vx; y0 = vy; break; // Y
                    case 4: a = signExt56((int64_t(signExt24(vx)) << 24) | int64_t(vy)); moveWroteA = true; break; // A
                    case 5: b = signExt56((int64_t(signExt24(vx)) << 24) | int64_t(vy)); moveWroteB = true; break; // B
                    case 6: writeReg(REG_A, vx); writeReg(REG_B, vy); moveWroteA = moveWroteB = true; break; // AB
                    case 7: writeReg(REG_B, vx); writeReg(REG_A, vy); moveWroteA = moveWroteB = true; break; // BA
                }
            } else {
                uint32_t vx = 0, vy = 0;
                switch (lreg) {
                    case 0: vx = readReg(REG_A1); vy = readReg(REG_A0); break;
                    case 1: vx = readReg(REG_B1); vy = readReg(REG_B0); break;
                    case 2: vx = x1; vy = x0; break;
                    case 3: vx = y1; vy = y0; break;
                    case 4: fastReadAcc48Limited(a, vx, vy); break;
                    case 5: fastReadAcc48Limited(b, vx, vy); break;
                    case 6: vx = readReg(REG_A); vy = readReg(REG_B); break;
                    case 7: vx = readReg(REG_B); vy = readReg(REG_A); break;
                }
                writeX(addr, vx);
                writeY(addr, vy);
            }
        } else {
            // Single X: or Y: memory move
            bool isY = ((op >> 19) & 1u) != 0;
            if (isRead) {
                uint32_t v = isImm ? addr : (isY ? readY(addr) : readX(addr));
                writeReg(value, v);
                markDst(value);
            } else {
                uint32_t v = readReg(value);
                if (isY) writeY(addr, v); else writeX(addr, v);
            }
        }
    } else if (moveType == 8) {
        // Pm8: Dual X:ea, Y:ea parallel move
        static constexpr uint8_t kXRegs[4] = { REG_X0, REG_X1, REG_A, REG_B };
        static constexpr uint8_t kYRegs[4] = { REG_Y0, REG_Y1, REG_A, REG_B };
        uint8_t r1 = kXRegs[(op >> 18) & 3u];
        uint8_t r2 = kYRegs[(op >> 16) & 3u];

        uint8_t ea1 = static_cast<uint8_t>((op >> 8) & 0x1Fu);
        if ((ea1 >> 3) == 0) ea1 |= (1u << 5);
        uint8_t ea2 = static_cast<uint8_t>(((op >> 13) & 3u) | (((op >> 20) & 3u) << 3));
        if ((ea1 & 4u) == 0) ea2 |= 4u;
        if ((ea2 >> 3) == 0) ea2 |= (1u << 5);

        bool isImm1 = false, used1 = false, isImm2 = false, used2 = false;
        uint32_t ext1 = 0, ext2 = 0;
        uint32_t addr1 = calcEa(ea1, isImm1, ext1, used1, false);
        uint32_t addr2 = calcEa(ea2, isImm2, ext2, used2, false);

        bool readXFlag = ((op >> 15) & 1u) != 0;
        bool readYFlag = ((op >> 22) & 1u) != 0;

        // Read both sources before writing either destination
        uint32_t v1 = readXFlag ? readX(addr1) : readReg(r1);
        uint32_t v2 = readYFlag ? readY(addr2) : readReg(r2);

        if (readXFlag) { writeReg(r1, v1); markDst(r1); } else { writeX(addr1, v1); }
        if (readYFlag) { writeReg(r2, v2); markDst(r2); } else { writeY(addr2, v2); }
    }

    // 3. Commit ALU output unless overridden by the parallel move
    if (wA && !moveWroteA) a = aOut;
    if (wB && !moveWroteB) b = bOut;
}

// -----------------------------------------------------------------------------
// Non-Parallel Instructions (0x0xxxxx)
// -----------------------------------------------------------------------------
NL3_COLD_ABI void Dsp56362::execNonParallel(uint32_t op) {
    if (op == 0x000000u) return; // NOP
    if (op == 0x00000Cu) { // RTS
        uint32_t retPc, dummy;
        popStack(retPc, dummy);
        pc = retPc;
        return;
    }
    if (op == 0x000004u) { // RTI
        uint32_t retPc, retSr;
        popStack(retPc, retSr);
        pc = retPc;
        sr = retSr & 0xFBEFFFu;
        return;
    }
    if (op == 0x00008Cu) { // ENDDO
        uint32_t dummyH, savedSr;
        popStack(dummyH, savedSr);
        popStack(la, lc);
        sr = (sr & ~(SR_LF | SR_FV)) | (savedSr & (SR_LF | SR_FV));
        return;
    }
    if (op == 0x000008u || op == 0x000009u) { // INC A/B
        int dIdx = op & 1;
        int64_t v = signExt56(readAcc56(dIdx) + 1LL);
        writeAcc56(dIdx, v);
        updateCcrFromAcc(v, v, true, false, true, false);
        return;
    }
    if (op == 0x00000Au || op == 0x00000Bu) { // DEC A/B
        int dIdx = op & 1;
        int64_t v = signExt56(readAcc56(dIdx) - 1LL);
        writeAcc56(dIdx, v);
        updateCcrFromAcc(v, v, true, false, true, false);
        return;
    }
    if (op == 0x000203u) { // DO FOREVER, expr
        uint32_t endAddr = readP(pc);
        pc = (pc + 1) & kMask24;
        pushStack(la, lc);
        pushStack(pc, sr);
        la = endAddr & kMask24;
        sr |= (SR_LF | SR_FV);
        runningMainLoop = true;
        return;
    }
    if (op == 0x000202u) { // DOR FOREVER, label
        int32_t rel = signExt24(readP(pc));
        uint32_t base = pc - 1;
        pc = (pc + 1) & kMask24;
        pushStack(la, lc);
        pushStack(pc, sr);
        la = static_cast<uint32_t>(base + rel) & kMask24;
        sr |= (SR_LF | SR_FV);
        return;
    }
    if ((op & 0xFFFFF0u) == 0x000210u) { // BRKcc
        if (evalCond(static_cast<uint8_t>(op & 0xFu))) {
            pc = (la + 1) & kMask24;
            uint32_t dummyH, savedSr;
            popStack(dummyH, savedSr);
            popStack(la, lc);
            sr = (sr & ~(SR_LF | SR_FV)) | (savedSr & (SR_LF | SR_FV));
        }
        return;
    }
    if ((op & 0xFF00FCu) == 0x0000B8u) { // ANDI #xx, MR/CCR/COM/EOM
        uint32_t imm = (op >> 8) & 0xFFu;
        uint8_t ee = static_cast<uint8_t>(op & 3u);
        if (ee == 0) sr = (sr & ~0xFF00u) | ((sr & (imm << 8)) & 0xFF00u);
        else if (ee == 1) sr = (sr & ~0x00FFu) | (sr & imm);
        else if (ee == 2) omr = (omr & ~0x00FFu) | (omr & imm);
        else if (ee == 3) omr = (omr & ~0xFF00u) | ((omr & (imm << 8)) & 0xFF00u);
        return;
    }
    if ((op & 0xFF00FCu) == 0x0000F8u) { // ORI #xx, MR/CCR/COM/EOM
        uint32_t imm = (op >> 8) & 0xFFu;
        uint8_t ee = static_cast<uint8_t>(op & 3u);
        if (ee == 0) sr |= (imm << 8);
        else if (ee == 1) sr |= imm;
        else if (ee == 2) omr |= imm;
        else if (ee == 3) omr |= (imm << 8);
        sr &= 0xFBEFFFu;
        omr &= 0xFFFFDFu;
        return;
    }

    uint8_t pfx = static_cast<uint8_t>((op >> 16) & 0xFu);

    // Helper for 56-bit add/sub/cmp immediate
    auto doImmAlu = [&](uint8_t opCode3, int dIdx, uint32_t val24) {
        int64_t accD = readAcc56(dIdx);
        int64_t s56  = int64_t(signExt24(val24)) << 24;
        uint32_t d1  = static_cast<uint32_t>((accD >> 24) & kMask24);
        switch (opCode3) {
            case 0: { // ADD
                int64_t res = signExt56(accD + s56);
                bool ovf = (((~(accD ^ s56)) & (accD ^ res)) < 0);
                uint64_t uD = static_cast<uint64_t>(accD) & 0x00FFFFFFFFFFFFFFULL;
                uint64_t uS = static_cast<uint64_t>(s56)  & 0x00FFFFFFFFFFFFFFULL;
                writeAcc56(dIdx, res);
                updateCcrFromAcc(res, res, true, ((uD + uS) >> 56) != 0, true, ovf);
                return;
            }
            case 4: // SUB
            case 5: { // CMP
                int64_t res = signExt56(accD - s56);
                bool ovf = (((accD ^ s56) & (accD ^ res)) < 0);
                uint64_t uD = static_cast<uint64_t>(accD) & 0x00FFFFFFFFFFFFFFULL;
                uint64_t uS = static_cast<uint64_t>(s56)  & 0x00FFFFFFFFFFFFFFULL;
                if (opCode3 == 4) writeAcc56(dIdx, res);
                updateCcrFromAcc(res, res, true, uD < uS, true, ovf);
                return;
            }
            case 2: // OR
            case 3: // EOR
            case 6: { // AND
                uint32_t r24 = (opCode3 == 2) ? (d1 | val24) : ((opCode3 == 3) ? (d1 ^ val24) : (d1 & val24));
                r24 &= kMask24;
                writeAcc56(dIdx, (accD & ~0x0000FFFFFF000000LL) | (int64_t(r24) << 24));
                sr &= ~(SR_N | SR_Z | SR_V);
                if (r24 == 0) sr |= SR_Z;
                if (r24 & 0x800000u) sr |= SR_N;
                return;
            }
        }
    };

    switch (pfx) {
        case 0x1: {
            // 014080..017FFF: ADD/SUB/CMP/AND/OR/EOR #xx (6-bit) or #xxxx (24-bit), D
            if ((op & 0xFFC0F0u) == 0x014080u) {
                uint32_t imm6 = (op >> 8) & 0x3Fu;
                int dIdx = (op >> 3) & 1;
                doImmAlu(static_cast<uint8_t>(op & 7u), dIdx, imm6);
                return;
            }
            if ((op & 0xFFFFF0u) == 0x0140C0u) {
                uint32_t imm24 = readP(pc);
                pc = (pc + 1) & kMask24;
                int dIdx = (op >> 3) & 1;
                doImmAlu(static_cast<uint8_t>(op & 7u), dIdx, imm24);
                return;
            }
            // MPYI/MPYRI/MACI/MACRI #xxxx, S, D: 0000 0001 0100 0001 11qq dkxx
            if ((op & 0xFFFFC0u) == 0x0141C0u) {
                uint32_t imm24 = readP(pc);
                pc = (pc + 1) & kMask24;
                uint8_t qq   = static_cast<uint8_t>((op >> 4) & 3u);
                int dIdx     = (op >> 3) & 1;
                bool negate  = ((op >> 2) & 1u) != 0;
                uint8_t kind = static_cast<uint8_t>(op & 3u);
                int64_t s1 = signExt24(imm24);
                int64_t s2 = signExt24(readReg(kJjRegs[qq]));
                int64_t prod = (s1 * s2) << 1;
                if (negate) prod = -prod;
                int64_t res = (kind >= 2) ? (readAcc56(dIdx) + prod) : prod;
                if (kind == 1 || kind == 3) res = roundAcc56(res, sr);
                int64_t res56 = signExt56(res);
                writeAcc56(dIdx, res56);
                updateCcrFromAcc(res, res56, false, false, true, res != res56);
                return;
            }
            // MulShift: MPY/MPYR/MAC/MACR S, #n, D: 0000 0001 000s ssss 11QQ dkxx
            if ((op & 0xFFE0C0u) == 0x0100C0u) {
                uint8_t shift = static_cast<uint8_t>((op >> 8) & 0x1Fu);
                uint8_t qq    = static_cast<uint8_t>((op >> 4) & 3u);
                int dIdx      = (op >> 3) & 1;
                bool negate   = ((op >> 2) & 1u) != 0;
                uint8_t kind  = static_cast<uint8_t>(op & 3u);
                int64_t sVal  = signExt24(readReg(kMulShiftRegs[qq]));
                int64_t prod  = (shift <= 24) ? (sVal << (24 - shift)) : (sVal >> (shift - 24));
                if (negate) prod = -prod;
                int64_t res = (kind >= 2) ? (readAcc56(dIdx) + prod) : prod;
                if (kind == 1 || kind == 3) res = roundAcc56(res, sr);
                int64_t res56 = signExt56(res);
                writeAcc56(dIdx, res56);
                updateCcrFromAcc(res, res56, false, false, true, res != res56);
                return;
            }
            // DMAC(ss,su,uu): 0000 0001 0010 010s 1sdk QQQQ
            if ((op & 0xFFFE80u) == 0x012480u) {
                uint8_t ss = static_cast<uint8_t>((((op >> 8) & 1u) << 1) | ((op >> 6) & 1u));
                int dIdx   = (op >> 5) & 1;
                bool neg   = ((op >> 4) & 1u) != 0;
                uint8_t qq = static_cast<uint8_t>(op & 0xFu);
                uint32_t r1 = readReg(kQqqqMpy[qq][0]);
                uint32_t r2 = readReg(kQqqqMpy[qq][1]);
                int64_t v1 = (ss == 3) ? int64_t(r1) : int64_t(signExt24(r1));
                int64_t v2 = (ss == 0) ? int64_t(signExt24(r2)) : int64_t(r2);
                int64_t prod = (v1 * v2) << 1;
                if (neg) prod = -prod;
                int64_t shiftedAcc = readAcc56(dIdx) >> 24;
                int64_t res = shiftedAcc + prod;
                int64_t res56 = signExt56(res);
                writeAcc56(dIdx, res56);
                updateCcrFromAcc(res, res56, false, false, true, res != res56);
                return;
            }
            // MAC(su,uu): 0000 0001 0010 0110 1sdk QQQQ  /  MPY(su,uu): 0000 0001 0010 0111 1sdk QQQQ
            if ((op & 0xFFFE80u) == 0x012680u) {
                bool isMpy = ((op >> 8) & 1u) != 0;
                bool isUu  = ((op >> 6) & 1u) != 0;
                int dIdx   = (op >> 5) & 1;
                bool neg   = ((op >> 4) & 1u) != 0;
                uint8_t qq = static_cast<uint8_t>(op & 0xFu);
                uint32_t r1 = readReg(kQqqqMpy[qq][0]);
                uint32_t r2 = readReg(kQqqqMpy[qq][1]);
                int64_t v1 = isUu ? int64_t(r1) : int64_t(signExt24(r1));
                int64_t v2 = int64_t(r2);
                int64_t prod = (v1 * v2) << 1;
                if (neg) prod = -prod;
                int64_t res = isMpy ? prod : (readAcc56(dIdx) + prod);
                int64_t res56 = signExt56(res);
                writeAcc56(dIdx, res56);
                updateCcrFromAcc(res, res56, false, false, true, res != res56);
                return;
            }
            // DIV S, D: 0000 0001 1000 0000 01JJ d000
            if ((op & 0xFFFFC7u) == 0x018040u) {
                uint8_t jj = static_cast<uint8_t>((op >> 4) & 3u);
                int dIdx   = (op >> 3) & 1;
                uint32_t s24 = readReg(kJjRegs[jj]);
                int64_t accD = readAcc56(dIdx);
                bool prevSame = (((accD >> 55) & 1LL) == ((s24 >> 23) & 1u));
                int64_t shifted = signExt56((accD << 1) | ((sr & SR_C) ? 1LL : 0LL));
                int64_t s56 = int64_t(signExt24(s24)) << 24;
                int64_t res = prevSame ? signExt56(shifted - s56) : signExt56(shifted + s56);
                writeAcc56(dIdx, res);
                if (res >= 0) sr |= SR_C; else sr &= ~SR_C;
                return;
            }
            // BCLR / BSET qq: 0000 0001 00qq qqqq 0S b bbbbb
            if ((op & 0xFFC080u) == 0x010000u) {
                uint32_t qq  = 0xFFFF80u + ((op >> 8) & 0x3Fu);
                bool isY     = ((op >> 6) & 1u) != 0;
                bool isSet   = ((op >> 5) & 1u) != 0;
                uint32_t bit = op & 0x1Fu;
                uint32_t v   = isY ? readY(qq) : readX(qq);
                if (v & (1u << bit)) sr |= SR_C; else sr &= ~SR_C;
                v = isSet ? (v | (1u << bit)) : (v & ~(1u << bit));
                if (isY) writeY(qq, v); else writeX(qq, v);
                return;
            }
            // BCHG / BTST qq: 0000 0001 01qq qqqq 0S b bbbbb
            if ((op & 0xFFC080u) == 0x014000u) {
                uint32_t qq  = 0xFFFF80u + ((op >> 8) & 0x3Fu);
                bool isY     = ((op >> 6) & 1u) != 0;
                bool isTst   = ((op >> 5) & 1u) != 0;
                uint32_t bit = op & 0x1Fu;
                uint32_t v   = isY ? readY(qq) : readX(qq);
                if (v & (1u << bit)) sr |= SR_C; else sr &= ~SR_C;
                if (!isTst) {
                    v ^= (1u << bit);
                    if (isY) writeY(qq, v); else writeX(qq, v);
                }
                return;
            }
            // JCLR / JSET / JSCLR / JSSET qq: 0000 0001 1Jqq qqqq 1S b bbbbb
            if ((op & 0xFF8080u) == 0x018080u) {
                uint32_t target = readP(pc);
                pc = (pc + 1) & kMask24;
                bool isSub   = ((op >> 14) & 1u) != 0;
                uint32_t qq  = 0xFFFF80u + ((op >> 8) & 0x3Fu);
                bool isY     = ((op >> 6) & 1u) != 0;
                bool isSet   = ((op >> 5) & 1u) != 0;
                uint32_t bit = op & 0x1Fu;
                uint32_t v   = isY ? readY(qq) : readX(qq);
                bool set     = (v & (1u << bit)) != 0;
                if (set == isSet) {
                    if (isSub) pushStack(pc, sr);
                    pc = target & kMask24;
                }
                return;
            }
            break;
        }

        case 0x2:
        case 0x3: {
            // MOVE [X/Y]:(Rn+xxx) <-> R: 0000 001a aaaa aRRR 1asW DDDD
            if ((op & 0xFE0080u) == 0x020080u) {
                uint8_t aHi = static_cast<uint8_t>((op >> 11) & 0x3Fu);
                uint8_t aLo = static_cast<uint8_t>((op >> 6) & 1u);
                int32_t off7 = static_cast<int32_t>((aHi << 1) | aLo);
                if (off7 & 0x40) off7 -= 128; // 7-bit signed offset!
                uint8_t rn   = static_cast<uint8_t>((op >> 8) & 7u);
                bool isY     = ((op >> 5) & 1u) != 0;
                bool isRead  = ((op >> 4) & 1u) != 0;
                uint8_t dReg = static_cast<uint8_t>(op & 0xFu);
                // Note: 4-bit DDDD maps to registers $04..$0F or $10..$1F! Wait: check Motorola DSP56300FM!
                // Wait: in 0000 001a aaaa aRRR 1asW DDDD, DDDD is 4-bit:
                //   0000..0011 -> R0..R3? NO! Look at DSP56300FM Table 13-128:
                //   In `MOVE X:(Rn+xxx), D`: bits 3..0 = DDDD:
                //     0100=X0, 0101=X1, 0110=Y0, 0111=Y1, 1000=A0, 1001=B0, 1010=A2, 1011=B2,
                //     1100=A1, 1101=B1, 1110=A,  1111=B,  0000..0011 = R0..R3? Wait check!
                //   Wait: in `decode.rs` line 611: `numreg: tmpl_reg(T, b'D', opc)` -> 4 bits `0..15`,
                //   and `has_invalid_register` rejects `0..3`! So `dReg` is literally `REG_X0(4)..REG_B(15)`!
                uint32_t saved = r[rn];
                updateAddrReg(rn, off7);
                uint32_t addr = r[rn];
                r[rn] = saved;
                if (isRead) {
                    writeReg(dReg, isY ? readY(addr) : readX(addr));
                } else {
                    uint32_t v = readReg(dReg);
                    if (isY) writeY(addr, v); else writeX(addr, v);
                }
                return;
            }
            // Tcc:
            //   0000 0010 CCCC 0000 0JJJ d000  (S1, D1)
            //   0000 0011 CCCC 0ttt 0JJJ dTTT  (S1, D1 S2, D2)
            //   0000 0010 CCCC 1ttt 0000 0TTT  (S2, D2)
            uint8_t cc = static_cast<uint8_t>((op >> 12) & 0xFu);
            if (evalCond(cc)) {
                bool bit16 = ((op >> 16) & 1u) != 0;
                bool bit11 = ((op >> 11) & 1u) != 0;
                if (!bit11) {
                    uint8_t idx = static_cast<uint8_t>((op >> 3) & 0xFu);
                    uint8_t s1 = kTccPairs[idx][0];
                    uint8_t d1 = kTccPairs[idx][1];
                    if (s1 && d1) {
                        if (s1 == REG_A && d1 == REG_B) b = a;
                        else if (s1 == REG_B && d1 == REG_A) a = b;
                        else writeReg(d1, readReg(s1));
                    }
                }
                if (bit16 || bit11) {
                    uint8_t sR = static_cast<uint8_t>((op >> 8) & 7u);
                    uint8_t dR = static_cast<uint8_t>(op & 7u);
                    r[dR] = r[sR];
                }
            }
            return;
        }

        case 0x4: {
            // LUA (Rn+aa), D: 0000 0100 00aa aRRR aaaa dddd
            if ((op & 0xFFC000u) == 0x040000u) {
                uint8_t aHi = static_cast<uint8_t>((op >> 11) & 7u);
                uint8_t aLo = static_cast<uint8_t>((op >> 4) & 0xFu);
                int32_t off7 = static_cast<int32_t>((aHi << 4) | aLo);
                if (off7 & 0x40) off7 -= 128;
                uint8_t rn = static_cast<uint8_t>((op >> 8) & 7u);
                uint8_t dReg = static_cast<uint8_t>(op & 7u);
                bool dstIsN  = ((op >> 3) & 1u) != 0;
                uint32_t saved = r[rn];
                updateAddrReg(rn, off7);
                uint32_t res = r[rn];
                r[rn] = saved;
                if (dstIsN) n[dReg] = res; else r[dReg] = res;
                return;
            }
            // LUA ea, D: 0000 0100 010M MRRR 000d dddd
            if ((op & 0xFFE0E0u) == 0x044000u) {
                uint8_t eaMode = static_cast<uint8_t>((op >> 8) & 0x1Fu);
                uint8_t rn = eaMode & 7u;
                uint8_t mm = (eaMode >> 3) & 3u;
                uint8_t dst = static_cast<uint8_t>(op & 0x1Fu);
                uint32_t saved = r[rn];
                int32_t delta = (mm == 0) ? -signExt24(n[rn])
                              : (mm == 1) ?  signExt24(n[rn])
                              : (mm == 2) ? -1 : +1;
                updateAddrReg(rn, delta);
                uint32_t res = r[rn];
                r[rn] = saved;
                writeReg(dst, res);
                return;
            }
            // LRA xxxx, D (0x044040) / LRA Rn, D (0x04C040)
            if ((op & 0xFFFFE0u) == 0x044040u) {
                uint32_t base = pc - 1;
                int32_t rel = signExt24(readP(pc));
                pc = (pc + 1) & kMask24;
                writeReg(static_cast<uint8_t>(op & 0x1Fu), static_cast<uint32_t>(static_cast<int32_t>(base) + rel) & kMask24);
                return;
            }
            if ((op & 0xFFF8E0u) == 0x04C040u) {
                uint32_t base = pc - 1;
                uint8_t rn = static_cast<uint8_t>((op >> 8) & 7u);
                int32_t rel = signExt24(r[rn]);
                writeReg(static_cast<uint8_t>(op & 0x1Fu), static_cast<uint32_t>(static_cast<int32_t>(base) + rel) & kMask24);
                return;
            }
            // BRCLR / BRSET / BSCLR / BSSET qq: 0000 0100 10qq qqqq JS b bbbbb
            if ((op & 0xFFC000u) == 0x048000u) {
                uint32_t base = pc - 1;
                int32_t rel = signExt24(readP(pc));
                pc = (pc + 1) & kMask24;
                bool isSub   = ((op >> 7) & 1u) != 0;
                uint32_t qq  = 0xFFFF80u + ((op >> 8) & 0x3Fu);
                bool isY     = ((op >> 6) & 1u) != 0;
                bool isSet   = ((op >> 5) & 1u) != 0;
                uint32_t bit = op & 0x1Fu;
                uint32_t v   = isY ? readY(qq) : readX(qq);
                bool set     = (v & (1u << bit)) != 0;
                if (set == isSet) {
                    if (!isSub && rel == 0 && qq == 0xFFFFB3u && bit == 13 && !isSet) {
                        waitingForFrame = true;
                    }
                    if (isSub) pushStack(pc, sr);
                    pc = static_cast<uint32_t>(base + rel) & kMask24;
                }
                return;
            }
            // MOVEC R1, R2: 0000 0100 W1ee eeee 101d dddd
            if ((op & 0xFF40E0u) == 0x0440A0u) {
                bool w = ((op >> 15) & 1u) != 0;
                uint8_t e = static_cast<uint8_t>((op >> 8) & 0x3Fu);
                uint8_t d = static_cast<uint8_t>(op & 0x3Fu);
                if (w) writeReg(d, readReg(e));
                else   writeReg(e, readReg(d));
                return;
            }
            // MOVEP X:qq <-> R: 0000 0100 W1dd dddd 1q0q qqqq
            if ((op & 0xFF40A0u) == 0x044080u) {
                bool w = ((op >> 15) & 1u) != 0; // 1 = R -> X:qq, 0 = X:qq -> R
                uint8_t regIdx = static_cast<uint8_t>((op >> 8) & 0x3Fu);
                uint32_t qq = 0xFFFF80u + (((op >> 1) & 0x20u) | (op & 0x1Fu));
                if (w) writeX(qq, readReg(regIdx));
                else   writeReg(regIdx, readX(qq));
                return;
            }
            // MOVEP Y:qq <-> R: 0000 0100 W1dd dddd 0q1q qqqq
            if ((op & 0xFF40A0u) == 0x044020u) {
                bool w = ((op >> 15) & 1u) != 0;
                uint8_t regIdx = static_cast<uint8_t>((op >> 8) & 0x3Fu);
                uint32_t qq = 0xFFFF80u + (((op >> 1) & 0x20u) | (op & 0x1Fu));
                if (w) writeY(qq, readReg(regIdx));
                else   writeReg(regIdx, readY(qq));
                return;
            }
            break;
        }

        case 0x5: {
            // MOVEC #xx, D1: 0000 0101 iiii iiii 101d dddd
            if ((op & 0xFF00E0u) == 0x0500A0u) {
                uint32_t imm = (op >> 8) & 0xFFu;
                uint8_t dst  = static_cast<uint8_t>(op & 0x3Fu);
                writeReg(dst, imm);
                return;
            }
            // Bcc xxx (short 9-bit signed): 0000 0101 CCCC 01aa aa0a aaaa
            if ((op & 0xFF0C20u) == 0x050400u) {
                uint8_t cc = static_cast<uint8_t>((op >> 12) & 0xFu);
                uint32_t a9 = (((op >> 6) & 0xFu) << 5) | (op & 0x1Fu);
                int32_t rel = (a9 & 0x100u) ? static_cast<int32_t>(a9 | 0xFFFFFE00u) : static_cast<int32_t>(a9);
                if (evalCond(cc)) pc = static_cast<uint32_t>((pc - 1) + rel) & kMask24;
                return;
            }
            // BScc xxx (short 9-bit signed): 0000 0101 CCCC 00aa aa0a aaaa
            if ((op & 0xFF0C20u) == 0x050000u) {
                uint8_t cc = static_cast<uint8_t>((op >> 12) & 0xFu);
                uint32_t a9 = (((op >> 6) & 0xFu) << 5) | (op & 0x1Fu);
                int32_t rel = (a9 & 0x100u) ? static_cast<int32_t>(a9 | 0xFFFFFE00u) : static_cast<int32_t>(a9);
                if (evalCond(cc)) {
                    pushStack(pc, sr);
                    pc = static_cast<uint32_t>((pc - 1) + rel) & kMask24;
                }
                return;
            }
            // BRA xxx (short 9-bit signed): 0000 0101 0000 11aa aa0a aaaa
            if ((op & 0xFFFC20u) == 0x050C00u) {
                uint32_t a9 = (((op >> 6) & 0xFu) << 5) | (op & 0x1Fu);
                int32_t rel = (a9 & 0x100u) ? static_cast<int32_t>(a9 | 0xFFFFFE00u) : static_cast<int32_t>(a9);
                pc = static_cast<uint32_t>((pc - 1) + rel) & kMask24;
                return;
            }
            // BSR xxx (short 9-bit signed): 0000 0101 0000 10aa aa0a aaaa
            if ((op & 0xFFFC20u) == 0x050800u) {
                uint32_t a9 = (((op >> 6) & 0xFu) << 5) | (op & 0x1Fu);
                int32_t rel = (a9 & 0x100u) ? static_cast<int32_t>(a9 | 0xFFFFFE00u) : static_cast<int32_t>(a9);
                pushStack(pc, sr);
                pc = static_cast<uint32_t>((pc - 1) + rel) & kMask24;
                return;
            }
            // MOVEC [X/Y]:ea <-> R: 0000 0101 W1MM MRRR 0s1d dddd
            if ((op & 0xFF40A0u) == 0x054020u) {
                bool isRead  = ((op >> 15) & 1u) != 0;
                uint8_t ea   = static_cast<uint8_t>((op >> 8) & 0x3Fu);
                bool isY     = ((op >> 6) & 1u) != 0;
                uint8_t reg  = static_cast<uint8_t>(op & 0x3Fu);
                bool isImm = false, usedExt = false; uint32_t extW = 0;
                uint32_t addr = calcEa(ea, isImm, extW, usedExt);
                if (isRead) writeReg(reg, isImm ? addr : (isY ? readY(addr) : readX(addr)));
                else { uint32_t v = readReg(reg); if (isY) writeY(addr, v); else writeX(addr, v); }
                return;
            }
            // MOVEC [X/Y]:aa <-> R: 0000 0101 W0aa aaaa 0s1d dddd
            if ((op & 0xFF40A0u) == 0x050020u) {
                bool isRead  = ((op >> 15) & 1u) != 0;
                uint32_t aa  = (op >> 8) & 0x3Fu;
                bool isY     = ((op >> 6) & 1u) != 0;
                uint8_t reg  = static_cast<uint8_t>(op & 0x3Fu);
                if (isRead) writeReg(reg, isY ? readY(aa) : readX(aa));
                else { uint32_t v = readReg(reg); if (isY) writeY(aa, v); else writeX(aa, v); }
                return;
            }
            break;
        }

        case 0x6: {
            auto startDo = [&](uint32_t cnt, uint32_t endAddr) {
                if (cnt == 0) {
                    pc = (endAddr + 1) & kMask24;
                    return;
                }
                pushStack(la, lc);
                pushStack(pc, sr);
                la = endAddr & kMask24;
                lc = cnt;
                sr = (sr & ~SR_FV) | SR_LF;
            };
            // DO #xxx, expr (0x06xx8x) & DOR #xxx, expr (0x06xx9x)
            if ((op & 0xFF00E0u) == 0x060080u) {
                const bool isRel = ((op >> 4) & 1u) != 0;
                const uint32_t base = pc - 1;
                uint32_t cnt = (((op & 0xFu) << 8) | ((op >> 8) & 0xFFu));
                uint32_t word = readP(pc);
                pc = (pc + 1) & kMask24;
                uint32_t endAddr = isRel ? (static_cast<uint32_t>(static_cast<int32_t>(base) + signExt24(word)) & kMask24)
                                         : (word & kMask24);
                startDo(cnt, endAddr);
                return;
            }
            // DO S, expr (0x06C000) & DOR S, expr (0x06C010)
            if ((op & 0xFFC0EFu) == 0x06C000u) {
                const bool isRel = ((op >> 4) & 1u) != 0;
                const uint32_t base = pc - 1;
                uint32_t cnt = readReg(static_cast<uint8_t>((op >> 8) & 0x3Fu)) & 0xFFFFu;
                uint32_t word = readP(pc);
                pc = (pc + 1) & kMask24;
                uint32_t endAddr = isRel ? (static_cast<uint32_t>(static_cast<int32_t>(base) + signExt24(word)) & kMask24)
                                         : (word & kMask24);
                startDo(cnt, endAddr);
                return;
            }
            // DO/DOR [X/Y]:ea/aa, expr (0x060000 / 0x064000 / 0x060010 / 0x064010)
            if ((op & 0xFF80AFu) == 0x060000u) {
                const bool isRel = ((op >> 4) & 1u) != 0;
                const bool isEa = ((op >> 14) & 1u) != 0;
                const bool isY = ((op >> 6) & 1u) != 0;
                const uint32_t base = pc - 1;
                uint32_t addr = (op >> 8) & 0x3Fu;
                if (isEa) {
                    bool isImm = false, usedExt = false; uint32_t extW = 0;
                    addr = calcEa(static_cast<uint8_t>(addr), isImm, extW, usedExt);
                }
                uint32_t cnt = (isY ? readY(addr) : readX(addr)) & 0xFFFFu;
                uint32_t word = readP(pc);
                pc = (pc + 1) & kMask24;
                uint32_t endAddr = isRel ? (static_cast<uint32_t>(static_cast<int32_t>(base) + signExt24(word)) & kMask24)
                                         : (word & kMask24);
                startDo(cnt, endAddr);
                return;
            }
            // REP #xxx: 0000 0110 iiii iiii 1010 hhhh
            if ((op & 0xFF00F0u) == 0x0600A0u) {
                uint32_t cnt = (((op & 0xFu) << 8) | ((op >> 8) & 0xFFu));
                if (cnt == 0) {
                    // REP #0 skips the following instruction
                    pc = (pc + 1) & kMask24;
                    return;
                }
                savedLc = lc;
                lc = cnt;
                inRep = true;
                return;
            }
            // REP S: 0000 0110 11dd dddd 0010 0000
            if ((op & 0xFFC0FFu) == 0x06C020u) {
                uint32_t cnt = readReg(static_cast<uint8_t>((op >> 8) & 0x3Fu)) & 0xFFFFu;
                if (cnt == 0) {
                    pc = (pc + 1) & kMask24;
                    return;
                }
                savedLc = lc;
                lc = cnt;
                inRep = true;
                return;
            }
            break;
        }

        case 0x7: {
            // MOVEP [X/Y]:ea <-> X:qq: 0000 0111 W1MM MRRR 0Sqq qqqq
            if ((op & 0xFF4080u) == 0x074000u) {
                bool w = ((op >> 15) & 1u) != 0; // 1 = ea -> X:qq, 0 = X:qq -> ea
                uint8_t ea = static_cast<uint8_t>((op >> 8) & 0x3Fu);
                bool eaIsY = ((op >> 6) & 1u) != 0;
                uint32_t qq = 0xFFFF80u + (op & 0x3Fu);
                bool isImm = false, usedExt = false; uint32_t extW = 0;
                uint32_t addr = calcEa(ea, isImm, extW, usedExt);
                if (w) {
                    uint32_t v = isImm ? addr : (eaIsY ? readY(addr) : readX(addr));
                    writeX(qq, v);
                } else {
                    uint32_t v = readX(qq);
                    if (eaIsY) writeY(addr, v); else writeX(addr, v);
                }
                return;
            }
            // MOVEM P:ea <-> R: 0000 0111 W1MM MRRR 10dd dddd
            if ((op & 0xFF40C0u) == 0x074080u) {
                bool isRead = ((op >> 15) & 1u) != 0;
                uint8_t ea = static_cast<uint8_t>((op >> 8) & 0x3Fu);
                uint8_t reg = static_cast<uint8_t>(op & 0x3Fu);
                bool isImm = false, usedExt = false; uint32_t extW = 0;
                uint32_t addr = calcEa(ea, isImm, extW, usedExt);
                if (isRead) writeReg(reg, readP(addr));
                else        writeP(addr, readReg(reg));
                return;
            }
            // MOVEM P:aa <-> R: 0000 0111 W0aa aaaa 10dd dddd
            if ((op & 0xFF40C0u) == 0x070080u) {
                bool isRead = ((op >> 15) & 1u) != 0;
                uint32_t aa = (op >> 8) & 0x3Fu;
                uint8_t reg = static_cast<uint8_t>(op & 0x3Fu);
                if (isRead) writeReg(reg, readP(aa));
                else        writeP(aa, readReg(reg));
                return;
            }
            break;
        }

        case 0x8:
        case 0x9: {
            bool perIsY = (pfx == 0x9);
            uint32_t pp = 0xFFFFC0u + (op & 0x3Fu);
            // MOVEP [X/Y]:ea <-> [X/Y]:pp: 0000 100s W1MM MRRR 1Spp pppp
            if ((op & 0xFE4080u) == 0x084080u) {
                bool w = ((op >> 15) & 1u) != 0; // 1 = ea -> pp, 0 = pp -> ea
                uint8_t ea = static_cast<uint8_t>((op >> 8) & 0x3Fu);
                bool eaIsY = ((op >> 6) & 1u) != 0;
                bool isImm = false, usedExt = false; uint32_t extW = 0;
                uint32_t addr = calcEa(ea, isImm, extW, usedExt);
                if (w) {
                    uint32_t v = isImm ? addr : (eaIsY ? readY(addr) : readX(addr));
                    if (perIsY) writeY(pp, v); else writeX(pp, v);
                } else {
                    uint32_t v = perIsY ? readY(pp) : readX(pp);
                    if (eaIsY) writeY(addr, v); else writeX(addr, v);
                }
                return;
            }
            // MOVEP [X/Y]:pp <-> P:ea: 0000 100s W1MM MRRR 01pp pppp
            if ((op & 0xFE40C0u) == 0x084040u) {
                bool w = ((op >> 15) & 1u) != 0; // 1 = P:ea -> pp, 0 = pp -> P:ea
                uint8_t ea = static_cast<uint8_t>((op >> 8) & 0x3Fu);
                bool isImm = false, usedExt = false; uint32_t extW = 0;
                uint32_t addr = calcEa(ea, isImm, extW, usedExt);
                if (w) {
                    uint32_t v = readP(addr);
                    if (perIsY) writeY(pp, v); else writeX(pp, v);
                } else {
                    uint32_t v = perIsY ? readY(pp) : readX(pp);
                    writeP(addr, v);
                }
                return;
            }
            // MOVEP [X/Y]:pp <-> R: 0000 100s W1dd dddd 00pp pppp
            if ((op & 0xFE40C0u) == 0x084000u) {
                bool w = ((op >> 15) & 1u) != 0; // 1 = R -> pp, 0 = pp -> R
                uint8_t reg = static_cast<uint8_t>((op >> 8) & 0x3Fu);
                if (w) {
                    uint32_t v = readReg(reg);
                    if (perIsY) writeY(pp, v); else writeX(pp, v);
                } else {
                    uint32_t v = perIsY ? readY(pp) : readX(pp);
                    writeReg(reg, v);
                }
                return;
            }
            break;
        }

        case 0xA:
        case 0xB: {
            // MOVE [X/Y]:(Rn+xxxx) <-> R: 0000 101s 0111 0RRR 1WDD DDDD
            if ((op & 0xFEF880u) == 0x0A7080u) {
                int32_t disp = signExt24(readP(pc));
                pc = (pc + 1) & kMask24;
                bool isY     = (pfx == 0xB);
                uint8_t rn   = static_cast<uint8_t>((op >> 8) & 7u);
                bool isRead  = ((op >> 6) & 1u) != 0;
                uint8_t reg  = static_cast<uint8_t>(op & 0x3Fu);
                uint32_t saved = r[rn];
                updateAddrReg(rn, disp);
                uint32_t addr = r[rn];
                r[rn] = saved;
                if (isRead) writeReg(reg, isY ? readY(addr) : readX(addr));
                else { uint32_t v = readReg(reg); if (isY) writeY(addr, v); else writeX(addr, v); }
                return;
            }
            // JMP ea (0AFxxx / 0ACxxx): 0000 1010 11MM MRRR 1000 0000
            if ((op & 0xFFC0FFu) == 0x0AC080u) {
                uint8_t ea = static_cast<uint8_t>((op >> 8) & 0x3Fu);
                bool isImm = false, usedExt = false; uint32_t extW = 0;
                pc = calcEa(ea, isImm, extW, usedExt) & kMask24;
                return;
            }
            // JSR ea: 0000 1011 11MM MRRR 1000 0000
            if ((op & 0xFFC0FFu) == 0x0BC080u) {
                uint8_t ea = static_cast<uint8_t>((op >> 8) & 0x3Fu);
                bool isImm = false, usedExt = false; uint32_t extW = 0;
                uint32_t target = calcEa(ea, isImm, extW, usedExt) & kMask24;
                pushStack(pc, sr);
                pc = target;
                return;
            }
            // Jcc ea: 0000 1010 11MM MRRR 1010 CCCC
            if ((op & 0xFFC0F0u) == 0x0AC0A0u) {
                uint8_t ea = static_cast<uint8_t>((op >> 8) & 0x3Fu);
                bool isImm = false, usedExt = false; uint32_t extW = 0;
                uint32_t target = calcEa(ea, isImm, extW, usedExt) & kMask24;
                if (evalCond(static_cast<uint8_t>(op & 0xFu))) pc = target;
                return;
            }
            // JScc ea: 0000 1011 11MM MRRR 1010 CCCC
            if ((op & 0xFFC0F0u) == 0x0BC0A0u) {
                uint8_t ea = static_cast<uint8_t>((op >> 8) & 0x3Fu);
                bool isImm = false, usedExt = false; uint32_t extW = 0;
                uint32_t target = calcEa(ea, isImm, extW, usedExt) & kMask24;
                if (evalCond(static_cast<uint8_t>(op & 0xFu))) {
                    pushStack(pc, sr);
                    pc = target;
                }
                return;
            }
            // Bit manipulation: BCLR(A,b5=0), BSET(A,b5=1), BCHG(B,b5=0), BTST(B,b5=1)
            // pp: 0000 101x 10pp pppp 0S b bbbbb
            if ((op & 0xFEC080u) == 0x0A8000u) {
                uint32_t pp  = 0xFFFFC0u + ((op >> 8) & 0x3Fu);
                bool isY     = ((op >> 6) & 1u) != 0;
                bool b5      = ((op >> 5) & 1u) != 0;
                uint32_t bit = op & 0x1Fu;
                uint32_t v   = isY ? readY(pp) : readX(pp);
                if (v & (1u << bit)) sr |= SR_C; else sr &= ~SR_C;
                if (pfx == 0xA) {
                    v = b5 ? (v | (1u << bit)) : (v & ~(1u << bit));
                    if (isY) writeY(pp, v); else writeX(pp, v);
                } else if (!b5) {
                    v ^= (1u << bit);
                    if (isY) writeY(pp, v); else writeX(pp, v);
                }
                return;
            }
            // ea: 0000 101x 01MM MRRR 0S b bbbbb
            if ((op & 0xFEC080u) == 0x0A4000u) {
                uint8_t ea   = static_cast<uint8_t>((op >> 8) & 0x3Fu);
                bool isY     = ((op >> 6) & 1u) != 0;
                bool b5      = ((op >> 5) & 1u) != 0;
                uint32_t bit = op & 0x1Fu;
                bool isImm = false, usedExt = false; uint32_t extW = 0;
                uint32_t addr = calcEa(ea, isImm, extW, usedExt);
                uint32_t v = isY ? readY(addr) : readX(addr);
                if (v & (1u << bit)) sr |= SR_C; else sr &= ~SR_C;
                if (pfx == 0xA) {
                    v = b5 ? (v | (1u << bit)) : (v & ~(1u << bit));
                    if (isY) writeY(addr, v); else writeX(addr, v);
                } else if (!b5) {
                    v ^= (1u << bit);
                    if (isY) writeY(addr, v); else writeX(addr, v);
                }
                return;
            }
            // aa: 0000 101x 00aa aaaa 0S b bbbbb
            if ((op & 0xFEC080u) == 0x0A0000u) {
                uint32_t aa  = (op >> 8) & 0x3Fu;
                bool isY     = ((op >> 6) & 1u) != 0;
                bool b5      = ((op >> 5) & 1u) != 0;
                uint32_t bit = op & 0x1Fu;
                uint32_t v = isY ? readY(aa) : readX(aa);
                if (v & (1u << bit)) sr |= SR_C; else sr &= ~SR_C;
                if (pfx == 0xA) {
                    v = b5 ? (v | (1u << bit)) : (v & ~(1u << bit));
                    if (isY) writeY(aa, v); else writeX(aa, v);
                } else if (!b5) {
                    v ^= (1u << bit);
                    if (isY) writeY(aa, v); else writeX(aa, v);
                }
                return;
            }
            // reg: 0000 101x 11DD DDDD 01 b bbbbb
            if ((op & 0xFEC0C0u) == 0x0AC040u) {
                uint8_t reg  = static_cast<uint8_t>((op >> 8) & 0x3Fu);
                bool b5      = ((op >> 5) & 1u) != 0;
                uint32_t bit = op & 0x1Fu;
                uint32_t v   = readReg(reg);
                if (v & (1u << bit)) sr |= SR_C; else sr &= ~SR_C;
                if (pfx == 0xA) {
                    v = b5 ? (v | (1u << bit)) : (v & ~(1u << bit));
                    writeReg(reg, v);
                } else if (!b5) {
                    writeReg(reg, v ^ (1u << bit));
                }
                return;
            }
            // JCLR/JSET/JSCLR/JSSET #n, S, xxxx (reg: 0x0AC000/020, 0x0BC000/020)
            if ((op & 0xFEC0C0u) == 0x0AC000u) {
                uint32_t target = readP(pc);
                pc = (pc + 1) & kMask24;
                uint8_t reg  = static_cast<uint8_t>((op >> 8) & 0x3Fu);
                bool isSet   = ((op >> 5) & 1u) != 0;
                uint32_t bit = op & 0x1Fu;
                if (((readReg(reg) & (1u << bit)) != 0) == isSet) {
                    if (pfx == 0xB) pushStack(pc, sr);
                    pc = target & kMask24;
                }
                return;
            }
            // JCLR/JSET/JSCLR/JSSET pp / ea / aa
            if ((op & 0xFEC080u) == 0x0A8080u || (op & 0xFEC080u) == 0x0A4080u || (op & 0xFEC080u) == 0x0A0080u) {
                const uint8_t modeBits = static_cast<uint8_t>((op >> 14) & 3u);
                bool isY     = ((op >> 6) & 1u) != 0;
                bool isSet   = ((op >> 5) & 1u) != 0;
                uint32_t bit = op & 0x1Fu;
                uint32_t addr = (op >> 8) & 0x3Fu;
                if (modeBits == 2) addr += 0xFFFFC0u;
                else if (modeBits == 1) {
                    bool isImm = false, usedExt = false; uint32_t extW = 0;
                    addr = calcEa(static_cast<uint8_t>(addr), isImm, extW, usedExt);
                }
                uint32_t target = readP(pc);
                pc = (pc + 1) & kMask24;
                uint32_t v   = isY ? readY(addr) : readX(addr);
                if (((v & (1u << bit)) != 0) == isSet) {
                    if (pfx == 0xB) pushStack(pc, sr);
                    pc = target & kMask24;
                }
                return;
            }
            break;
        }

        case 0xC: {
            // JMP xxx (12-bit): 0000 1100 0000 aaaa aaaa aaaa
            if ((op & 0xFFF000u) == 0x0C0000u) {
                pc = op & 0xFFFu;
                return;
            }
            // Barrel Shifter & Bitfield Group: 0x0C1xxx
            if ((op & 0xFFF000u) == 0x0C1000u) {
                // ASL #ii, S2, D: 0000 1100 0001 1101 Siii iiiD
                if ((op & 0xFFFF00u) == 0x0C1D00u) {
                    int sIdx = (op >> 7) & 1;
                    int dIdx = op & 1;
                    uint8_t sh = static_cast<uint8_t>((op >> 1) & 0x3Fu);
                    int64_t val = readAcc56(sIdx);
                    bool carry = false;
                    bool ovf   = false;
                    int64_t res = val;
                    if (sh > 0) {
                        if (sh >= 56) {
                            carry = (sh == 56) ? ((val & 1LL) != 0) : false;
                            ovf   = (val != 0);
                            res   = 0;
                        } else {
                            carry = ((val >> (56 - sh)) & 1LL) != 0;
                            // Overflow if any bit shifted out differs from final sign bit
                            int64_t signBits = val >> (55 - sh);
                            ovf = (signBits != 0 && signBits != -1);
                            res = signExt56(static_cast<int64_t>(static_cast<uint64_t>(val) << sh));
                        }
                    }
                    writeAcc56(dIdx, res);
                    updateCcrFromAcc(res, res, true, carry, true, ovf);
                    return;
                }
                // ASR #ii, S2, D: 0000 1100 0001 1100 Siii iiiD
                if ((op & 0xFFFF00u) == 0x0C1C00u) {
                    int sIdx = (op >> 7) & 1;
                    int dIdx = op & 1;
                    uint8_t sh = static_cast<uint8_t>((op >> 1) & 0x3Fu);
                    int64_t val = readAcc56(sIdx);
                    bool carry = false;
                    int64_t res = val;
                    if (sh > 0) {
                        if (sh >= 56) {
                            carry = (val < 0);
                            res   = (val < 0) ? -1LL : 0LL;
                        } else {
                            carry = ((val >> (sh - 1)) & 1LL) != 0;
                            res   = val >> sh;
                        }
                    }
                    writeAcc56(dIdx, res);
                    updateCcrFromAcc(res, res, true, carry, true, false);
                    return;
                }
                // LSL #ii, D (0x0C1E80..0x0C1EBF) / LSR #ii, D (0x0C1EC0..0x0C1EFF)
                if ((op & 0xFFFF80u) == 0x0C1E80u) {
                    bool isRight = ((op >> 6) & 1u) != 0;
                    uint8_t sh   = static_cast<uint8_t>((op >> 1) & 0x1Fu);
                    int dIdx     = op & 1;
                    int64_t accD = readAcc56(dIdx);
                    uint32_t d1  = static_cast<uint32_t>((accD >> 24) & kMask24);
                    bool carry   = false;
                    if (sh > 0) {
                        if (isRight) {
                            carry = (sh <= 24) ? (((d1 >> (sh - 1)) & 1u) != 0) : false;
                            d1 = (sh >= 24) ? 0u : (d1 >> sh);
                        } else {
                            carry = (sh <= 24) ? (((d1 >> (24 - sh)) & 1u) != 0) : false;
                            d1 = (sh >= 24) ? 0u : ((d1 << sh) & kMask24);
                        }
                    }
                    writeAcc56(dIdx, (accD & ~0x0000FFFFFF000000LL) | (int64_t(d1) << 24));
                    sr &= ~(SR_C | SR_V | SR_Z | SR_N);
                    if (carry) sr |= SR_C;
                    if (d1 == 0) sr |= SR_Z;
                    if (d1 & 0x800000u) sr |= SR_N;
                    return;
                }
                // NORMF S, D: 0000 1100 0001 1110 0010 sssD
                if ((op & 0xFFFFF0u) == 0x0C1E20u) {
                    uint8_t sReg = decodeSssReg(static_cast<uint8_t>((op >> 1) & 7u));
                    int dIdx     = op & 1;
                    int32_t cnt  = signExt24(readReg(sReg));
                    int64_t val  = readAcc56(dIdx);
                    int64_t res  = val;
                    bool ovf     = false;
                    bool carry   = false;
                    if (cnt < 0) {
                        uint32_t sh = static_cast<uint32_t>(-cnt);
                        if (sh >= 56) { carry = (sh == 56) ? ((val & 1LL) != 0) : false; ovf = (val != 0); res = 0; }
                        else {
                            carry = ((val >> (56 - sh)) & 1LL) != 0;
                            int64_t signBits = val >> (55 - sh);
                            ovf = (signBits != 0 && signBits != -1);
                            res = signExt56(static_cast<int64_t>(static_cast<uint64_t>(val) << sh));
                        }
                    } else if (cnt > 0) {
                        uint32_t sh = static_cast<uint32_t>(cnt);
                        if (sh >= 56) { carry = (val < 0); res = (val < 0) ? -1LL : 0LL; }
                        else { carry = ((val >> (sh - 1)) & 1LL) != 0; res = val >> sh; }
                    }
                    writeAcc56(dIdx, res);
                    updateCcrFromAcc(res, res, true, carry, true, ovf);
                    return;
                }
                // CLB S, D: 0000 1100 0001 1110 0000 00SD
                if ((op & 0xFFFFFCu) == 0x0C1E00u) {
                    int sIdx = (op >> 1) & 1;
                    int dIdx = op & 1;
                    int64_t val = readAcc56(sIdx);
                    int32_t r24 = 0;
                    if (val != 0) {
                        int signB = static_cast<int>((val >> 55) & 1LL);
                        int leading = 1;
                        for (int bit = 54; bit >= 0; --bit) {
                            if (static_cast<int>((val >> bit) & 1LL) == signB) ++leading;
                            else break;
                        }
                        r24 = 9 - leading;
                    }
                    int64_t res = int64_t(r24) << 24;
                    writeAcc56(dIdx, res);
                    sr &= ~(SR_N | SR_Z | SR_V);
                    if (r24 == 0) sr |= SR_Z;
                    if (r24 < 0)  sr |= SR_N;
                    return;
                }
                // EXTRACTU S1, S2, D: 0000 1100 0001 1010 100s SSSD
                if ((op & 0xFFFFE0u) == 0x0C1A80u) {
                    int s2Idx    = (op >> 4) & 1;
                    uint8_t s1Rg = decodeSssReg(static_cast<uint8_t>((op >> 1) & 7u));
                    int dIdx     = op & 1;
                    uint32_t ctrl = readReg(s1Rg);
                    uint32_t width  = (ctrl >> 12) & 0x3Fu;
                    uint32_t offset = ctrl & 0x3Fu;
                    uint64_t uVal   = static_cast<uint64_t>(readAcc56(s2Idx)) & 0x00FFFFFFFFFFFFFFULL;
                    uint64_t resU   = 0;
                    if (width > 0 && offset < 56) {
                        uint64_t shifted = uVal >> offset;
                        uint64_t mask = (width >= 56) ? 0x00FFFFFFFFFFFFFFULL : ((1ULL << width) - 1ULL);
                        resU = shifted & mask;
                    }
                    int64_t res56 = signExt56(static_cast<int64_t>(resU));
                    writeAcc56(dIdx, res56);
                    updateCcrFromAcc(res56, res56, true, false, true, false);
                    return;
                }
            }
            // BRCLR / BRSET reg: 0000 1100 11dd dddd 10B bbbbb
            if ((op & 0xFFC0C0u) == 0x0CC080u) {
                uint32_t base = pc - 1;
                int32_t rel = signExt24(readP(pc));
                pc = (pc + 1) & kMask24;
                uint8_t reg  = static_cast<uint8_t>((op >> 8) & 0x3Fu);
                bool isSet   = ((op >> 5) & 1u) != 0;
                uint32_t bit = op & 0x1Fu;
                if (((readReg(reg) & (1u << bit)) != 0) == isSet) {
                    pc = static_cast<uint32_t>(base + rel) & kMask24;
                }
                return;
            }
            // BRCLR / BRSET pp (0x0CC000), ea (0x0C8000), aa (0x0C8080)
            if ((op & 0xFFC080u) == 0x0CC000u || (op & 0xFFC000u) == 0x0C8000u) {
                uint32_t base = pc - 1;
                bool isPp    = ((op >> 14) & 1u) != 0;
                bool isAa    = (!isPp) && (((op >> 7) & 1u) != 0);
                uint32_t addr = (op >> 8) & 0x3Fu;
                if (isPp) addr += 0xFFFFC0u;
                else if (!isAa) {
                    bool isImm = false, usedExt = false; uint32_t extW = 0;
                    addr = calcEa(static_cast<uint8_t>(addr), isImm, extW, usedExt);
                }
                int32_t rel  = signExt24(readP(pc));
                pc = (pc + 1) & kMask24;
                bool isY     = ((op >> 6) & 1u) != 0;
                bool isSet   = ((op >> 5) & 1u) != 0;
                uint32_t bit = op & 0x1Fu;
                uint32_t v   = isY ? readY(addr) : readX(addr);
                if (((v & (1u << bit)) != 0) == isSet) {
                    pc = static_cast<uint32_t>(base + rel) & kMask24;
                }
                return;
            }
            break;
        }

        case 0xD: {
            // JSR xxx (12-bit): 0000 1101 0000 aaaa aaaa aaaa
            if ((op & 0xFFF000u) == 0x0D0000u) {
                pushStack(pc, sr);
                pc = op & 0xFFFu;
                return;
            }
            // Bcc xxxx (long relative): 0000 1101 0001 0000 0100 CCCC
            if ((op & 0xFFFFF0u) == 0x0D1040u) {
                uint32_t base = pc - 1;
                int32_t rel = signExt24(readP(pc));
                pc = (pc + 1) & kMask24;
                if (evalCond(static_cast<uint8_t>(op & 0xFu))) {
                    pc = static_cast<uint32_t>(base + rel) & kMask24;
                }
                return;
            }
            // BRA xxxx (long relative): 0000 1101 0001 0000 1100 0000
            if (op == 0x0D10C0u) {
                uint32_t base = pc - 1;
                int32_t rel = signExt24(readP(pc));
                pc = static_cast<uint32_t>(base + rel) & kMask24;
                return;
            }
            // BSR xxxx (long relative): 0000 1101 0001 0000 1000 0000
            if (op == 0x0D1080u) {
                uint32_t base = pc - 1;
                int32_t rel = signExt24(readP(pc));
                pc = (pc + 1) & kMask24;
                pushStack(pc, sr);
                pc = static_cast<uint32_t>(base + rel) & kMask24;
                return;
            }
            // BScc xxxx (long relative): 0000 1101 0001 0000 0000 CCCC
            if ((op & 0xFFFFF0u) == 0x0D1000u) {
                uint32_t base = pc - 1;
                int32_t rel = signExt24(readP(pc));
                pc = (pc + 1) & kMask24;
                if (evalCond(static_cast<uint8_t>(op & 0xFu))) {
                    pushStack(pc, sr);
                    pc = static_cast<uint32_t>(base + rel) & kMask24;
                }
                return;
            }
            // BRA Rn (0x0D18C0), BSR Rn (0x0D1880), Bcc Rn (0x0D1840), BScc Rn (0x0D1800)
            if ((op & 0xFFF800u) == 0x0D1800u) {
                uint32_t base = pc - 1;
                int32_t rel = signExt24(r[(op >> 8) & 7u]);
                if ((op & 0xFFF8FFu) == 0x0D18C0u) {
                    pc = static_cast<uint32_t>(base + rel) & kMask24;
                    return;
                }
                if ((op & 0xFFF8FFu) == 0x0D1880u) {
                    pushStack(pc, sr);
                    pc = static_cast<uint32_t>(base + rel) & kMask24;
                    return;
                }
                if ((op & 0xFFF8F0u) == 0x0D1840u) {
                    if (evalCond(static_cast<uint8_t>(op & 0xFu))) {
                        pc = static_cast<uint32_t>(base + rel) & kMask24;
                    }
                    return;
                }
                if ((op & 0xFFF8F0u) == 0x0D1800u) {
                    if (evalCond(static_cast<uint8_t>(op & 0xFu))) {
                        pushStack(pc, sr);
                        pc = static_cast<uint32_t>(base + rel) & kMask24;
                    }
                    return;
                }
            }
            // BSCLR / BSSET reg: 0000 1101 11dd dddd 10B bbbbb
            if ((op & 0xFFC0C0u) == 0x0DC080u) {
                uint32_t base = pc - 1;
                int32_t rel = signExt24(readP(pc));
                pc = (pc + 1) & kMask24;
                uint8_t reg  = static_cast<uint8_t>((op >> 8) & 0x3Fu);
                bool isSet   = ((op >> 5) & 1u) != 0;
                uint32_t bit = op & 0x1Fu;
                if (((readReg(reg) & (1u << bit)) != 0) == isSet) {
                    pushStack(pc, sr);
                    pc = static_cast<uint32_t>(base + rel) & kMask24;
                }
                return;
            }
            // BSCLR / BSSET pp (0x0DC000), ea (0x0D8000), aa (0x0D8080)
            if ((op & 0xFFC080u) == 0x0DC000u || (op & 0xFFC000u) == 0x0D8000u) {
                uint32_t base = pc - 1;
                bool isPp    = ((op >> 14) & 1u) != 0;
                bool isAa    = (!isPp) && (((op >> 7) & 1u) != 0);
                uint32_t addr = (op >> 8) & 0x3Fu;
                if (isPp) addr += 0xFFFFC0u;
                else if (!isAa) {
                    bool isImm = false, usedExt = false; uint32_t extW = 0;
                    addr = calcEa(static_cast<uint8_t>(addr), isImm, extW, usedExt);
                }
                int32_t rel  = signExt24(readP(pc));
                pc = (pc + 1) & kMask24;
                bool isY     = ((op >> 6) & 1u) != 0;
                bool isSet   = ((op >> 5) & 1u) != 0;
                uint32_t bit = op & 0x1Fu;
                uint32_t v   = isY ? readY(addr) : readX(addr);
                if (((v & (1u << bit)) != 0) == isSet) {
                    pushStack(pc, sr);
                    pc = static_cast<uint32_t>(base + rel) & kMask24;
                }
                return;
            }
            break;
        }

        case 0xE: { // Jcc xxx (12-bit): 0000 1110 CCCC aaaa aaaa aaaa
            if (evalCond(static_cast<uint8_t>((op >> 12) & 0xFu))) pc = op & 0xFFFu;
            return;
        }

        case 0xF: { // JScc xxx (12-bit): 0000 1111 CCCC aaaa aaaa aaaa
            if (evalCond(static_cast<uint8_t>((op >> 12) & 0xFu))) {
                pushStack(pc, sr);
                pc = op & 0xFFFu;
            }
            return;
        }
    }

    ++unknownOpCount;
    lastUnknownPc = (pc - 1) & kMask24;
    lastUnknownOp = op;
}

NL3_COLD_ABI void Dsp56362::decodeSlot(uint32_t addr) {
    uint32_t idx = addr & (kMemSize - 1);
    uint32_t op = pMem[idx] & kMask24;
    DecodedOp dec{};
    dec.raw = op;

    auto decodeAlu = [&](uint8_t aluByte) {
        dec.aluByte = aluByte;
        if (aluByte == 0x00u) {
            dec.aluKind = AluKind::Nop;
            return;
        }
        if (aluByte & 0x80u) {
            static constexpr uint8_t kQqqXy[8][2] = {
                {0, 0}, {2, 2}, {1, 0}, {3, 2},
                {0, 3}, {2, 0}, {1, 2}, {3, 1}
            };
            uint8_t qqq  = (aluByte >> 4) & 7u;
            uint8_t dIdx = (aluByte >> 3) & 1u;
            uint8_t neg  = (aluByte >> 2) & 1u;
            uint8_t kind = aluByte & 3u;
            uint8_t rnd  = (kind == 1 || kind == 3) ? 1u : 0u;
            uint8_t mac  = (kind >= 2) ? 1u : 0u;
            dec.aluKind = AluKind::Mpy;
            dec.aluMeta = static_cast<uint8_t>(
                dIdx | (neg << 1) | (rnd << 2) | (mac << 3) |
                (kQqqXy[qqq][0] << 4) | (kQqqXy[qqq][1] << 6));
            return;
        }
        uint8_t jjj  = (aluByte >> 4) & 7u;
        uint8_t dIdx = (aluByte >> 3) & 1u;
        uint8_t kkk  = aluByte & 7u;
        if (jjj == 0 && kkk == 1) {
            dec.aluKind = AluKind::TfrAcc;
            dec.aluMeta = dIdx;
            return;
        }
        if (jjj == 0 && kkk == 3) {
            dec.aluKind = AluKind::Tst;
            dec.aluMeta = dIdx;
            return;
        }
        if ((jjj == 1 && (kkk == 0 || kkk == 4)) || (jjj == 0 && kkk == 5)) {
            dec.aluKind = AluKind::AddSubAcc;
            dec.aluMeta = static_cast<uint8_t>(dIdx | ((kkk != 0) ? 2u : 0u) | ((kkk == 5) ? 8u : 0u));
            return;
        }
        if (jjj == 0 && kkk == 7) {
            dec.aluKind = AluKind::Cmpm;
            dec.aluMeta = dIdx;
            return;
        }
        if (aluByte == 0x1Du || aluByte == 0x15u) {
            dec.aluKind = AluKind::Maxm;
            dec.aluMeta = (aluByte == 0x15u) ? 1u : 0u;
            return;
        }
        if (jjj == 1 && kkk == 1) {
            dec.aluKind = AluKind::Rnd;
            dec.aluMeta = dIdx;
            return;
        }
        if (jjj == 1 && kkk == 3) {
            dec.aluKind = AluKind::Clr;
            dec.aluMeta = dIdx;
            return;
        }
        if (jjj == 2 || jjj == 3) {
            if (kkk == 0 || kkk == 4) {
                dec.aluKind = AluKind::AddSubPair;
                dec.aluMeta = static_cast<uint8_t>(dIdx | ((kkk == 4) ? 2u : 0u) | ((jjj == 3) ? 16u : 0u));
                return;
            }
            if (kkk == 2) {
                dec.aluKind = AluKind::Shift1;
                dec.aluMeta = static_cast<uint8_t>(dIdx | ((jjj == 3) ? 2u : 0u));
                return;
            }
            if (kkk == 3) {
                dec.aluKind = AluKind::LsrLsl1;
                dec.aluMeta = static_cast<uint8_t>(dIdx | ((jjj == 3) ? 2u : 0u));
                return;
            }
            if (kkk == 6) {
                dec.aluKind = AluKind::AbsNeg;
                dec.aluMeta = static_cast<uint8_t>(dIdx | ((jjj == 3) ? 2u : 0u));
                return;
            }
        }
        if (jjj >= 4) {
            static constexpr uint8_t kJjXy[4] = { 0, 2, 1, 3 }; // X0, Y0, X1, Y1
            uint8_t xy = kJjXy[jjj & 3u];
            if (kkk == 1) {
                dec.aluKind = AluKind::TfrXy;
                dec.aluMeta = static_cast<uint8_t>(dIdx | (xy << 4));
                return;
            }
            if (kkk == 0 || kkk == 4 || kkk == 5) {
                dec.aluKind = AluKind::AddSubXy;
                uint8_t isSub = (kkk != 0) ? 2u : 0u;
                uint8_t isCmp = (kkk == 5) ? 8u : 0u;
                dec.aluMeta = static_cast<uint8_t>(dIdx | isSub | isCmp | (xy << 4));
                return;
            }
            if (kkk == 7) {
                dec.aluKind = AluKind::Cmpm;
                dec.aluMeta = static_cast<uint8_t>(dIdx | 4u | (xy << 4));
                return;
            }
        }
        dec.aluKind = AluKind::Generic;
    };

    if (op >= 0x100000u) {
        decodeAlu(static_cast<uint8_t>(op & 0xFFu));
        uint8_t hi = static_cast<uint8_t>((op >> 20) & 0xFu);
        if (hi == 1) {
            dec.kind = DecKind::ParPm1;
            dec.a = 1;
        } else if (hi == 2 || hi == 3) {
            uint32_t upper = (op >> 8) & 0xFFFFu;
            if (hi == 2 && (upper & 0xFFE0u) == 0x2020u) {
                dec.kind = DecKind::ParIfcc;
                dec.a = static_cast<uint8_t>(upper & 0x0Fu);       // cc
                dec.b = static_cast<uint8_t>((upper >> 4) & 1u);   // updateCcr
            } else if (upper == 0x2000u) {
                dec.kind = DecKind::ParNone;
            } else if ((upper & 0xFFE0u) == 0x2040u) {
                dec.kind = DecKind::ParPm2Ea;
                dec.a = static_cast<uint8_t>((op >> 8) & 0x1Fu);
            } else if ((upper & 0xFC00u) == 0x2000u) {
                dec.kind = DecKind::ParPm2Reg;
                dec.a = static_cast<uint8_t>((op >> 13) & 0x1Fu);
                dec.b = static_cast<uint8_t>((op >> 8) & 0x1Fu);
            } else {
                dec.kind = DecKind::ParPm2Imm;
                dec.a = static_cast<uint8_t>((op >> 16) & 0x1Fu);
                dec.b = static_cast<uint8_t>((op >> 8) & 0xFFu);
            }
        } else if (hi <= 7) {
            uint8_t value = static_cast<uint8_t>(((op >> 16) & 7u) | ((op >> 17) & 0x18u));
            if ((value >> 2) == 0) {
                dec.kind = DecKind::ParLMove;
                dec.a = static_cast<uint8_t>(((op >> 16) & 3u) | ((op >> 17) & 4u)); // lreg
                dec.b = static_cast<uint8_t>((op >> 8) & 0x3Fu);                     // eaMode / aa
                uint8_t flags = 0;
                if ((op >> 14) & 1u) flags |= 1u; // isEa
                if ((op >> 15) & 1u) flags |= 2u; // isRead
                dec.c = flags;
            } else {
                dec.kind = DecKind::ParPm4Single;
                dec.a = value;
                dec.b = static_cast<uint8_t>((op >> 8) & 0x3Fu);
                uint8_t flags = 0;
                if ((op >> 14) & 1u) flags |= 1u; // isEa
                if ((op >> 15) & 1u) flags |= 2u; // isRead
                if ((op >> 19) & 1u) flags |= 4u; // isY
                dec.c = flags;
            }
        } else {
            // Pm8 dual X:ea, Y:ea move
            static constexpr uint8_t kXRegs[4] = { REG_X0, REG_X1, REG_A, REG_B };
            static constexpr uint8_t kYRegs[4] = { REG_Y0, REG_Y1, REG_A, REG_B };
            dec.kind = DecKind::ParPm8Dual;
            dec.a = kXRegs[(op >> 18) & 3u];
            dec.b = kYRegs[(op >> 16) & 3u];
            uint8_t ea1 = static_cast<uint8_t>((op >> 8) & 0x1Fu);
            if ((ea1 >> 3) == 0) ea1 |= (1u << 5);
            uint8_t ea2 = static_cast<uint8_t>(((op >> 13) & 3u) | (((op >> 20) & 3u) << 3));
            if ((ea1 & 4u) == 0) ea2 |= 4u;
            if ((ea2 >> 3) == 0) ea2 |= (1u << 5);
            dec.c = ea1;
            dec.d = static_cast<uint8_t>((ea2 & 0x3Fu) |
                (((op >> 15) & 1u) << 6) | // bit 6: readX
                (((op >> 22) & 1u) << 7)); // bit 7: readY
        }
    } else if ((op & 0xFE4000u) == 0x080000u) {
        decodeAlu(static_cast<uint8_t>(op & 0xFFu));
        dec.kind = DecKind::ParPm0;
        dec.a = static_cast<uint8_t>((op >> 8) & 0x3Fu);
        dec.b = static_cast<uint8_t>(((op >> 15) & 1u) | (((op >> 16) & 1u) << 1));
    } else {
        if (op == 0x000000u) {
            dec.kind = DecKind::Nop;
        } else if (op == 0x00000Cu) {
            dec.kind = DecKind::Rts;
        } else if ((op & 0xFFF000u) == 0x0C0000u) {
            dec.kind = DecKind::Jmp12;
        } else if ((op & 0xFFF000u) == 0x0D0000u) {
            dec.kind = DecKind::Jsr12;
        } else if ((op & 0xFF0000u) == 0x0E0000u) {
            dec.kind = DecKind::Jcc12;
            dec.a = static_cast<uint8_t>((op >> 12) & 0xFu);
        } else if ((op & 0xFFFC20u) == 0x050C00u) {
            dec.kind = DecKind::BraShort;
        } else if ((op & 0xFF0C20u) == 0x050400u) {
            dec.kind = DecKind::BccShort;
            dec.a = static_cast<uint8_t>((op >> 12) & 0xFu);
        } else if ((op & 0xFFFFF0u) == 0x0D1040u) {
            dec.kind = DecKind::BccLong;
            dec.a = static_cast<uint8_t>(op & 0xFu);
        } else if (op == 0x0D10C0u) {
            dec.kind = DecKind::BraLong;
        } else if ((op & 0xFFC000u) == 0x040000u) {
            // LUA (Rn+aa), D
            dec.kind = DecKind::LuaOff7;
            uint8_t aHi = static_cast<uint8_t>((op >> 11) & 7u);
            uint8_t aLo = static_cast<uint8_t>((op >> 4) & 0xFu);
            dec.a = static_cast<uint8_t>((op >> 8) & 7u);     // rn
            dec.b = static_cast<uint8_t>(op & 0xFu);          // dst (bit3 = isN, bits2..0 = reg)
            dec.c = static_cast<uint8_t>((aHi << 4) | aLo);   // signed 7-bit offset
        } else if ((op & 0xFFE0C0u) == 0x0100C0u) {
            // MulShift: MPY/MPYR/MAC/MACR S, #n, D
            static constexpr uint8_t kMulXy[4] = { 3, 0, 2, 1 }; // Y1, X0, Y0, X1
            dec.kind = DecKind::MulShift;
            dec.a = static_cast<uint8_t>((op >> 8) & 0x1Fu);  // shift
            dec.b = kMulXy[(op >> 4) & 3u];                   // xyIdx
            dec.c = static_cast<uint8_t>(op & 0x0Fu);         // bit3=dIdx, bit2=neg, bits1..0=kind
        } else if ((op & 0xFE0080u) == 0x020080u) {
            // MOVE [X/Y]:(Rn+xxx) <-> D
            dec.kind = DecKind::MoveRnDisp;
            uint8_t aHi = static_cast<uint8_t>((op >> 11) & 0x3Fu);
            uint8_t aLo = static_cast<uint8_t>((op >> 6) & 1u);
            dec.a = static_cast<uint8_t>((op >> 8) & 7u);
            dec.b = static_cast<uint8_t>(op & 0xFu);
            dec.c = static_cast<uint8_t>((aHi << 1) | aLo);
            dec.d = static_cast<uint8_t>(((op >> 4) & 3u)); // bit0=isRead, bit1=isY
        } else if ((op & 0xFE0000u) == 0x020000u) {
            // Tcc
            dec.kind = DecKind::Tcc;
            dec.a = static_cast<uint8_t>((op >> 12) & 0xFu);  // cc
            dec.b = static_cast<uint8_t>((op >> 3) & 0xFu);   // pair idx
            dec.c = static_cast<uint8_t>(((op >> 16) & 1u) | (((op >> 11) & 1u) << 1));
        } else if ((op & 0xFFFE00u) == 0x0C1C00u) {
            // ASL/ASR #ii, S, D
            dec.kind = DecKind::AslAsrImm;
            dec.a = static_cast<uint8_t>((op >> 1) & 0x3Fu);  // shift 0..63
            dec.b = static_cast<uint8_t>(((op >> 8) & 1u) | (((op >> 7) & 1u) << 1) | ((op & 1u) << 2));
        } else if ((op & 0xFFFFF0u) == 0x0C1E20u) {
            // NORMF S, D
            dec.kind = DecKind::Normf;
            dec.a = decodeSssReg(static_cast<uint8_t>((op >> 1) & 7u));
            dec.b = static_cast<uint8_t>(op & 1u);
        } else if ((op & 0xFF00F0u) == 0x060080u) {
            // DO #xxx, expr
            dec.kind = DecKind::DoImm;
        } else if ((op & 0xFFFFC0u) == 0x0141C0u) {
            // MPYI/MPYRI/MACI/MACRI #xxxx, S, D
            static constexpr uint8_t kJjXy[4] = { 0, 2, 1, 3 };
            dec.kind = DecKind::Mpyi;
            dec.a = kJjXy[(op >> 4) & 3u];
            dec.b = static_cast<uint8_t>(op & 0x0Fu); // bit3=dIdx, bit2=neg, bits1..0=kind
        } else if ((op & 0xFEF880u) == 0x0A7080u) {
            dec.kind = DecKind::MoveLongDisp;
            dec.a = static_cast<uint8_t>((op >> 8) & 7u);
            dec.b = static_cast<uint8_t>(op & 0x3Fu);
            dec.c = static_cast<uint8_t>(((op >> 6) & 1u) | ((((op >> 16) & 0xFu) == 0xBu) ? 2u : 0u));
        } else if ((op & 0xFFFE80u) == 0x012480u || (op & 0xFFFE80u) == 0x012680u) {
            const bool isDmac = ((op & 0xFFFE80u) == 0x012480u);
            const uint8_t qq = static_cast<uint8_t>(op & 0xFu);
            const uint8_t xy1 = static_cast<uint8_t>(kQqqqMpy[qq][0] - REG_X0);
            const uint8_t xy2 = static_cast<uint8_t>(kQqqqMpy[qq][1] - REG_X0);
            const uint8_t b8 = static_cast<uint8_t>((op >> 8) & 1u);
            const uint8_t b6 = static_cast<uint8_t>((op >> 6) & 1u);
            const uint8_t dIdx = static_cast<uint8_t>((op >> 5) & 1u);
            const uint8_t neg = static_cast<uint8_t>((op >> 4) & 1u);
            const uint8_t ss = static_cast<uint8_t>((b8 << 1) | b6);
            const uint8_t v1U = isDmac ? ((ss == 3u) ? 1u : 0u) : b6;
            const uint8_t v2U = isDmac ? ((ss != 0u) ? 1u : 0u) : 1u;
            const uint8_t accMode = isDmac ? 2u : (b8 ? 0u : 1u);
            dec.kind = DecKind::DmacMulti;
            dec.a = static_cast<uint8_t>(xy1 | (xy2 << 2));
            dec.b = static_cast<uint8_t>(v1U | (v2U << 1) | (neg << 2) | (dIdx << 3) | (accMode << 4));
        } else if ((op & 0xFFFFFCu) == 0x0C1E00u) {
            dec.kind = DecKind::Clb;
            dec.a = static_cast<uint8_t>((op >> 1) & 1u);
            dec.b = static_cast<uint8_t>(op & 1u);
        } else if ((op & 0xFF00E0u) == 0x0500A0u) {
            dec.kind = DecKind::MovecImm;
            dec.a = static_cast<uint8_t>(op & 0x3Fu);
            dec.b = static_cast<uint8_t>((op >> 8) & 0xFFu);
        } else if ((op & 0xFF40A0u) == 0x050020u) {
            dec.kind = DecKind::MovecAa;
            dec.a = static_cast<uint8_t>(op & 0x3Fu);
            dec.b = static_cast<uint8_t>((op >> 8) & 0x3Fu);
            dec.c = static_cast<uint8_t>(((op >> 15) & 1u) | (((op >> 6) & 1u) << 1));
        } else if ((op & 0xFF00FCu) == 0x0000B8u || (op & 0xFF00FCu) == 0x0000F8u) {
            dec.kind = DecKind::AndiOri;
            dec.a = static_cast<uint8_t>((op >> 8) & 0xFFu);
            dec.b = static_cast<uint8_t>(op & 3u);
            dec.c = ((op & 0x000040u) != 0u) ? 1u : 0u; // 1 = ORI, 0 = ANDI
        } else if ((op & 0xFFC0F0u) == 0x014080u || (op & 0xFFFFF0u) == 0x0140C0u) {
            dec.kind = DecKind::ImmAlu;
            dec.a = static_cast<uint8_t>(op & 7u);          // opCode3
            dec.b = static_cast<uint8_t>((op >> 3) & 1u);   // dIdx
            dec.c = static_cast<uint8_t>((op >> 8) & 0x3Fu);// imm6 (when d==0)
            dec.d = ((op & 0xFFFFF0u) == 0x0140C0u) ? 1u : 0u; // 1 = 24-bit ext word
        } else if (op == 0x04B30Du && pMem[(idx + 1u) & (kMemSize - 1u)] == 0x000000u) {
            dec.kind = DecKind::FrameSyncBrclr;
        } else if ((op & 0xFEFF80u) == 0x08F480u) {
            dec.kind = DecKind::MovepImmPp;
            dec.a = static_cast<uint8_t>(0x40u + (op & 0x3Fu));
        } else if (((op & 0xFEC080u) == 0x0A0000u || (op & 0xFEC080u) == 0x0A8000u || (op & 0xFF8080u) == 0x010000u) &&
                   (op & 0x1Fu) < 24u) {
            const bool isQq = ((op & 0xFF8080u) == 0x010000u);
            const bool isPp = (!isQq) && ((op & 0xFEC080u) == 0x0A8000u);
            const uint8_t hiBit = isQq ? static_cast<uint8_t>((op >> 14) & 1u)
                                       : static_cast<uint8_t>((((op >> 16) & 0xFu) == 0xBu) ? 1u : 0u);
            const uint8_t loBit = static_cast<uint8_t>((op >> 5) & 1u);
            const uint8_t opKind = static_cast<uint8_t>((hiBit << 1) | loBit);
            const uint8_t addr6 = static_cast<uint8_t>((op >> 8) & 0x3Fu);
            dec.kind = DecKind::BitOpConstAddr;
            dec.a = static_cast<uint8_t>((op & 0x1Fu) | (opKind << 5));
            dec.b = isQq ? static_cast<uint8_t>(0x80u + addr6)
                  : isPp ? static_cast<uint8_t>(0xC0u + addr6)
                  : addr6;
            dec.c = static_cast<uint8_t>((op >> 6) & 1u);
        } else if ((op & 0xFEC080u) == 0x0A4000u && (op & 0x1Fu) < 24u && (((op >> 8) & 0x3Cu) != 0x34u)) {
            const uint8_t hiBit = static_cast<uint8_t>((((op >> 16) & 0xFu) == 0xBu) ? 1u : 0u);
            const uint8_t loBit = static_cast<uint8_t>((op >> 5) & 1u);
            dec.kind = DecKind::BitOpEa;
            dec.a = static_cast<uint8_t>((op & 0x1Fu) | (((hiBit << 1) | loBit) << 5));
            dec.b = static_cast<uint8_t>((op >> 8) & 0x3Fu);
            dec.c = static_cast<uint8_t>((op >> 6) & 1u);
        } else if ((op & 0xFF40A0u) == 0x044080u || (op & 0xFF40A0u) == 0x044020u || (op & 0xFE40C0u) == 0x084000u) {
            dec.kind = DecKind::MovepReg;
            dec.a = static_cast<uint8_t>((op >> 8) & 0x3Fu);
            dec.b = ((op & 0xFE40C0u) == 0x084000u)
                ? static_cast<uint8_t>(0x40u + (op & 0x3Fu))
                : static_cast<uint8_t>(((op >> 1) & 0x20u) | (op & 0x1Fu));
            dec.c = static_cast<uint8_t>((op >> 15) & 1u);
        } else if ((op & 0xFFFFE0u) == 0x0C1A80u) {
            // EXTRACTU S1, S2, D
            dec.kind = DecKind::Extractu;
            dec.a = decodeSssReg(static_cast<uint8_t>((op >> 1) & 7u));
            dec.b = static_cast<uint8_t>(((op >> 4) & 1u) | ((op & 1u) << 1));
        } else if ((op & 0xFFC0FFu) == 0x0BC080u) {
            // JSR ea
            dec.kind = DecKind::JsrEa;
            dec.a = static_cast<uint8_t>((op >> 8) & 0x3Fu);
        } else if ((op & 0xFFFFC7u) == 0x018040u) {
            // DIV S, D
            static constexpr uint8_t kJjXy[4] = { 0, 2, 1, 3 };
            dec.kind = DecKind::Div;
            dec.a = kJjXy[(op >> 4) & 3u];
            dec.b = static_cast<uint8_t>((op >> 3) & 1u);
        } else {
            dec.kind = DecKind::NonParFallback;
        }
    }

    pCache[idx] = dec;
}

void Dsp56362::analyzeProgramCache() {
    // Runs once after P-memory bootload. Computes exact multi-word instruction lengths,
    // 3-bit per-flag dead-CCR liveness (bit0=NZV, bit1=EU, bit2=C), trailing NOP fusion,
    // Fast* opcode specialization, and x86_64 native machine-code JIT compilation.
    constexpr uint32_t kScanMax = 0x2000u; // NL3 DSP P-memory uses $0000..$1FFF
    std::vector<uint8_t> isLoopEnd(kMemSize, 0);
    std::vector<uint8_t> isLoopCheckPc(kMemSize, 0);
    std::vector<uint16_t> loopStartHint(kMemSize, 0xFFFFu);
    std::vector<uint8_t> isRepBody(kMemSize, 0);
    std::vector<uint8_t> wordLen(kScanMax, 1);

    auto eaExt = [](uint32_t ea) noexcept -> uint8_t {
        return (((ea >> 3) & 7u) == 6u) ? 1u : 0u;
    };
    auto opcodeWordLen = [&](uint32_t op) noexcept -> uint8_t {
        if (op >= 0x100000u) {
            const uint8_t hi = static_cast<uint8_t>((op >> 20) & 0xFu);
            if (hi == 1u) return static_cast<uint8_t>(1u + eaExt((op >> 8) & 0x3Fu));
            if (hi >= 4u && hi <= 7u) return static_cast<uint8_t>(1u + (((op >> 14) & 1u) ? eaExt((op >> 8) & 0x3Fu) : 0u));
            return 1u;
        }
        if ((op & 0xFE4000u) == 0x080000u) return static_cast<uint8_t>(1u + eaExt((op >> 8) & 0x3Fu));
        if (op == 0x000203u || op == 0x000202u) return 2u;
        const uint8_t pfx = static_cast<uint8_t>((op >> 16) & 0xFu);
        switch (pfx) {
            case 0x1:
                if ((op & 0xFFFFF0u) == 0x0140C0u || (op & 0xFFFFC0u) == 0x0141C0u || (op & 0xFF8080u) == 0x018080u) return 2u;
                return 1u;
            case 0x4:
                if ((op & 0xFFFFE0u) == 0x044040u || (op & 0xFFC000u) == 0x048000u) return 2u;
                return 1u;
            case 0x5:
                if ((op & 0xFF40A0u) == 0x054020u) return static_cast<uint8_t>(1u + eaExt((op >> 8) & 0x3Fu));
                return 1u;
            case 0x6:
                if ((op & 0xFF00E0u) == 0x060080u || (op & 0xFFC0EFu) == 0x06C000u) return 2u;
                if ((op & 0xFF80AFu) == 0x060000u) return static_cast<uint8_t>(2u + (((op & 0x004000u) != 0u) ? eaExt((op >> 8) & 0x3Fu) : 0u));
                return 1u;
            case 0x7:
                if ((op & 0xFF4080u) == 0x074000u || (op & 0xFF40C0u) == 0x074080u) return static_cast<uint8_t>(1u + eaExt((op >> 8) & 0x3Fu));
                return 1u;
            case 0x8: case 0x9:
                if ((op & 0xFE4080u) == 0x084080u || (op & 0xFE40C0u) == 0x084040u) return static_cast<uint8_t>(1u + eaExt((op >> 8) & 0x3Fu));
                return 1u;
            case 0xA: case 0xB:
                if ((op & 0xFEF880u) == 0x0A7080u || (op & 0xFEC0C0u) == 0x0AC000u ||
                    (op & 0xFEC080u) == 0x0A8080u || (op & 0xFEC080u) == 0x0A0080u) return 2u;
                if ((op & 0xFEC080u) == 0x0A4080u) return static_cast<uint8_t>(2u + eaExt((op >> 8) & 0x3Fu));
                if ((op & 0xFFC0FFu) == 0x0AC080u || (op & 0xFFC0FFu) == 0x0BC080u ||
                    (op & 0xFFC0F0u) == 0x0AC0A0u || (op & 0xFFC0F0u) == 0x0BC0A0u ||
                    (op & 0xFEC080u) == 0x0A4000u) return static_cast<uint8_t>(1u + eaExt((op >> 8) & 0x3Fu));
                return 1u;
            case 0xC:
                if ((op & 0xFFC0C0u) == 0x0CC080u || (op & 0xFFC080u) == 0x0CC000u) return 2u;
                if ((op & 0xFFC000u) == 0x0C8000u) return static_cast<uint8_t>(2u + ((((op >> 7) & 1u) == 0u) ? eaExt((op >> 8) & 0x3Fu) : 0u));
                return 1u;
            case 0xD:
                if ((op & 0xFFFFF0u) == 0x0D1040u || op == 0x0D10C0u || op == 0x0D1080u || (op & 0xFFFFF0u) == 0x0D1000u ||
                    (op & 0xFFC0C0u) == 0x0DC080u || (op & 0xFFC080u) == 0x0DC000u) return 2u;
                if ((op & 0xFFC000u) == 0x0D8000u) return static_cast<uint8_t>(2u + ((((op >> 7) & 1u) == 0u) ? eaExt((op >> 8) & 0x3Fu) : 0u));
                return 1u;
            default:
                return 1u;
        }
    };

    bool hasDynamicLa = false;
    bool hasDynamicSsh = false;
    auto recordLoop = [&](uint32_t endAddr, uint32_t startPc) noexcept {
        isLoopEnd[endAddr] = 1;
        const uint32_t checkPc = (endAddr + 1u) & (kMemSize - 1u);
        if (!isLoopCheckPc[checkPc]) {
            isLoopCheckPc[checkPc] = 1;
            loopStartHint[checkPc] = (startPc < kScanMax) ? static_cast<uint16_t>(startPc) : 0xFFFFu;
        } else if (loopStartHint[checkPc] != startPc) {
            loopStartHint[checkPc] = 0xFFFFu;
        }
    };

    for (uint32_t a = 0; a < kScanMax; ++a) {
        if (pCache[a].kind == DecKind::Uncompiled ||
            (pCache[a].kind == DecKind::FrameSyncBrclr && pMem[(a + 1u) & (kMemSize - 1u)] != 0u)) {
            decodeSlot(a);
        }
        uint32_t op = pMem[a];
        const uint8_t len = opcodeWordLen(op);
        wordLen[a] = len;
        if (op < 0x100000u && ((op & 0x3Fu) == REG_LA || (op & 0x3Fu) == REG_SSH)) {
            if ((op & 0xFF40A0u) == 0x054020u || (op & 0xFF40A0u) == 0x050020u ||
                (op & 0xFF00E0u) == 0x0500A0u || (op & 0xFF40E0u) == 0x0440A0u ||
                (op & 0xFF40C0u) == 0x074080u || (op & 0xFF40C0u) == 0x070080u) {
                if ((op & 0x3Fu) == REG_LA) hasDynamicLa = true;
                if ((op & 0x3Fu) == REG_SSH) hasDynamicSsh = true;
            }
        }
        // Mark DO / DO FOREVER / DOR loop end addresses and (endAddr + 1) loop-check PCs
        if (op == 0x000203u || (op & 0xFF00F0u) == 0x060080u || (op & 0xFFC0FFu) == 0x06C000u) {
            uint32_t endAddr = pMem[(a + 1) & (kMemSize - 1)] & (kMemSize - 1);
            recordLoop(endAddr, (a + len) & (kMemSize - 1));
            isRepBody[(a + 1) & (kMemSize - 1)] = 1;
        } else if (op == 0x000202u || (op & 0xFF00F0u) == 0x060090u || (op & 0xFFC0FFu) == 0x06C010u) {
            int32_t rel = signExt24(pMem[(a + 1) & (kMemSize - 1)]);
            uint32_t endAddr = static_cast<uint32_t>(static_cast<int32_t>(a) + rel) & (kMemSize - 1);
            recordLoop(endAddr, (a + len) & (kMemSize - 1));
            isRepBody[(a + 1) & (kMemSize - 1)] = 1;
        } else if ((op & 0xFF80AFu) == 0x060000u) {
            const bool isRel = ((op >> 4) & 1u) != 0;
            const bool hasEaExt = ((op & 0x004000u) != 0) && (((op >> 11) & 7u) == 6u);
            const uint32_t wIdx = (a + (hasEaExt ? 2u : 1u)) & (kMemSize - 1);
            uint32_t w = pMem[wIdx];
            uint32_t endAddr = isRel ? (static_cast<uint32_t>(static_cast<int32_t>(a) + signExt24(w)) & (kMemSize - 1))
                                     : (w & (kMemSize - 1));
            recordLoop(endAddr, (a + len) & (kMemSize - 1));
            isRepBody[(a + 1) & (kMemSize - 1)] = 1;
            if (hasEaExt) isRepBody[wIdx] = 1;
        } else if ((op & 0xFF00F0u) == 0x0600A0u || (op & 0xFFC0FFu) == 0x06C020u) {
            isRepBody[(a + 1) & (kMemSize - 1)] = 1;
        }
    }

    auto touchesCtrlReg = [](const DecodedOp& d) noexcept -> bool {
        switch (d.kind) {
            case DecKind::ParPm4Single: case DecKind::ParPm2Imm:
            case DecKind::MovecImm: case DecKind::MovecAa: case DecKind::MovepReg:
                return d.a > REG_M7;
            case DecKind::ParPm2Reg:
                return d.a > REG_M7 || d.b > REG_M7;
            case DecKind::MoveRnDisp: case DecKind::MoveLongDisp:
                return d.b > REG_M7;
            case DecKind::AndiOri:
                return d.b <= 1u;
            default:
                return false;
        }
    };
    auto isStraightLine = [](const DecodedOp& d) noexcept -> bool {
        switch (d.kind) {
            case DecKind::ParNone: case DecKind::ParPm4Single: case DecKind::ParPm8Dual:
            case DecKind::ParPm1: case DecKind::ParPm2Reg: case DecKind::ParPm2Imm:
            case DecKind::ParPm2Ea: case DecKind::ParIfcc: case DecKind::ParLMove:
            case DecKind::ParPm0: case DecKind::Nop: case DecKind::LuaOff7:
            case DecKind::MulShift: case DecKind::MoveRnDisp: case DecKind::MoveLongDisp:
            case DecKind::Tcc: case DecKind::AslAsrImm: case DecKind::Normf:
            case DecKind::Mpyi: case DecKind::DmacMulti: case DecKind::Extractu:
            case DecKind::Clb: case DecKind::MovecImm: case DecKind::MovecAa:
            case DecKind::MovepReg: case DecKind::ImmAlu: case DecKind::AndiOri:
            case DecKind::BitOpConstAddr: case DecKind::BitOpEa: case DecKind::MovepImmPp:
            case DecKind::Div:
                return true;
            default:
                return false;
        }
    };
    auto ccReadMask = [](uint8_t cc) noexcept -> uint8_t {
        switch (cc & 0xFu) {
            case 0x0: case 0x8: return 0x4u; // CC, CS -> C
            case 0x6: case 0xE: return 0x0u; // LC, LS -> sticky L (always maintained)
            case 0x4: case 0xC: case 0x5: case 0xD: return 0x3u; // NN, NR, EC, ES -> NZV | EU
            default: return 0x1u; // EQ, NE, PL, MI, GE, LT, GT, LE -> NZV
        }
    };
    auto ccrReadMask = [&](const DecodedOp& d) noexcept -> uint8_t {
        if (touchesCtrlReg(d)) return 0x7u;
        if (d.aluKind == AluKind::Generic) return 0x7u;
        switch (d.kind) {
            case DecKind::ParIfcc: case DecKind::Tcc:
            case DecKind::Jcc12:   case DecKind::BccShort: case DecKind::BccLong:
                return ccReadMask(d.a);
            case DecKind::Div:
                return 0x4u; // DIV reads SR_C
            case DecKind::JsrEa:
                return (((d.a >> 3) & 7u) == 6u) ? 0x0u : 0x7u;
            case DecKind::NonParFallback: case DecKind::ParGeneric: case DecKind::Uncompiled:
                return 0x7u;
            default:
                return 0x0u;
        }
    };
    // Unconditional CCR overwrite mask: bit0=NZV, bit1=EU, bit2=C
    auto ccrKillMask = [&](const DecodedOp& d) noexcept -> uint8_t {
        if (touchesCtrlReg(d)) return 0x0u;
        if (d.kind == DecKind::MulShift || d.kind == DecKind::Mpyi || d.kind == DecKind::DmacMulti) return 0x3u;
        if (d.kind == DecKind::Clb) return 0x1u;
        if (d.kind == DecKind::ImmAlu) {
            if (d.a == 0u || d.a == 4u || d.a == 5u) return 0x7u;
            if (d.a == 2u || d.a == 3u || d.a == 6u) return 0x1u;
            return 0x0u;
        }
        if (d.kind == DecKind::AslAsrImm || d.kind == DecKind::Normf || d.kind == DecKind::Extractu) return 0x7u;
        if (d.kind == DecKind::Div || d.kind == DecKind::BitOpConstAddr || d.kind == DecKind::BitOpEa) return 0x4u;
        if (d.kind >= DecKind::ParNone && d.kind <= DecKind::ParPm0 && d.kind != DecKind::ParIfcc) {
            switch (d.aluKind) {
                case AluKind::Mpy: case AluKind::Clr: case AluKind::Tst:
                case AluKind::Rnd: case AluKind::AbsNeg: return 0x3u;
                case AluKind::AddSubAcc: case AluKind::AddSubXy: case AluKind::AddSubPair:
                case AluKind::Shift1: case AluKind::Cmpm: return 0x7u;
                case AluKind::LsrLsl1: return 0x5u;
                case AluKind::Maxm: return 0x4u;
                default: return 0x0u;
            }
        }
        return 0x0u;
    };

    // Pass 1: Whole-program backward CFG dataflow fixed-point for 3-bit Dead-CCR liveness
    std::vector<uint8_t> liveIn(kScanMax, 0u);
    std::vector<uint8_t> liveOut(kScanMax, 0u);
    auto shortRelTarget = [&](uint32_t base, uint32_t raw) noexcept -> uint32_t {
        int32_t rel = static_cast<int32_t>(((raw >> 1) & 0x1E0u) | (raw & 0x1Fu));
        if (rel & 0x100) rel |= ~0x1FF;
        return static_cast<uint32_t>(static_cast<int32_t>(base) + rel) & (kMemSize - 1u);
    };
    auto liveAt = [&](uint32_t t) noexcept -> uint8_t {
        if (t >= kScanMax) return 0x7u;
        uint8_t m = liveIn[t];
        if (isLoopCheckPc[t]) {
            if (hasDynamicLa || loopStartHint[t] >= kScanMax) m = 0x7u;
            else m |= liveIn[loopStartHint[t]];
        }
        return m;
    };

    bool changed = true;
    while (changed) {
        changed = false;
        uint8_t rtsLive = hasDynamicSsh ? 0x7u : 0u;
        if (!hasDynamicSsh) {
            for (uint32_t a = 0; a < kScanMax; ++a) {
                const auto k = pCache[a].kind;
                if (k == DecKind::Jsr12 || k == DecKind::JsrEa || k == DecKind::NonParFallback) {
                    rtsLive |= liveAt(a + wordLen[a]);
                }
            }
        }
        for (int idx = static_cast<int>(kScanMax) - 1; idx >= 0; --idx) {
            const uint32_t a = static_cast<uint32_t>(idx);
            const DecodedOp& d = pCache[a];
            const uint32_t next = a + wordLen[a];
            uint8_t out = 0x7u;
            if (isStraightLine(d)) {
                out = liveAt(next);
            } else {
                switch (d.kind) {
                    case DecKind::Jmp12: {
                        const uint32_t tgt = d.raw & 0xFFFu;
                        out = (tgt == a) ? 0x7u : liveAt(tgt);
                        break;
                    }
                    case DecKind::BraShort: {
                        const uint32_t tgt = shortRelTarget(a, d.raw);
                        out = (tgt == a) ? 0x7u : liveAt(tgt);
                        break;
                    }
                    case DecKind::BraLong: {
                        const int32_t rel = signExt24(pMem[(a + 1u) & (kMemSize - 1u)]);
                        const uint32_t tgt = static_cast<uint32_t>(static_cast<int32_t>(a) + rel) & (kMemSize - 1u);
                        out = (tgt == a) ? 0x7u : liveAt(tgt);
                        break;
                    }
                    case DecKind::Jcc12:
                        out = static_cast<uint8_t>(liveAt(next) | liveAt(d.raw & 0xFFFu));
                        break;
                    case DecKind::BccShort:
                        out = static_cast<uint8_t>(liveAt(next) | liveAt(shortRelTarget(a, d.raw)));
                        break;
                    case DecKind::BccLong: {
                        const int32_t rel = signExt24(pMem[(a + 1u) & (kMemSize - 1u)]);
                        out = static_cast<uint8_t>(liveAt(next) | liveAt(static_cast<uint32_t>(static_cast<int32_t>(a) + rel) & (kMemSize - 1u)));
                        break;
                    }
                    case DecKind::DoImm: {
                        const uint32_t endAddr = pMem[(a + 1u) & (kMemSize - 1u)] & (kMemSize - 1u);
                        out = static_cast<uint8_t>(liveAt(next) | liveAt((endAddr + 1u) & (kMemSize - 1u)));
                        break;
                    }
                    case DecKind::Jsr12:
                        out = static_cast<uint8_t>(liveAt(d.raw & 0xFFFu) | liveAt(next));
                        break;
                    case DecKind::JsrEa:
                        if (((d.a >> 3) & 7u) == 6u) {
                            const uint32_t tgt = pMem[(a + 1u) & (kMemSize - 1u)] & (kMemSize - 1u);
                            out = static_cast<uint8_t>(liveAt(tgt) | liveAt(next));
                        }
                        break;
                    case DecKind::Rts:
                        out = rtsLive;
                        break;
                    case DecKind::FrameSyncBrclr:
                        out = 0x7u;
                        break;
                    default:
                        break;
                }
            }
            if (isRepBody[a]) out |= liveIn[a];
            const uint8_t in = static_cast<uint8_t>(ccrReadMask(d) | (out & ~ccrKillMask(d)));
            if (out != liveOut[a] || in != liveIn[a]) {
                liveOut[a] = out;
                liveIn[a] = in;
                changed = true;
            }
        }
    }

    for (uint32_t a = 0; a < kScanMax; ++a) {
        DecodedOp& cur = pCache[a];
        const uint8_t myWrites = (cur.kind == DecKind::ParIfcc) ? (cur.b ? 0x7u : 0x0u)
                               : (cur.aluKind == AluKind::Generic) ? 0x7u
                               : ccrKillMask(cur);
        cur.needCcr = static_cast<uint8_t>(myWrites & liveOut[a]);
        cur.stepPc = 1;
        if (!isLoopEnd[a] && !isRepBody[a] && isStraightLine(cur) && wordLen[a] == 1u && cur.kind != DecKind::Nop) {
            uint8_t step = 1;
            while (step < 8 && (a + step) < kScanMax &&
                   pMem[a + step] == 0x000000u &&
                   !isLoopEnd[a + step] && !isRepBody[a + step]) {
                ++step;
            }
            cur.stepPc = step;
        }
    }

    // Pass 2: Promote hottest straight-line combinations to zero-nested-switch Fast* ops
    for (uint32_t a = 0; a < kScanMax; ++a) {
        DecodedOp& cur = pCache[a];
        if (cur.kind == DecKind::ParPm4Single) {
            if (cur.aluKind == AluKind::Nop) {
                bool isRead = (cur.c & 2u) != 0;
                bool isY    = (cur.c & 4u) != 0;
                if (isRead) cur.kind = isY ? DecKind::FastPm4RdY : DecKind::FastPm4RdX;
                else        cur.kind = isY ? DecKind::FastPm4WrY : DecKind::FastPm4WrX;
            } else if (cur.aluKind == AluKind::Mpy) {
                cur.kind = DecKind::FastPm4Mpy;
            }
        } else if (cur.kind == DecKind::ParPm8Dual) {
            if (cur.aluKind == AluKind::Nop)      cur.kind = DecKind::FastPm8NoAlu;
            else if (cur.aluKind == AluKind::Mpy) cur.kind = DecKind::FastPm8Mpy;
        } else if (cur.kind == DecKind::ParPm2Reg && cur.aluKind == AluKind::Nop) {
            cur.kind = DecKind::FastPm2RegNoAlu;
        } else if (cur.kind == DecKind::ParNone && cur.aluKind == AluKind::Mpy) {
            cur.kind = DecKind::FastAluMpy;
        }
    }

    pCacheAnalyzed = true;
    pHandlersBound = false;
    if (jit_) {
        jit_->compile(*this, isLoopCheckPc.data(), loopStartHint.data());
    }
}

NL3_COLD_ABI const Dsp56362::DecodedOp& Dsp56362::getDecoded(uint32_t addr) {
    uint32_t idx = addr & (kMemSize - 1);
    if (pCache[idx].kind == DecKind::Uncompiled) {
        decodeSlot(idx);
        pHandlersBound = false;
    }
    return pCache[idx];
}

inline void Dsp56362::execAluFast(const DecodedOp& dec, int64_t& aOut, int64_t& bOut, bool& wA, bool& wB) {
    wA = false;
    wB = false;
    switch (dec.aluKind) {
        case AluKind::Nop:
            return;
        case AluKind::Mpy: {
            uint8_t meta = dec.aluMeta;
            int64_t s1 = signExt24(readXyReg((meta >> 4) & 3u));
            int64_t s2 = signExt24(readXyReg((meta >> 6) & 3u));
            int64_t prod = (s1 * s2) << 1;
            if (meta & 2u) prod = -prod;
            int dIdx = meta & 1;
            int64_t res = (meta & 8u) ? ((dIdx == 0 ? a : b) + prod) : prod;
            if (meta & 4u) res = roundAcc56(res, sr);
            int64_t res56 = signExt56(res);
            if (dIdx == 0) { aOut = res56; wA = true; }
            else           { bOut = res56; wB = true; }
            if (dec.needCcr) {
                fastUpdateCcr(res56);
                if (res != res56) sr |= (SR_V | SR_L);
            } else if (res != res56) {
                sr |= SR_L;
            }
            return;
        }
        case AluKind::AddSubAcc: {
            uint8_t meta = dec.aluMeta;
            int dIdx = meta & 1;
            bool isSub = (meta & 2u) != 0;
            bool isCmp = (meta & 8u) != 0;
            int64_t dst = (dIdx == 0) ? a : b;
            int64_t src = (dIdx == 0) ? b : a;
            int64_t res = isSub ? (dst - src) : (dst + src);
            int64_t res56 = signExt56(res);
            if (!isCmp) {
                if (dIdx == 0) { aOut = res56; wA = true; }
                else           { bOut = res56; wB = true; }
            }
            if (dec.needCcr || isCmp) {
                uint64_t uD = static_cast<uint64_t>(dst) & 0x00FFFFFFFFFFFFFFULL;
                uint64_t uS = static_cast<uint64_t>(src) & 0x00FFFFFFFFFFFFFFULL;
                uint64_t uR = isSub ? (uD - uS) : (uD + uS);
                bool carry = isSub ? (uD < uS) : ((uR >> 56) != 0);
                fastUpdateCcr(res56);
                sr &= ~SR_C;
                if (carry) sr |= SR_C;
                if (res != res56) sr |= (SR_V | SR_L);
            } else if (res != res56) {
                sr |= SR_L;
            }
            return;
        }
        case AluKind::AddSubXy: {
            uint8_t meta = dec.aluMeta;
            int dIdx = meta & 1;
            bool isSub = (meta & 2u) != 0;
            bool isCmp = (meta & 8u) != 0;
            int64_t dst = (dIdx == 0) ? a : b;
            int64_t src = int64_t(signExt24(xy[(meta >> 4) & 3u])) << 24;
            int64_t res = isSub ? (dst - src) : (dst + src);
            int64_t res56 = signExt56(res);
            if (!isCmp) {
                if (dIdx == 0) { aOut = res56; wA = true; }
                else           { bOut = res56; wB = true; }
            }
            if (dec.needCcr || isCmp) {
                uint64_t uD = static_cast<uint64_t>(dst) & 0x00FFFFFFFFFFFFFFULL;
                uint64_t uS = static_cast<uint64_t>(src) & 0x00FFFFFFFFFFFFFFULL;
                uint64_t uR = isSub ? (uD - uS) : (uD + uS);
                bool carry = isSub ? (uD < uS) : ((uR >> 56) != 0);
                fastUpdateCcr(res56);
                sr &= ~SR_C;
                if (carry) sr |= SR_C;
                if (res != res56) sr |= (SR_V | SR_L);
            } else if (res != res56) {
                sr |= SR_L;
            }
            return;
        }
        case AluKind::TfrAcc: {
            if ((dec.aluMeta & 1u) == 0) { aOut = b; wA = true; }
            else                         { bOut = a; wB = true; }
            return;
        }
        case AluKind::TfrXy: {
            int64_t s56 = int64_t(signExt24(xy[(dec.aluMeta >> 4) & 3u])) << 24;
            if ((dec.aluMeta & 1u) == 0) { aOut = s56; wA = true; }
            else                         { bOut = s56; wB = true; }
            return;
        }
        case AluKind::Clr: {
            if ((dec.aluMeta & 1u) == 0) { aOut = 0; wA = true; }
            else                         { bOut = 0; wB = true; }
            if (dec.needCcr) sr = (sr & ~(SR_N | SR_E | SR_V)) | (SR_Z | SR_U);
            return;
        }
        case AluKind::Shift1: {
            int dIdx = dec.aluMeta & 1;
            int64_t accD = (dIdx == 0) ? a : b;
            bool isAsl = (dec.aluMeta & 2u) != 0;
            int64_t res56 = isAsl ? signExt56(accD << 1) : (accD >> 1);
            if (dIdx == 0) { aOut = res56; wA = true; }
            else           { bOut = res56; wB = true; }
            if (dec.needCcr) {
                bool carry = isAsl ? (((accD >> 55) & 1) != 0) : ((accD & 1) != 0);
                bool ovf = isAsl ? ((((accD >> 55) ^ (accD >> 54)) & 1) != 0) : false;
                fastUpdateCcr(res56);
                sr &= ~SR_C;
                if (carry) sr |= SR_C;
                if (ovf)   sr |= (SR_V | SR_L);
            } else if (isAsl && ((((accD >> 55) ^ (accD >> 54)) & 1) != 0)) {
                sr |= SR_L;
            }
            return;
        }
        case AluKind::Tst: {
            int64_t accD = ((dec.aluMeta & 1u) == 0) ? a : b;
            fastUpdateCcr(accD);
            return;
        }
        case AluKind::Rnd: {
            int dIdx = dec.aluMeta & 1;
            int64_t accD = (dIdx == 0) ? a : b;
            int64_t res = roundAcc56(accD, sr);
            int64_t res56 = signExt56(res);
            if (dIdx == 0) { aOut = res56; wA = true; }
            else           { bOut = res56; wB = true; }
            fastUpdateCcr(res56);
            if (res != res56) sr |= (SR_V | SR_L);
            return;
        }
        case AluKind::AddSubPair:
        case AluKind::LsrLsl1:
        case AluKind::AbsNeg:
        case AluKind::Cmpm:
        case AluKind::Maxm:
        case AluKind::Generic:
            aOut = a; bOut = b;
            execParallelAlu(dec.aluByte, aOut, bOut, wA, wB, true);
            return;
    }
}

NL3_COLD_ABI void Dsp56362::execDecoded(const DecodedOp& dec) {
    switch (dec.kind) {
        case DecKind::Nop:
            return;
        case DecKind::FastPm4RdX:
        case DecKind::FastPm4WrX:
        case DecKind::FastPm4RdY:
        case DecKind::FastPm4WrY: {
            uint8_t flags = dec.c;
            uint32_t addr = 0;
            bool isImm = false;
            if (flags & 1u) {
                uint8_t eaMode = dec.b;
                if (((eaMode >> 3) & 7u) == 6u) {
                    addr = pMem[pc & (kMemSize - 1)];
                    pc = (pc + 1) & kMask24;
                    isImm = (eaMode & 4u) != 0;
                } else {
                    addr = fastCalcEaNoExt(eaMode);
                }
            } else {
                addr = dec.b;
            }
            if (flags & 2u) {
                fastWriteReg(dec.a, isImm ? addr : ((flags & 4u) ? fastReadY(addr) : fastReadX(addr)));
            } else {
                uint32_t v = fastReadReg(dec.a);
                if (flags & 4u) fastWriteY(addr, v); else fastWriteX(addr, v);
            }
            return;
        }
        case DecKind::FastPm4Mpy: {
            uint8_t meta = dec.aluMeta;
            int64_t s1 = signExt24(xy[(meta >> 4) & 3u]);
            int64_t s2 = signExt24(xy[(meta >> 6) & 3u]);
            int64_t prod = (s1 * s2) << 1;
            if (meta & 2u) prod = -prod;
            int dIdx = meta & 1;
            int64_t res = (meta & 8u) ? ((dIdx == 0 ? a : b) + prod) : prod;
            if (meta & 4u) res = roundAcc56(res, sr);
            int64_t res56 = signExt56(res);
            if (dec.needCcr) {
                fastUpdateCcr(res56);
                if (res != res56) sr |= (SR_V | SR_L);
            } else if (res != res56) {
                sr |= SR_L;
            }
            uint8_t flags = dec.c;
            uint32_t addr = 0;
            bool isImm = false;
            if (flags & 1u) {
                uint8_t eaMode = dec.b;
                if (((eaMode >> 3) & 7u) == 6u) {
                    addr = pMem[pc & (kMemSize - 1)];
                    pc = (pc + 1) & kMask24;
                    isImm = (eaMode & 4u) != 0;
                } else {
                    addr = fastCalcEaNoExt(eaMode);
                }
            } else {
                addr = dec.b;
            }
            uint8_t reg = dec.a;
            if (flags & 2u) {
                fastWriteReg(reg, isImm ? addr : ((flags & 4u) ? fastReadY(addr) : fastReadX(addr)));
                if (dIdx == 0) { if (!(reg == REG_A || reg == REG_A0 || reg == REG_A1 || reg == REG_A2)) a = res56; }
                else           { if (!(reg == REG_B || reg == REG_B0 || reg == REG_B1 || reg == REG_B2)) b = res56; }
            } else {
                uint32_t v = fastReadReg(reg);
                if (flags & 4u) fastWriteY(addr, v); else fastWriteX(addr, v);
                if (dIdx == 0) a = res56; else b = res56;
            }
            return;
        }
        case DecKind::FastPm8NoAlu: {
            uint32_t addr1 = fastCalcEaNoExt(dec.c);
            uint32_t addr2 = fastCalcEaNoExt(dec.d & 0x3Fu);
            bool rx = (dec.d & 0x40u) != 0;
            bool ry = (dec.d & 0x80u) != 0;
            uint32_t v1 = rx ? fastReadX(addr1) : fastReadReg(dec.a);
            uint32_t v2 = ry ? fastReadY(addr2) : fastReadReg(dec.b);
            if (rx) fastWriteReg(dec.a, v1); else fastWriteX(addr1, v1);
            if (ry) fastWriteReg(dec.b, v2); else fastWriteY(addr2, v2);
            return;
        }
        case DecKind::FastPm8Mpy: {
            uint8_t meta = dec.aluMeta;
            int64_t s1 = signExt24(xy[(meta >> 4) & 3u]);
            int64_t s2 = signExt24(xy[(meta >> 6) & 3u]);
            int64_t prod = (s1 * s2) << 1;
            if (meta & 2u) prod = -prod;
            int dIdx = meta & 1;
            int64_t res = (meta & 8u) ? ((dIdx == 0 ? a : b) + prod) : prod;
            if (meta & 4u) res = roundAcc56(res, sr);
            int64_t res56 = signExt56(res);
            if (dec.needCcr) {
                fastUpdateCcr(res56);
                if (res != res56) sr |= (SR_V | SR_L);
            } else if (res != res56) {
                sr |= SR_L;
            }
            uint32_t addr1 = fastCalcEaNoExt(dec.c);
            uint32_t addr2 = fastCalcEaNoExt(dec.d & 0x3Fu);
            bool rx = (dec.d & 0x40u) != 0;
            bool ry = (dec.d & 0x80u) != 0;
            uint8_t r1 = dec.a, r2 = dec.b;
            uint32_t v1 = rx ? fastReadX(addr1) : fastReadReg(r1);
            uint32_t v2 = ry ? fastReadY(addr2) : fastReadReg(r2);
            bool mA = false, mB = false;
            if (rx) { fastWriteReg(r1, v1); if (r1 == REG_A) mA = true; else if (r1 == REG_B) mB = true; }
            else    { fastWriteX(addr1, v1); }
            if (ry) { fastWriteReg(r2, v2); if (r2 == REG_A) mA = true; else if (r2 == REG_B) mB = true; }
            else    { fastWriteY(addr2, v2); }
            if (dIdx == 0) { if (!mA) a = res56; }
            else           { if (!mB) b = res56; }
            return;
        }
        case DecKind::FastPm2RegNoAlu: {
            fastWriteReg(dec.b, fastReadReg(dec.a));
            return;
        }
        case DecKind::FastAluMpy: {
            uint8_t meta = dec.aluMeta;
            int64_t s1 = signExt24(xy[(meta >> 4) & 3u]);
            int64_t s2 = signExt24(xy[(meta >> 6) & 3u]);
            int64_t prod = (s1 * s2) << 1;
            if (meta & 2u) prod = -prod;
            int dIdx = meta & 1;
            int64_t res = (meta & 8u) ? ((dIdx == 0 ? a : b) + prod) : prod;
            if (meta & 4u) res = roundAcc56(res, sr);
            int64_t res56 = signExt56(res);
            if (dIdx == 0) a = res56; else b = res56;
            if (dec.needCcr) {
                fastUpdateCcr(res56);
                if (res != res56) sr |= (SR_V | SR_L);
            } else if (res != res56) {
                sr |= SR_L;
            }
            return;
        }
        case DecKind::ParNone: {
            int64_t aOut = a, bOut = b;
            bool wA = false, wB = false;
            execAluFast(dec, aOut, bOut, wA, wB);
            if (wA) a = aOut;
            if (wB) b = bOut;
            return;
        }
        case DecKind::ParPm4Single: {
            int64_t aOut = a, bOut = b;
            bool wA = false, wB = false;
            execAluFast(dec, aOut, bOut, wA, wB);
            uint8_t flags = dec.c;
            uint32_t addr = 0;
            bool isImm = false;
            if (flags & 1u) {
                uint8_t eaMode = dec.b;
                if (((eaMode >> 3) & 7u) == 6u) {
                    uint32_t extW = pMem[pc & (kMemSize - 1)];
                    pc = (pc + 1) & kMask24;
                    addr = extW;
                    isImm = (eaMode & 4u) != 0;
                } else {
                    addr = fastCalcEaNoExt(eaMode);
                }
            } else {
                addr = dec.b;
            }
            uint8_t reg = dec.a;
            if (flags & 2u) { // Read
                uint32_t v = isImm ? addr : ((flags & 4u) ? fastReadY(addr) : fastReadX(addr));
                fastWriteReg(reg, v);
                if (wA && !(reg == REG_A || reg == REG_A0 || reg == REG_A1 || reg == REG_A2)) a = aOut;
                if (wB && !(reg == REG_B || reg == REG_B0 || reg == REG_B1 || reg == REG_B2)) b = bOut;
            } else { // Write
                uint32_t v = fastReadReg(reg);
                if (flags & 4u) fastWriteY(addr, v); else fastWriteX(addr, v);
                if (wA) a = aOut;
                if (wB) b = bOut;
            }
            return;
        }
        case DecKind::ParPm8Dual: {
            int64_t aOut = a, bOut = b;
            bool wA = false, wB = false;
            execAluFast(dec, aOut, bOut, wA, wB);
            uint32_t addr1 = fastCalcEaNoExt(dec.c);
            uint32_t addr2 = fastCalcEaNoExt(dec.d & 0x3Fu);
            bool rx = (dec.d & 0x40u) != 0;
            bool ry = (dec.d & 0x80u) != 0;
            uint8_t r1 = dec.a;
            uint8_t r2 = dec.b;
            uint32_t v1 = rx ? fastReadX(addr1) : fastReadReg(r1);
            uint32_t v2 = ry ? fastReadY(addr2) : fastReadReg(r2);
            bool mA = false, mB = false;
            if (rx) {
                fastWriteReg(r1, v1);
                if (r1 == REG_A) mA = true; else if (r1 == REG_B) mB = true;
            } else {
                fastWriteX(addr1, v1);
            }
            if (ry) {
                fastWriteReg(r2, v2);
                if (r2 == REG_A) mA = true; else if (r2 == REG_B) mB = true;
            } else {
                fastWriteY(addr2, v2);
            }
            if (wA && !mA) a = aOut;
            if (wB && !mB) b = bOut;
            return;
        }
        case DecKind::ParPm2Reg: {
            int64_t aOut = a, bOut = b;
            bool wA = false, wB = false;
            execAluFast(dec, aOut, bOut, wA, wB);
            uint32_t v = fastReadReg(dec.a);
            uint8_t dst = dec.b;
            fastWriteReg(dst, v);
            if (wA && !(dst == REG_A || dst == REG_A0 || dst == REG_A1 || dst == REG_A2)) a = aOut;
            if (wB && !(dst == REG_B || dst == REG_B0 || dst == REG_B1 || dst == REG_B2)) b = bOut;
            return;
        }
        case DecKind::ParPm2Imm: {
            int64_t aOut = a, bOut = b;
            bool wA = false, wB = false;
            execAluFast(dec, aOut, bOut, wA, wB);
            uint8_t dst = dec.a;
            bool isFracDst = (dst >= REG_X0 && dst <= REG_Y1) || dst == REG_A || dst == REG_B;
            uint32_t val = isFracDst ? (uint32_t(dec.b) << 16) : uint32_t(dec.b);
            fastWriteReg(dst, val);
            if (wA && !(dst == REG_A || dst == REG_A0 || dst == REG_A1 || dst == REG_A2)) a = aOut;
            if (wB && !(dst == REG_B || dst == REG_B0 || dst == REG_B1 || dst == REG_B2)) b = bOut;
            return;
        }
        case DecKind::ParPm2Ea: {
            int64_t aOut = a, bOut = b;
            bool wA = false, wB = false;
            execAluFast(dec, aOut, bOut, wA, wB);
            (void)fastCalcEaNoExt(dec.a);
            if (wA) a = aOut;
            if (wB) b = bOut;
            return;
        }
        case DecKind::ParIfcc: {
            if (evalCond(dec.a)) {
                int64_t aOut = a, bOut = b;
                bool wA = false, wB = false;
                uint32_t savedSr = sr;
                execAluFast(dec, aOut, bOut, wA, wB);
                if (!dec.b) sr = savedSr; // IFcc (without .U) does NOT alter CCR!
                if (wA) a = aOut;
                if (wB) b = bOut;
            }
            return;
        }
        case DecKind::ParLMove: {
            int64_t aOut = a, bOut = b;
            bool wA = false, wB = false;
            execAluFast(dec, aOut, bOut, wA, wB);
            uint32_t addr = 0;
            if (dec.c & 1u) {
                uint8_t eaMode = dec.b;
                if (((eaMode >> 3) & 7u) == 6u) {
                    addr = pMem[pc & (kMemSize - 1)];
                    pc = (pc + 1) & kMask24;
                } else {
                    addr = fastCalcEaNoExt(eaMode);
                }
            } else {
                addr = dec.b;
            }
            bool mA = false, mB = false;
            if (dec.c & 2u) { // Read L:
                uint32_t vx = fastReadX(addr);
                uint32_t vy = fastReadY(addr);
                switch (dec.a) {
                    case 0: a = signExt56((a & 0xFF000000000000LL) | (int64_t(vx) << 24) | int64_t(vy)); mA = true; break;
                    case 1: b = signExt56((b & 0xFF000000000000LL) | (int64_t(vx) << 24) | int64_t(vy)); mB = true; break;
                    case 2: x1 = vx; x0 = vy; break;
                    case 3: y1 = vx; y0 = vy; break;
                    case 4: a = signExt56((int64_t(signExt24(vx)) << 24) | int64_t(vy)); mA = true; break;
                    case 5: b = signExt56((int64_t(signExt24(vx)) << 24) | int64_t(vy)); mB = true; break;
                    case 6: a = int64_t(signExt24(vx)) << 24; b = int64_t(signExt24(vy)) << 24; mA = mB = true; break;
                    case 7: b = int64_t(signExt24(vx)) << 24; a = int64_t(signExt24(vy)) << 24; mA = mB = true; break;
                }
            } else { // Write L:
                uint32_t vx = 0, vy = 0;
                switch (dec.a) {
                    case 0: vx = static_cast<uint32_t>((a >> 24) & kMask24); vy = static_cast<uint32_t>(a & kMask24); break;
                    case 1: vx = static_cast<uint32_t>((b >> 24) & kMask24); vy = static_cast<uint32_t>(b & kMask24); break;
                    case 2: vx = x1; vy = x0; break;
                    case 3: vx = y1; vy = y0; break;
                    case 4: fastReadAcc48Limited(a, vx, vy); break;
                    case 5: fastReadAcc48Limited(b, vx, vy); break;
                    case 6: vx = fastReadAccLimited(a); vy = fastReadAccLimited(b); break;
                    case 7: vx = fastReadAccLimited(b); vy = fastReadAccLimited(a); break;
                }
                fastWriteX(addr, vx);
                fastWriteY(addr, vy);
            }
            if (wA && !mA) a = aOut;
            if (wB && !mB) b = bOut;
            return;
        }
        case DecKind::LuaOff7: {
            int32_t off7 = static_cast<int32_t>(dec.c);
            if (off7 & 0x40) off7 -= 128;
            uint8_t rn = dec.a;
            uint32_t res = 0;
            uint32_t mod = m[rn];
            if (mod == 0xFFFFFFu || mod == 0x00FFFFu) {
                res = static_cast<uint32_t>(r[rn] + off7) & kMask24;
            } else {
                uint32_t saved = r[rn];
                updateAddrReg(rn, off7);
                res = r[rn];
                r[rn] = saved;
            }
            if (dec.b & 8u) n[dec.b & 7u] = res;
            else            r[dec.b & 7u] = res;
            return;
        }
        case DecKind::MulShift: {
            uint8_t shift = dec.a;
            int64_t sVal = signExt24(readXyReg(dec.b));
            int64_t prod = (shift <= 24) ? (sVal << (24 - shift)) : (sVal >> (shift - 24));
            if (dec.c & 4u) prod = -prod;
            int dIdx = (dec.c >> 3) & 1;
            uint8_t kind = dec.c & 3u;
            int64_t res = (kind >= 2) ? ((dIdx == 0 ? a : b) + prod) : prod;
            if (kind == 1 || kind == 3) res = roundAcc56(res, sr);
            int64_t res56 = signExt56(res);
            if (dIdx == 0) a = res56; else b = res56;
            fastUpdateCcr(res56);
            if (res != res56) sr |= (SR_V | SR_L);
            return;
        }
        case DecKind::MoveRnDisp: {
            int32_t off7 = static_cast<int32_t>(dec.c);
            if (off7 & 0x40) off7 -= 128;
            uint8_t rn = dec.a;
            uint32_t addr = 0;
            uint32_t mod = m[rn];
            if (mod == 0xFFFFFFu || mod == 0x00FFFFu) {
                addr = static_cast<uint32_t>(r[rn] + off7) & kMask24;
            } else {
                uint32_t saved = r[rn];
                updateAddrReg(rn, off7);
                addr = r[rn];
                r[rn] = saved;
            }
            if (dec.d & 1u) {
                fastWriteReg(dec.b, (dec.d & 2u) ? fastReadY(addr) : fastReadX(addr));
            } else {
                uint32_t v = fastReadReg(dec.b);
                if (dec.d & 2u) fastWriteY(addr, v); else fastWriteX(addr, v);
            }
            return;
        }
        case DecKind::Tcc: {
            if (evalCond(dec.a)) {
                if ((dec.c & 2u) == 0) {
                    uint8_t s1 = kTccPairs[dec.b][0];
                    uint8_t d1 = kTccPairs[dec.b][1];
                    if (s1 && d1) {
                        if (s1 == REG_A && d1 == REG_B) b = a;
                        else if (s1 == REG_B && d1 == REG_A) a = b;
                        else fastWriteReg(d1, fastReadReg(s1));
                    }
                }
                if (dec.c != 0) {
                    uint8_t sR = static_cast<uint8_t>((dec.raw >> 8) & 7u);
                    uint8_t dR = static_cast<uint8_t>(dec.raw & 7u);
                    r[dR] = r[sR];
                }
            }
            return;
        }
        case DecKind::AslAsrImm: {
            uint8_t sh = dec.a;
            bool isRight = (dec.b & 1u) == 0; // 0x0C1Cxx (bit8=0) = ASR, 0x0C1Dxx (bit8=1) = ASL!
            int sIdx = (dec.b >> 1) & 1;
            int dIdx = (dec.b >> 2) & 1;
            int64_t val = (sIdx == 0) ? a : b;
            int64_t res = val;
            bool carry = false;
            bool ovf = false;
            if (sh > 0) {
                if (!isRight) {
                    if (sh >= 56) { carry = (sh == 56) ? ((val & 1LL) != 0) : false; ovf = (val != 0); res = 0; }
                    else {
                        carry = ((val >> (56 - sh)) & 1LL) != 0;
                        int64_t signBits = val >> (55 - sh);
                        ovf = (signBits != 0 && signBits != -1);
                        res = signExt56(static_cast<int64_t>(static_cast<uint64_t>(val) << sh));
                    }
                } else {
                    if (sh >= 56) { carry = (val < 0); res = (val < 0) ? -1LL : 0LL; }
                    else { carry = ((val >> (sh - 1)) & 1LL) != 0; res = val >> sh; }
                }
            }
            if (dIdx == 0) a = res; else b = res;
            fastUpdateCcr(res);
            sr &= ~SR_C;
            if (carry) sr |= SR_C;
            if (ovf)   sr |= (SR_V | SR_L);
            return;
        }
        case DecKind::Normf: {
            int32_t cnt = signExt24(fastReadReg(dec.a));
            int dIdx = dec.b;
            int64_t val = (dIdx == 0) ? a : b;
            int64_t res = val;
            bool ovf = false, carry = false;
            if (cnt < 0) {
                uint32_t sh = static_cast<uint32_t>(-cnt);
                if (sh >= 56) { carry = (sh == 56) ? ((val & 1LL) != 0) : false; ovf = (val != 0); res = 0; }
                else {
                    carry = ((val >> (56 - sh)) & 1LL) != 0;
                    int64_t signBits = val >> (55 - sh);
                    ovf = (signBits != 0 && signBits != -1);
                    res = signExt56(static_cast<int64_t>(static_cast<uint64_t>(val) << sh));
                }
            } else if (cnt > 0) {
                uint32_t sh = static_cast<uint32_t>(cnt);
                if (sh >= 56) { carry = (val < 0); res = (val < 0) ? -1LL : 0LL; }
                else { carry = ((val >> (sh - 1)) & 1LL) != 0; res = val >> sh; }
            }
            if (dIdx == 0) a = res; else b = res;
            fastUpdateCcr(res);
            sr &= ~SR_C;
            if (carry) sr |= SR_C;
            if (ovf)   sr |= (SR_V | SR_L);
            return;
        }
        case DecKind::ParPm0:
            execParallel(dec.raw, 0);
            return;
        case DecKind::ParPm1:
        case DecKind::ParGeneric:
            execParallel(dec.raw, dec.a);
            return;
        case DecKind::Rts: {
            uint32_t retPc, dummy;
            popStack(retPc, dummy);
            pc = retPc;
            return;
        }
        case DecKind::Jmp12:
            pc = dec.raw & 0xFFFu;
            return;
        case DecKind::Jsr12:
            pushStack(pc, sr);
            pc = dec.raw & 0xFFFu;
            return;
        case DecKind::Jcc12:
            if (evalCond(dec.a)) pc = dec.raw & 0xFFFu;
            return;
        case DecKind::BraShort: {
            uint32_t op = dec.raw;
            int32_t rel = static_cast<int32_t>(((op >> 1) & 0x1E0u) | (op & 0x1Fu));
            if (rel & 0x100) rel |= ~0x1FF;
            pc = static_cast<uint32_t>((pc - 1) + rel) & kMask24;
            return;
        }
        case DecKind::BccShort: {
            if (evalCond(dec.a)) {
                uint32_t op = dec.raw;
                int32_t rel = static_cast<int32_t>(((op >> 1) & 0x1E0u) | (op & 0x1Fu));
                if (rel & 0x100) rel |= ~0x1FF;
                pc = static_cast<uint32_t>((pc - 1) + rel) & kMask24;
            }
            return;
        }
        case DecKind::BccLong:
        case DecKind::BraLong:
        case DecKind::MoveLongDisp:
        case DecKind::DoImm:
        case DecKind::Mpyi:
        case DecKind::DmacMulti:
        case DecKind::Extractu:
        case DecKind::Clb:
        case DecKind::MovecImm:
        case DecKind::MovecAa:
        case DecKind::MovepReg:
        case DecKind::ImmAlu:
        case DecKind::AndiOri:
        case DecKind::BitOpConstAddr:
        case DecKind::BitOpEa:
        case DecKind::MovepImmPp:
        case DecKind::FrameSyncBrclr:
        case DecKind::JsrEa:
        case DecKind::Div:
        case DecKind::NonParFallback:
        case DecKind::Uncompiled:
            execNonParallel(dec.raw);
            return;
    }
}

void Dsp56362::execInstruction(uint32_t op, bool /*inFastInt*/) {
    ++totalInsns;
    if (op >= 0x100000u) {
        uint8_t hi = static_cast<uint8_t>((op >> 20) & 0xFu);
        uint8_t mt = (hi <= 4) ? hi : ((hi <= 7) ? 5 : 8);
        execParallel(op, mt);
    } else if ((op & 0xFE4000u) == 0x080000u) {
        execParallel(op, 0);
    } else {
        execNonParallel(op);
    }
}

bool Dsp56362::step() {
    if (hi08.booting) return false;

    if (inRep) {
        const DecodedOp& dec = getDecoded(pc);
        ++totalInsns;
        execDecoded(dec);
        if (lc > 1) {
            --lc;
        } else {
            lc = savedLc;
            inRep = false;
            pc = (pc + 1) & kMask24;
            checkLoopEnd();
        }
        return true;
    }

    uint32_t curPc = pc;
    const DecodedOp& dec = getDecoded(curPc);
    pc = (curPc + dec.stepPc) & kMask24;
    totalInsns += dec.stepPc;
    execDecoded(dec);
    if (!inRep) {
        checkLoopEnd();
    }
    return true;
}

void Dsp56362::runUntilReady(int maxInsns) {
    for (int i = 0; i < maxInsns && !hi08.booting; ++i) {
        if ((hi08.hcr & 0x08u) != 0) {
            // DSP has raised HF2! Stop once it enters the HF0 wait loop (`BRCLR #3, HSR`).
            uint32_t op = readP(pc);
            if (op == 0x0CC303u) break;
        }
        step();
    }
}

void Dsp56362::runOneAudioPair(int maxInsns) {
    if (hi08.booting) return;
    if ((hi08.icr & 0x08u) == 0) return;
    if (!pCacheAnalyzed) analyzeProgramCache();

    audio.rxFrameIdx    = 0;
    audio.txFrameCount  = 0;
    audio.dacFrameCount = 0;
    audio.dacWriteMask  = 0;
    waitingForFrame     = false;
    audio.tfsPulse      = true;

    int executed = 0;
    if (jit_ && jit_->isCompiled() && !inRep && (pc & (kMemSize - 1u)) < Dsp56362JitX64::kJitMaxPc) {
        executed += jit_->run(*this, maxInsns);
        if (waitingForFrame || executed >= maxInsns) {
            totalInsns += 4000u;
            return;
        }
    }

    DecodedOp* __restrict const cache = pCache.data();

#if defined(__clang__) || defined(__GNUC__)
    static void* const kDispatch[] = {
        &&L_Uncompiled,
        &&L_FastPm4RdX,
        &&L_FastPm4WrX,
        &&L_FastPm4RdY,
        &&L_FastPm4WrY,
        &&L_FastPm4Mpy,
        &&L_FastPm8NoAlu,
        &&L_FastPm8Mpy,
        &&L_FastPm2RegNoAlu,
        &&L_FastAluMpy,
        &&L_ParNone,
        &&L_ParPm4Single,
        &&L_ParPm8Dual,
        &&L_ParPm1,
        &&L_ParPm2Reg,
        &&L_ParPm2Imm,
        &&L_ParPm2Ea,
        &&L_ParIfcc,
        &&L_ParLMove,
        &&L_ParGeneric,
        &&L_ParGeneric,
        &&L_Nop,
        &&L_Rts,
        &&L_Jmp12,
        &&L_Jsr12,
        &&L_Jcc12,
        &&L_BraShort,
        &&L_BccShort,
        &&L_NonParFallback,
        &&L_NonParFallback,
        &&L_LuaOff7,
        &&L_MulShift,
        &&L_Tcc,
        &&L_AslAsrImm,
        &&L_Normf,
        &&L_MoveRnDisp,
        &&L_NonParFallback,
        &&L_DoImm,
        &&L_Mpyi,
        &&L_NonParFallback,
        &&L_Extractu,
        &&L_NonParFallback,
        &&L_NonParFallback,
        &&L_NonParFallback,
        &&L_NonParFallback,
        &&L_NonParFallback,
        &&L_NonParFallback,
        &&L_NonParFallback,
        &&L_NonParFallback,
        &&L_NonParFallback,
        &&L_NonParFallback,
        &&L_JsrEa,
        &&L_Div,
        &&L_NonParFallback
    };
    static_assert(sizeof(kDispatch) / sizeof(kDispatch[0]) == static_cast<size_t>(DecKind::NonParFallback) + 1u,
                  "kDispatch must match DecKind");

    // Bind handler pointers whenever cache was reset, modified via writeP, or re-analyzed
    if (__builtin_expect(!pHandlersBound, 0)) {
        for (uint32_t i = 0; i < kMemSize; ++i) {
            cache[i].handler = kDispatch[static_cast<size_t>(cache[i].kind)];
        }
        pHandlersBound = true;
    }

    uint32_t* __restrict const xP = xMem.data();
    uint32_t* __restrict const yP = yMem.data();
    const uint32_t* __restrict const pP = pMem.data();
    uint32_t* __restrict const xyP = xy;
    uint32_t* __restrict const rP  = r.data();
    const uint32_t* __restrict const nP = n.data();
    const uint32_t* __restrict const mP = m.data();

    int64_t  rA  = a;
    int64_t  rB  = b;
    uint32_t rPc = pc & (kMemSize - 1);
    uint32_t rSr = sr;
    uint32_t laPlus1 = (rSr & SR_LF) ? ((la + 1) & (kMemSize - 1)) : 0xFFFFFFFFu;
    uint8_t  linMask = computeLinearMask();
    const DecodedOp* dec = nullptr;

    // Note: in Clang/GCC, force-inlining these lambdas prevents their [&] closure
    // from taking the stack address of rA/rB/rPc/rSr/laPlus1 and spilling them to memory.
#define NL3_INL __attribute__((always_inline))
    auto syncOut = [&]() NL3_INL { a = rA; b = rB; pc = rPc; sr = rSr; };
    auto syncIn  = [&]() NL3_INL {
        rA = a; rB = b; rPc = pc & (kMemSize - 1); rSr = sr;
        laPlus1 = (rSr & SR_LF) ? ((la + 1) & (kMemSize - 1)) : 0xFFFFFFFFu;
        linMask = computeLinearMask();
    };
    auto modStep = [&](uint8_t reg, uint32_t cur, int32_t delta) NL3_INL -> uint32_t {
        const uint32_t mod = mP[reg] & kMask24;
        if (mod != 0u) {
            const uint32_t mVal = mod & 0x7FFFu;
            const uint32_t p2 = (mVal != 0u) ? (1u << (32 - __builtin_clz(mVal))) : 1u;
            const uint32_t base = cur & ~(p2 - 1u);
            const int32_t lo = static_cast<int32_t>(base);
            const int32_t hi = static_cast<int32_t>(base + mVal);
            const int32_t span = static_cast<int32_t>(mVal + 1u);
            int32_t next = static_cast<int32_t>(cur) + delta;
            if (next > hi) next -= span;
            if (next < lo) next += span;
            return static_cast<uint32_t>(next) & kMask24;
        }
        const uint32_t saved = rP[reg];
        rP[reg] = cur;
        updateAddrReg(reg, delta);
        const uint32_t res = rP[reg];
        rP[reg] = saved;
        return res;
    };
    auto fastEaInline = [&](uint8_t eaMode) NL3_INL -> uint32_t {
        uint8_t mode = (eaMode >> 3) & 7u;
        uint8_t reg  = eaMode & 7u;
        uint32_t addr = rP[reg];
        if (__builtin_expect(mode == 4, 0)) return addr;
        if (__builtin_expect((linMask & (1u << reg)) != 0u, 1)) {
            if (__builtin_expect(mode == 3, 1)) { rP[reg] = (addr + 1u) & kMask24; return addr; }
            if (__builtin_expect(mode == 1, 1)) { rP[reg] = (addr + static_cast<uint32_t>(signExt24(nP[reg]))) & kMask24; return addr; }
            if (__builtin_expect(mode == 2, 0)) { rP[reg] = (addr - 1u) & kMask24; return addr; }
            if (__builtin_expect(mode == 0, 0)) { rP[reg] = (addr - static_cast<uint32_t>(signExt24(nP[reg]))) & kMask24; return addr; }
            if (__builtin_expect(mode == 7, 0)) { uint32_t na = (addr - 1u) & kMask24; rP[reg] = na; return na; }
            if (__builtin_expect(mode == 5, 0)) { return (addr + static_cast<uint32_t>(signExt24(nP[reg]))) & kMask24; }
        }
        if (mode == 3) { rP[reg] = modStep(reg, addr, +1); return addr; }
        if (mode == 1) { rP[reg] = modStep(reg, addr, signExt24(nP[reg])); return addr; }
        if (mode == 2) { rP[reg] = modStep(reg, addr, -1); return addr; }
        if (mode == 0) { rP[reg] = modStep(reg, addr, -signExt24(nP[reg])); return addr; }
        if (mode == 7) { const uint32_t na = modStep(reg, addr, -1); rP[reg] = na; return na; }
        if (mode == 5) return modStep(reg, addr, signExt24(nP[reg]));
        return fastCalcEaNoExt(eaMode);
    };
    auto dualEaFast = [&](uint8_t ea1, uint8_t ea2, uint32_t& addr1, uint32_t& addr2) NL3_INL {
        const uint8_t m1 = (ea1 >> 3) & 7u, g1 = ea1 & 7u;
        const uint8_t m2 = (ea2 >> 3) & 7u, g2 = ea2 & 7u;
        const uint8_t mPair = static_cast<uint8_t>((1u << g1) | (1u << g2));
        if (__builtin_expect(((linMask & mPair) == mPair) && m1 <= 4u && m2 <= 4u, 1)) {
            const uint32_t a1 = rP[g1];
            addr1 = a1;
            if (m1 != 4u) {
                const uint32_t d1 = (m1 >= 2u) ? ((m1 == 3u) ? 1u : 0xFFFFFFu)
                                               : static_cast<uint32_t>((m1 == 1u) ? signExt24(nP[g1]) : -signExt24(nP[g1]));
                rP[g1] = (a1 + d1) & kMask24;
            }
            const uint32_t a2 = rP[g2];
            addr2 = a2;
            if (m2 != 4u) {
                const uint32_t d2 = (m2 >= 2u) ? ((m2 == 3u) ? 1u : 0xFFFFFFu)
                                               : static_cast<uint32_t>((m2 == 1u) ? signExt24(nP[g2]) : -signExt24(nP[g2]));
                rP[g2] = (a2 + d2) & kMask24;
            }
            return;
        }
        addr1 = fastEaInline(ea1);
        addr2 = fastEaInline(ea2);
    };
    auto fastRdX = [&](uint32_t addr) NL3_INL -> uint32_t {
        if (__builtin_expect(addr < 0xFFFF80u, 1)) return xP[addr & (kMemSize - 1)];
        return readPeriphX(addr);
    };
    auto fastWrX = [&](uint32_t addr, uint32_t val) NL3_INL {
        val &= kMask24;
        if (__builtin_expect(addr < 0xFFFF80u, 1)) { xP[addr & (kMemSize - 1)] = val; return; }
        writePeriphX(addr, val);
    };
    auto fastRdY = [&](uint32_t addr) NL3_INL -> uint32_t {
        if (__builtin_expect(addr < 0xFFFF80u, 1)) return yP[addr & (kMemSize - 1)];
        return readPeriphX(addr);
    };
    auto fastWrY = [&](uint32_t addr, uint32_t val) NL3_INL {
        val &= kMask24;
        if (__builtin_expect(addr < 0xFFFF80u, 1)) { yP[addr & (kMemSize - 1)] = val; return; }
        writePeriphX(addr, val);
    };
    auto limAcc = [&](int64_t acc) NL3_INL -> uint32_t {
        if (__builtin_expect((rSr & (SR_S0 | SR_S1)) != 0, 0)) {
            if (rSr & SR_S1) acc = static_cast<int64_t>(static_cast<uint64_t>(acc) << 1);
            else             acc >>= 1;
        }
        int64_t ext = acc >> 47;
        if (__builtin_expect(ext != 0 && ext != -1, 0)) {
            rSr |= SR_L;
            return (acc >= 0) ? 0x7FFFFFu : 0x800000u;
        }
        return static_cast<uint32_t>((acc >> 24) & kMask24);
    };
    auto limAcc48 = [&](int64_t acc, uint32_t& hi, uint32_t& lo) NL3_INL {
        if (__builtin_expect((rSr & (SR_S0 | SR_S1)) != 0, 0)) {
            if (rSr & SR_S1) acc = static_cast<int64_t>(static_cast<uint64_t>(acc) << 1);
            else             acc >>= 1;
        }
        int64_t ext = acc >> 47;
        if (__builtin_expect(ext != 0 && ext != -1, 0)) {
            rSr |= SR_L;
            if (acc >= 0) { hi = 0x7FFFFFu; lo = 0xFFFFFFu; }
            else          { hi = 0x800000u; lo = 0x000000u; }
            return;
        }
        hi = static_cast<uint32_t>((acc >> 24) & kMask24);
        lo = static_cast<uint32_t>(acc & kMask24);
    };
    auto fastRdReg = [&](uint8_t idx) NL3_INL -> uint32_t {
        if (idx >= REG_X0 && idx <= REG_Y1) return xyP[idx - REG_X0];
        if (idx >= REG_R0 && idx <= REG_R7) return rP[idx - REG_R0];
        if (idx == REG_A)  return limAcc(rA);
        if (idx == REG_B)  return limAcc(rB);
        if (idx == REG_A1) return static_cast<uint32_t>((rA >> 24) & kMask24);
        if (idx == REG_B1) return static_cast<uint32_t>((rB >> 24) & kMask24);
        if (idx == REG_A0) return static_cast<uint32_t>(rA & kMask24);
        if (idx == REG_B0) return static_cast<uint32_t>(rB & kMask24);
        syncOut(); uint32_t v = readReg(idx); syncIn(); return v;
    };
    auto fastWrReg = [&](uint8_t idx, uint32_t val) NL3_INL {
        val &= kMask24;
        if (idx >= REG_X0 && idx <= REG_Y1) { xyP[idx - REG_X0] = val; return; }
        if (idx >= REG_R0 && idx <= REG_R7) { rP[idx - REG_R0] = val; return; }
        if (idx == REG_A)  { rA = int64_t(signExt24(val)) << 24; return; }
        if (idx == REG_B)  { rB = int64_t(signExt24(val)) << 24; return; }
        if (idx == REG_A1) { rA = signExt56((rA & ~0x0000FFFFFF000000LL) | (int64_t(val) << 24)); return; }
        if (idx == REG_B1) { rB = signExt56((rB & ~0x0000FFFFFF000000LL) | (int64_t(val) << 24)); return; }
        if (idx == REG_A0) { rA = signExt56((rA & ~int64_t(kMask24)) | int64_t(val)); return; }
        if (idx == REG_B0) { rB = signExt56((rB & ~int64_t(kMask24)) | int64_t(val)); return; }
        syncOut(); writeReg(idx, val); syncIn();
    };
    auto fastCcr = [&](int64_t res56) NL3_INL {
        uint32_t s = rSr & ~(SR_N | SR_Z | SR_E | SR_U | SR_V);
        if (res56 == 0) s |= SR_Z;
        if (res56 < 0)  s |= SR_N;
        int64_t v = res56;
        if (__builtin_expect((s & (SR_S0 | SR_S1)) != 0, 0)) v = (s & SR_S1) ? (v << 1) : (v >> 1);
        int64_t ext = v >> 47;
        if (ext != 0 && ext != -1) s |= SR_E;
        if (((v ^ (v << 1)) & (1LL << 47)) == 0) s |= SR_U;
        rSr = s;
    };
    auto evalCondLocal = [&](uint8_t cc) NL3_INL -> bool {
        uint32_t s = rSr;
        switch (cc & 0xFu) {
            case 0x0: return (s & SR_C) == 0;
            case 0x1: return (((s & SR_N) != 0) == ((s & SR_V) != 0));
            case 0x2: return (s & SR_Z) == 0;
            case 0x3: return (s & SR_N) == 0;
            case 0x4: return !((s & SR_Z) || (!(s & SR_U) && !(s & SR_E)));
            case 0x5: return (s & SR_E) == 0;
            case 0x6: return (s & SR_L) == 0;
            case 0x7: return !(s & SR_Z) && (((s & SR_N) != 0) == ((s & SR_V) != 0));
            case 0x8: return (s & SR_C) != 0;
            case 0x9: return (((s & SR_N) != 0) != ((s & SR_V) != 0));
            case 0xA: return (s & SR_Z) != 0;
            case 0xB: return (s & SR_N) != 0;
            case 0xC: return (s & SR_Z) || (!(s & SR_U) && !(s & SR_E));
            case 0xD: return (s & SR_E) != 0;
            case 0xE: return (s & SR_L) != 0;
            default:  return (s & SR_Z) || (((s & SR_N) != 0) != ((s & SR_V) != 0));
        }
    };
    auto evalAluLocal = [&](const DecodedOp* d, int64_t& aOut, int64_t& bOut, bool& wA, bool& wB, bool allowCcr) NL3_INL {
        wA = false; wB = false;
        switch (d->aluKind) {
            case AluKind::Nop: return;
            case AluKind::Mpy: {
                uint8_t meta = d->aluMeta;
                int64_t s1 = signExt24(xyP[(meta >> 4) & 3u]);
                int64_t s2 = signExt24(xyP[(meta >> 6) & 3u]);
                int64_t prod = (s1 * s2) << 1;
                if (meta & 2u) prod = -prod;
                int dIdx = meta & 1;
                int64_t res = (meta & 8u) ? ((dIdx == 0 ? rA : rB) + prod) : prod;
                if (meta & 4u) res = roundAcc56(res, rSr);
                int64_t res56 = signExt56(res);
                if (dIdx == 0) { aOut = res56; wA = true; } else { bOut = res56; wB = true; }
                if (allowCcr && d->needCcr) { fastCcr(res56); if (res != res56) rSr |= (SR_V | SR_L); }
                else if (allowCcr && res != res56) rSr |= SR_L;
                return;
            }
            case AluKind::AddSubAcc: {
                uint8_t meta = d->aluMeta;
                int dIdx = meta & 1;
                bool isSub = (meta & 2u) != 0;
                bool isCmp = (meta & 8u) != 0;
                int64_t dst = (dIdx == 0) ? rA : rB;
                int64_t src = (dIdx == 0) ? rB : rA;
                int64_t res = isSub ? (dst - src) : (dst + src);
                int64_t res56 = signExt56(res);
                if (!isCmp) { if (dIdx == 0) { aOut = res56; wA = true; } else { bOut = res56; wB = true; } }
                if (allowCcr && (d->needCcr || isCmp)) {
                    uint64_t uD = static_cast<uint64_t>(dst) & 0x00FFFFFFFFFFFFFFULL;
                    uint64_t uS = static_cast<uint64_t>(src) & 0x00FFFFFFFFFFFFFFULL;
                    uint64_t uR = isSub ? (uD - uS) : (uD + uS);
                    bool carry = isSub ? (uD < uS) : ((uR >> 56) != 0);
                    fastCcr(res56);
                    rSr &= ~SR_C;
                    if (carry) rSr |= SR_C;
                    if (res != res56) rSr |= (SR_V | SR_L);
                } else if (allowCcr && __builtin_expect(res != res56, 0)) {
                    rSr |= SR_L;
                }
                return;
            }
            case AluKind::AddSubXy: {
                uint8_t meta = d->aluMeta;
                int dIdx = meta & 1;
                bool isSub = (meta & 2u) != 0;
                bool isCmp = (meta & 8u) != 0;
                int64_t dst = (dIdx == 0) ? rA : rB;
                int64_t src = int64_t(signExt24(xyP[(meta >> 4) & 3u])) << 24;
                int64_t res = isSub ? (dst - src) : (dst + src);
                int64_t res56 = signExt56(res);
                if (!isCmp) { if (dIdx == 0) { aOut = res56; wA = true; } else { bOut = res56; wB = true; } }
                if (allowCcr && (d->needCcr || isCmp)) {
                    uint64_t uD = static_cast<uint64_t>(dst) & 0x00FFFFFFFFFFFFFFULL;
                    uint64_t uS = static_cast<uint64_t>(src) & 0x00FFFFFFFFFFFFFFULL;
                    uint64_t uR = isSub ? (uD - uS) : (uD + uS);
                    bool carry = isSub ? (uD < uS) : ((uR >> 56) != 0);
                    fastCcr(res56);
                    rSr &= ~SR_C;
                    if (carry) rSr |= SR_C;
                    if (res != res56) rSr |= (SR_V | SR_L);
                } else if (allowCcr && __builtin_expect(res != res56, 0)) {
                    rSr |= SR_L;
                }
                return;
            }
            case AluKind::TfrAcc:
                if ((d->aluMeta & 1u) == 0) { aOut = rB; wA = true; } else { bOut = rA; wB = true; }
                return;
            case AluKind::TfrXy: {
                int64_t s56 = int64_t(signExt24(xyP[(d->aluMeta >> 4) & 3u])) << 24;
                if ((d->aluMeta & 1u) == 0) { aOut = s56; wA = true; } else { bOut = s56; wB = true; }
                return;
            }
            case AluKind::Clr:
                if ((d->aluMeta & 1u) == 0) { aOut = 0; wA = true; } else { bOut = 0; wB = true; }
                if (allowCcr && d->needCcr) rSr = (rSr & ~(SR_N | SR_E | SR_V)) | (SR_Z | SR_U);
                return;
            case AluKind::Shift1: {
                int dIdx = d->aluMeta & 1;
                int64_t accD = (dIdx == 0) ? rA : rB;
                bool isAsl = (d->aluMeta & 2u) != 0;
                int64_t res56 = isAsl ? signExt56(accD << 1) : (accD >> 1);
                if (dIdx == 0) { aOut = res56; wA = true; } else { bOut = res56; wB = true; }
                if (allowCcr && d->needCcr) {
                    bool carry = isAsl ? (((accD >> 55) & 1) != 0) : ((accD & 1) != 0);
                    bool ovf = isAsl ? ((((accD >> 55) ^ (accD >> 54)) & 1) != 0) : false;
                    fastCcr(res56);
                    rSr &= ~SR_C;
                    if (carry) rSr |= SR_C;
                    if (ovf)   rSr |= (SR_V | SR_L);
                } else if (allowCcr && isAsl && __builtin_expect((((accD >> 55) ^ (accD >> 54)) & 1) != 0, 0)) {
                    rSr |= SR_L;
                }
                return;
            }
            case AluKind::Tst:
                if (allowCcr) fastCcr(((d->aluMeta & 1u) == 0) ? rA : rB);
                return;
            case AluKind::Rnd: {
                int dIdx = d->aluMeta & 1;
                int64_t res = roundAcc56((dIdx == 0) ? rA : rB, rSr);
                int64_t res56 = signExt56(res);
                if (dIdx == 0) { aOut = res56; wA = true; } else { bOut = res56; wB = true; }
                if (allowCcr && d->needCcr) { fastCcr(res56); if (res != res56) rSr |= (SR_V | SR_L); }
                else if (allowCcr && res != res56) rSr |= SR_L;
                return;
            }
            case AluKind::AddSubPair:
            case AluKind::LsrLsl1:
            case AluKind::AbsNeg:
            case AluKind::Cmpm:
            case AluKind::Maxm:
            case AluKind::Generic:
                syncOut();
                aOut = a; bOut = b;
                execParallelAlu(d->aluByte, aOut, bOut, wA, wB, allowCcr);
                rSr = sr;
                return;
        }
    };

#define DISPATCH_NEXT() do { \
    if (__builtin_expect(rPc == laPlus1, 0)) goto L_LOOP_CHECK; \
    dec = &cache[rPc]; \
    rPc = (rPc + dec->stepPc) & (kMemSize - 1); \
    const void* _tgt = dec->handler; \
    __asm__ volatile("" : "+r"(_tgt)); \
    goto *_tgt; \
} while (0)

#define DISPATCH_CHECK_BUDGET() do { \
    executed += 16; \
    if (__builtin_expect(executed >= maxInsns, 0)) goto L_EXIT; \
    DISPATCH_NEXT(); \
} while (0)

    // Kick off first instruction
    rPc &= (kMemSize - 1);
    dec = &cache[rPc];
    rPc = (rPc + dec->stepPc) & (kMemSize - 1);
    goto *(dec->handler);

L_LOOP_CHECK:
    executed += 8;
    if (__builtin_expect(executed >= maxInsns, 0)) goto L_EXIT;
    if (rSr & SR_FV) {
        rPc = stackH[(sp - 1) & 15] & (kMemSize - 1);
    } else if (lc > 1) {
        --lc;
        rPc = stackH[(sp - 1) & 15] & (kMemSize - 1);
    } else {
        uint32_t dummyH, savedSr;
        popStack(dummyH, savedSr);
        popStack(la, lc);
        rSr = (rSr & ~(SR_LF | SR_FV)) | (savedSr & (SR_LF | SR_FV));
        laPlus1 = (rSr & SR_LF) ? ((la + 1) & (kMemSize - 1)) : 0xFFFFFFFFu;
    }
    dec = &cache[rPc];
    rPc = (rPc + dec->stepPc) & (kMemSize - 1);
    goto *(dec->handler);

L_Uncompiled: {
    uint32_t slot = (rPc - dec->stepPc) & (kMemSize - 1);
    decodeSlot(slot);
    cache[slot].handler = kDispatch[static_cast<size_t>(cache[slot].kind)];
    rPc = (slot + cache[slot].stepPc) & (kMemSize - 1);
    goto *(cache[slot].handler);
}

L_Nop:
    DISPATCH_NEXT();

L_FastPm4RdX: {
    uint32_t v;
    if (dec->c & 1u) {
        uint8_t eaMode = dec->b;
        if (((eaMode >> 3) & 7u) == 6u) {
            uint32_t extW = pP[rPc & (kMemSize - 1)];
            rPc = (rPc + 1u) & (kMemSize - 1);
            v = (eaMode & 4u) ? extW : fastRdX(extW);
        } else {
            v = fastRdX(fastEaInline(eaMode));
        }
    } else {
        v = xP[dec->b];
    }
    fastWrReg(dec->a, v);
    DISPATCH_NEXT();
}

L_FastPm4WrX: {
    if (dec->c & 1u) {
        uint8_t eaMode = dec->b;
        uint32_t addr;
        if (((eaMode >> 3) & 7u) == 6u) { addr = pP[rPc & (kMemSize - 1)]; rPc = (rPc + 1u) & (kMemSize - 1); }
        else addr = fastEaInline(eaMode);
        fastWrX(addr, fastRdReg(dec->a));
    } else {
        xP[dec->b] = fastRdReg(dec->a) & kMask24;
    }
    DISPATCH_NEXT();
}

L_FastPm4RdY: {
    uint32_t v;
    if (dec->c & 1u) {
        uint8_t eaMode = dec->b;
        if (((eaMode >> 3) & 7u) == 6u) {
            uint32_t extW = pP[rPc & (kMemSize - 1)];
            rPc = (rPc + 1u) & (kMemSize - 1);
            v = (eaMode & 4u) ? extW : fastRdY(extW);
        } else {
            v = fastRdY(fastEaInline(eaMode));
        }
    } else {
        v = yP[dec->b];
    }
    fastWrReg(dec->a, v);
    DISPATCH_NEXT();
}

L_FastPm4WrY: {
    if (dec->c & 1u) {
        uint8_t eaMode = dec->b;
        uint32_t addr;
        if (((eaMode >> 3) & 7u) == 6u) { addr = pP[rPc & (kMemSize - 1)]; rPc = (rPc + 1u) & (kMemSize - 1); }
        else addr = fastEaInline(eaMode);
        fastWrY(addr, fastRdReg(dec->a));
    } else {
        yP[dec->b] = fastRdReg(dec->a) & kMask24;
    }
    DISPATCH_NEXT();
}

L_FastPm4Mpy: {
    uint8_t meta = dec->aluMeta;
    int64_t s1 = signExt24(xyP[(meta >> 4) & 3u]);
    int64_t s2 = signExt24(xyP[(meta >> 6) & 3u]);
    int64_t prod = (s1 * s2) << 1;
    if (meta & 2u) prod = -prod;
    int dIdx = meta & 1;
    int64_t res = (meta & 8u) ? ((dIdx == 0 ? rA : rB) + prod) : prod;
    if (meta & 4u) res = roundAcc56(res, rSr);
    int64_t res56 = signExt56(res);
    if (dec->needCcr) {
        fastCcr(res56);
        if (res != res56) rSr |= (SR_V | SR_L);
    } else if (__builtin_expect(res != res56, 0)) {
        rSr |= SR_L;
    }
    uint8_t flags = dec->c;
    uint32_t addr;
    bool isImm = false;
    if (flags & 1u) {
        uint8_t eaMode = dec->b;
        if (((eaMode >> 3) & 7u) == 6u) {
            addr = pP[rPc & (kMemSize - 1)];
            rPc = (rPc + 1u) & (kMemSize - 1);
            isImm = (eaMode & 4u) != 0;
        } else {
            addr = fastEaInline(eaMode);
        }
    } else {
        addr = dec->b;
    }
    uint8_t reg = dec->a;
    if (flags & 2u) {
        fastWrReg(reg, isImm ? addr : ((flags & 4u) ? fastRdY(addr) : fastRdX(addr)));
        if (dIdx == 0) { if (!(reg == REG_A || reg == REG_A0 || reg == REG_A1 || reg == REG_A2)) rA = res56; }
        else           { if (!(reg == REG_B || reg == REG_B0 || reg == REG_B1 || reg == REG_B2)) rB = res56; }
    } else {
        uint32_t v = fastRdReg(reg);
        if (flags & 4u) fastWrY(addr, v); else fastWrX(addr, v);
        if (dIdx == 0) rA = res56; else rB = res56;
    }
    DISPATCH_NEXT();
}

L_FastPm8NoAlu: {
    uint32_t addr1 = 0u, addr2 = 0u;
    dualEaFast(dec->c, dec->d & 0x3Fu, addr1, addr2);
    bool rx = (dec->d & 0x40u) != 0;
    bool ry = (dec->d & 0x80u) != 0;
    uint32_t v1 = rx ? fastRdX(addr1) : fastRdReg(dec->a);
    uint32_t v2 = ry ? fastRdY(addr2) : fastRdReg(dec->b);
    if (rx) fastWrReg(dec->a, v1); else fastWrX(addr1, v1);
    if (ry) fastWrReg(dec->b, v2); else fastWrY(addr2, v2);
    DISPATCH_NEXT();
}

L_FastPm8Mpy: {
    uint8_t meta = dec->aluMeta;
    int64_t s1 = signExt24(xyP[(meta >> 4) & 3u]);
    int64_t s2 = signExt24(xyP[(meta >> 6) & 3u]);
    int64_t prod = (s1 * s2) << 1;
    if (meta & 2u) prod = -prod;
    int dIdx = meta & 1;
    int64_t res = (meta & 8u) ? ((dIdx == 0 ? rA : rB) + prod) : prod;
    if (meta & 4u) res = roundAcc56(res, rSr);
    int64_t res56 = signExt56(res);
    if (dec->needCcr) {
        fastCcr(res56);
        if (res != res56) rSr |= (SR_V | SR_L);
    } else if (__builtin_expect(res != res56, 0)) {
        rSr |= SR_L;
    }
    uint32_t addr1 = 0u, addr2 = 0u;
    dualEaFast(dec->c, dec->d & 0x3Fu, addr1, addr2);
    bool rx = (dec->d & 0x40u) != 0;
    bool ry = (dec->d & 0x80u) != 0;
    uint8_t r1 = dec->a, r2 = dec->b;
    uint32_t v1 = rx ? fastRdX(addr1) : fastRdReg(r1);
    uint32_t v2 = ry ? fastRdY(addr2) : fastRdReg(r2);
    bool mA = false, mB = false;
    if (rx) { fastWrReg(r1, v1); if (r1 == REG_A) mA = true; else if (r1 == REG_B) mB = true; }
    else    { fastWrX(addr1, v1); }
    if (ry) { fastWrReg(r2, v2); if (r2 == REG_A) mA = true; else if (r2 == REG_B) mB = true; }
    else    { fastWrY(addr2, v2); }
    if (dIdx == 0) { if (!mA) rA = res56; }
    else           { if (!mB) rB = res56; }
    DISPATCH_NEXT();
}

L_FastPm2RegNoAlu: {
    fastWrReg(dec->b, fastRdReg(dec->a));
    DISPATCH_NEXT();
}

L_FastAluMpy: {
    uint8_t meta = dec->aluMeta;
    int64_t s1 = signExt24(xyP[(meta >> 4) & 3u]);
    int64_t s2 = signExt24(xyP[(meta >> 6) & 3u]);
    int64_t prod = (s1 * s2) << 1;
    if (meta & 2u) prod = -prod;
    int dIdx = meta & 1;
    int64_t res = (meta & 8u) ? ((dIdx == 0 ? rA : rB) + prod) : prod;
    if (meta & 4u) res = roundAcc56(res, rSr);
    int64_t res56 = signExt56(res);
    if (dIdx == 0) rA = res56; else rB = res56;
    if (dec->needCcr) {
        fastCcr(res56);
        if (res != res56) rSr |= (SR_V | SR_L);
    } else if (__builtin_expect(res != res56, 0)) {
        rSr |= SR_L;
    }
    DISPATCH_NEXT();
}

L_LuaOff7: {
    int32_t off7 = static_cast<int32_t>(dec->c);
    if (off7 & 0x40) off7 -= 128;
    uint8_t rn = dec->a;
    uint32_t res = static_cast<uint32_t>(rP[rn] + off7) & kMask24;
    if (__builtin_expect((linMask & (1u << rn)) == 0u, 0))
        res = modStep(rn, rP[rn] & kMask24, off7);
    if (dec->b & 8u) n[dec->b & 7u] = res;
    if ((dec->b & 8u) == 0u) rP[dec->b & 7u] = res;
    DISPATCH_NEXT();
}

L_MulShift: {
    uint8_t shift = dec->a;
    int64_t sVal = signExt24(xyP[dec->b]);
    int64_t prod = (shift <= 24) ? (sVal << (24 - shift)) : (sVal >> (shift - 24));
    if (dec->c & 4u) prod = -prod;
    int dIdx = (dec->c >> 3) & 1;
    uint8_t kind = dec->c & 3u;
    int64_t res = (kind >= 2) ? ((dIdx == 0 ? rA : rB) + prod) : prod;
    if (kind == 1 || kind == 3) res = roundAcc56(res, rSr);
    int64_t res56 = signExt56(res);
    if (dIdx == 0) rA = res56; else rB = res56;
    if (dec->needCcr) {
        fastCcr(res56);
        if (res != res56) rSr |= (SR_V | SR_L);
    } else if (__builtin_expect(res != res56, 0)) {
        rSr |= SR_L;
    }
    DISPATCH_NEXT();
}

L_MoveRnDisp: {
    int32_t off7 = static_cast<int32_t>(dec->c);
    if (off7 & 0x40) off7 -= 128;
    uint8_t rn = dec->a;
    uint32_t addr = static_cast<uint32_t>(rP[rn] + off7) & kMask24;
    if (__builtin_expect((linMask & (1u << rn)) == 0u, 0))
        addr = modStep(rn, rP[rn] & kMask24, off7);
    if (dec->d & 1u) fastWrReg(dec->b, (dec->d & 2u) ? fastRdY(addr) : fastRdX(addr));
    if ((dec->d & 1u) == 0u) {
        uint32_t v = fastRdReg(dec->b);
        if (dec->d & 2u) fastWrY(addr, v);
        if ((dec->d & 2u) == 0u) fastWrX(addr, v);
    }
    DISPATCH_NEXT();
}

L_AslAsrImm: {
    uint8_t sh = dec->a;
    bool isRight = (dec->b & 1u) == 0;
    int sIdx = (dec->b >> 1) & 1;
    int dIdx = (dec->b >> 2) & 1;
    int64_t val = (sIdx == 0) ? rA : rB;
    int64_t res = val;
    if (sh > 0) {
        if (!isRight) {
            res = (sh >= 56) ? 0 : signExt56(val << sh);
        } else {
            res = (sh >= 56) ? ((val < 0) ? -1LL : 0LL) : (val >> sh);
        }
    }
    if (dIdx == 0) rA = res; else rB = res;
    if (dec->needCcr) {
        bool carry = false, ovf = false;
        if (sh > 0) {
            if (!isRight) {
                if (sh >= 56) { carry = (sh == 56) ? ((val & 1LL) != 0) : false; ovf = (val != 0); }
                else {
                    carry = ((val >> (56 - sh)) & 1LL) != 0;
                    int64_t sb = val >> (55 - sh);
                    ovf = (sb != 0 && sb != -1);
                }
            } else {
                carry = (sh >= 56) ? (val < 0) : (((val >> (sh - 1)) & 1LL) != 0);
            }
        }
        fastCcr(res);
        rSr &= ~SR_C;
        if (carry) rSr |= SR_C;
        if (ovf)   rSr |= (SR_V | SR_L);
    } else if (sh > 0 && !isRight) {
        bool ovf = (sh >= 56) ? (val != 0) : ((val >> (55 - sh)) != 0 && (val >> (55 - sh)) != -1);
        if (__builtin_expect(ovf, 0)) rSr |= SR_L;
    }
    DISPATCH_NEXT();
}

L_Rts: {
    uint32_t retPc, dummy;
    popStack(retPc, dummy);
    rPc = retPc & (kMemSize - 1);
    DISPATCH_CHECK_BUDGET();
}

L_Jmp12:
    rPc = dec->raw & 0xFFFu;
    DISPATCH_CHECK_BUDGET();

L_Jsr12:
    pushStack(rPc, rSr);
    rPc = dec->raw & 0xFFFu;
    DISPATCH_CHECK_BUDGET();

L_Jcc12:
    if (evalCondLocal(dec->a)) rPc = dec->raw & 0xFFFu;
    DISPATCH_CHECK_BUDGET();

L_BraShort: {
    uint32_t op = dec->raw;
    int32_t rel = static_cast<int32_t>(((op >> 1) & 0x1E0u) | (op & 0x1Fu));
    if (rel & 0x100) rel |= ~0x1FF;
    rPc = static_cast<uint32_t>((rPc - dec->stepPc) + rel) & (kMemSize - 1);
    DISPATCH_CHECK_BUDGET();
}

L_BccShort: {
    if (evalCondLocal(dec->a)) {
        uint32_t op = dec->raw;
        int32_t rel = static_cast<int32_t>(((op >> 1) & 0x1E0u) | (op & 0x1Fu));
        if (rel & 0x100) rel |= ~0x1FF;
        rPc = static_cast<uint32_t>((rPc - dec->stepPc) + rel) & (kMemSize - 1);
    }
    DISPATCH_CHECK_BUDGET();
}

L_ParNone: {
    int64_t aOut = rA, bOut = rB; bool wA = false, wB = false;
    evalAluLocal(dec, aOut, bOut, wA, wB, true);
    if (wA) rA = aOut; if (wB) rB = bOut;
    DISPATCH_NEXT();
}

L_ParPm4Single: {
    int64_t aOut = rA, bOut = rB; bool wA = false, wB = false;
    evalAluLocal(dec, aOut, bOut, wA, wB, true);
    uint8_t flags = dec->c;
    uint32_t addr; bool isImm = false;
    if (flags & 1u) {
        uint8_t eaMode = dec->b;
        if (((eaMode >> 3) & 7u) == 6u) { addr = pP[rPc & (kMemSize - 1)]; rPc = (rPc + 1u) & (kMemSize - 1); isImm = (eaMode & 4u) != 0; }
        else addr = fastEaInline(eaMode);
    } else addr = dec->b;
    uint8_t reg = dec->a;
    if (flags & 2u) {
        fastWrReg(reg, isImm ? addr : ((flags & 4u) ? fastRdY(addr) : fastRdX(addr)));
        if (wA && !(reg == REG_A || reg == REG_A0 || reg == REG_A1 || reg == REG_A2)) rA = aOut;
        if (wB && !(reg == REG_B || reg == REG_B0 || reg == REG_B1 || reg == REG_B2)) rB = bOut;
    } else {
        uint32_t v = fastRdReg(reg);
        if (flags & 4u) fastWrY(addr, v); else fastWrX(addr, v);
        if (wA) rA = aOut; if (wB) rB = bOut;
    }
    DISPATCH_NEXT();
}

L_ParPm8Dual: {
    int64_t aOut = rA, bOut = rB; bool wA = false, wB = false;
    evalAluLocal(dec, aOut, bOut, wA, wB, true);
    uint32_t addr1 = 0u, addr2 = 0u;
    dualEaFast(dec->c, dec->d & 0x3Fu, addr1, addr2);
    bool rx = (dec->d & 0x40u) != 0, ry = (dec->d & 0x80u) != 0;
    uint8_t r1 = dec->a, r2 = dec->b;
    uint32_t v1 = rx ? fastRdX(addr1) : fastRdReg(r1);
    uint32_t v2 = ry ? fastRdY(addr2) : fastRdReg(r2);
    bool mA = false, mB = false;
    if (rx) { fastWrReg(r1, v1); if (r1 == REG_A) mA = true; else if (r1 == REG_B) mB = true; } else fastWrX(addr1, v1);
    if (ry) { fastWrReg(r2, v2); if (r2 == REG_A) mA = true; else if (r2 == REG_B) mB = true; } else fastWrY(addr2, v2);
    if (wA && !mA) rA = aOut; if (wB && !mB) rB = bOut;
    DISPATCH_NEXT();
}

L_ParPm2Reg: {
    int64_t aOut = rA, bOut = rB; bool wA = false, wB = false;
    evalAluLocal(dec, aOut, bOut, wA, wB, true);
    uint8_t dst = dec->b;
    fastWrReg(dst, fastRdReg(dec->a));
    if (wA && !(dst == REG_A || dst == REG_A0 || dst == REG_A1 || dst == REG_A2)) rA = aOut;
    if (wB && !(dst == REG_B || dst == REG_B0 || dst == REG_B1 || dst == REG_B2)) rB = bOut;
    DISPATCH_NEXT();
}

L_ParPm2Imm: {
    int64_t aOut = rA, bOut = rB; bool wA = false, wB = false;
    evalAluLocal(dec, aOut, bOut, wA, wB, true);
    uint8_t dst = dec->a;
    bool isFracDst = (dst >= REG_X0 && dst <= REG_Y1) || dst == REG_A || dst == REG_B;
    uint32_t val = isFracDst ? (uint32_t(dec->b) << 16) : uint32_t(dec->b);
    fastWrReg(dst, val);
    if (wA && !(dst == REG_A || dst == REG_A0 || dst == REG_A1 || dst == REG_A2)) rA = aOut;
    if (wB && !(dst == REG_B || dst == REG_B0 || dst == REG_B1 || dst == REG_B2)) rB = bOut;
    DISPATCH_NEXT();
}

L_ParPm2Ea: {
    int64_t aOut = rA, bOut = rB; bool wA = false, wB = false;
    evalAluLocal(dec, aOut, bOut, wA, wB, true);
    (void)fastEaInline(dec->a);
    if (wA) rA = aOut; if (wB) rB = bOut;
    DISPATCH_NEXT();
}

L_ParIfcc: {
    if (evalCondLocal(dec->a)) {
        int64_t aOut = rA, bOut = rB; bool wA = false, wB = false;
        evalAluLocal(dec, aOut, bOut, wA, wB, dec->b != 0);
        if (wA) rA = aOut; if (wB) rB = bOut;
    }
    DISPATCH_NEXT();
}

L_ParLMove: {
    int64_t aOut = rA, bOut = rB; bool wA = false, wB = false;
    evalAluLocal(dec, aOut, bOut, wA, wB, true);
    uint32_t addr;
    if (dec->c & 1u) {
        uint8_t eaMode = dec->b;
        if (((eaMode >> 3) & 7u) == 6u) { addr = pP[rPc & (kMemSize - 1)]; rPc = (rPc + 1u) & (kMemSize - 1); }
        else addr = fastEaInline(eaMode);
    } else addr = dec->b;
    bool mA = false, mB = false;
    if (dec->c & 2u) {
        uint32_t vx = fastRdX(addr), vy = fastRdY(addr);
        switch (dec->a) {
            case 0: rA = signExt56((rA & 0xFF000000000000LL) | (int64_t(vx) << 24) | int64_t(vy)); mA = true; break;
            case 1: rB = signExt56((rB & 0xFF000000000000LL) | (int64_t(vx) << 24) | int64_t(vy)); mB = true; break;
            case 2: xyP[1] = vx; xyP[0] = vy; break;
            case 3: xyP[3] = vx; xyP[2] = vy; break;
            case 4: rA = signExt56((int64_t(signExt24(vx)) << 24) | int64_t(vy)); mA = true; break;
            case 5: rB = signExt56((int64_t(signExt24(vx)) << 24) | int64_t(vy)); mB = true; break;
            case 6: rA = int64_t(signExt24(vx)) << 24; rB = int64_t(signExt24(vy)) << 24; mA = mB = true; break;
            case 7: rB = int64_t(signExt24(vx)) << 24; rA = int64_t(signExt24(vy)) << 24; mA = mB = true; break;
        }
    } else {
        uint32_t vx = 0, vy = 0;
        switch (dec->a) {
            case 0: vx = static_cast<uint32_t>((rA >> 24) & kMask24); vy = static_cast<uint32_t>(rA & kMask24); break;
            case 1: vx = static_cast<uint32_t>((rB >> 24) & kMask24); vy = static_cast<uint32_t>(rB & kMask24); break;
            case 2: vx = xyP[1]; vy = xyP[0]; break;
            case 3: vx = xyP[3]; vy = xyP[2]; break;
            case 4: limAcc48(rA, vx, vy); break;
            case 5: limAcc48(rB, vx, vy); break;
            case 6: vx = limAcc(rA); vy = limAcc(rB); break;
            case 7: vx = limAcc(rB); vy = limAcc(rA); break;
        }
        fastWrX(addr, vx); fastWrY(addr, vy);
    }
    if (wA && !mA) rA = aOut; if (wB && !mB) rB = bOut;
    DISPATCH_NEXT();
}

L_Tcc: {
    if (evalCondLocal(dec->a)) {
        if ((dec->c & 2u) == 0) {
            uint8_t s1 = kTccPairs[dec->b][0], d1 = kTccPairs[dec->b][1];
            if (s1 && d1) {
                if (s1 == REG_A && d1 == REG_B) rB = rA;
                else if (s1 == REG_B && d1 == REG_A) rA = rB;
                else fastWrReg(d1, fastRdReg(s1));
            }
        }
        if (dec->c != 0) {
            rP[dec->raw & 7u] = rP[(dec->raw >> 8) & 7u];
        }
    }
    DISPATCH_NEXT();
}

L_Normf: {
    int32_t cnt = signExt24(fastRdReg(dec->a));
    int dIdx = dec->b;
    int64_t val = (dIdx == 0) ? rA : rB;
    int64_t res = val;
    bool ovf = false, carry = false;
    if (cnt < 0) {
        uint32_t sh = static_cast<uint32_t>(-cnt);
        if (sh >= 56) { carry = (sh == 56) ? ((val & 1LL) != 0) : false; ovf = (val != 0); res = 0; }
        else {
            carry = ((val >> (56 - sh)) & 1LL) != 0;
            int64_t sb = val >> (55 - sh);
            ovf = (sb != 0 && sb != -1);
            res = signExt56(static_cast<int64_t>(static_cast<uint64_t>(val) << sh));
        }
    } else if (cnt > 0) {
        uint32_t sh = static_cast<uint32_t>(cnt);
        if (sh >= 56) { carry = (val < 0); res = (val < 0) ? -1LL : 0LL; }
        else { carry = ((val >> (sh - 1)) & 1LL) != 0; res = val >> sh; }
    }
    if (dIdx == 0) rA = res; else rB = res;
    if (dec->needCcr) {
        fastCcr(res);
        rSr &= ~SR_C;
        if (carry) rSr |= SR_C;
        if (ovf)   rSr |= (SR_V | SR_L);
    } else if (__builtin_expect(ovf, 0)) {
        rSr |= SR_L;
    }
    DISPATCH_NEXT();
}

L_DoImm: {
    uint32_t op = dec->raw;
    uint32_t cnt = (((op & 0xFu) << 8) | ((op >> 8) & 0xFFu));
    uint32_t endAddr = pP[rPc] & (kMemSize - 1);
    rPc = (rPc + 1u) & (kMemSize - 1);
    if (__builtin_expect(cnt == 0u, 0)) {
        rPc = (endAddr + 1u) & (kMemSize - 1);
        DISPATCH_NEXT();
    }
    if (endAddr == rPc && pP[rPc] == 0u) {
        rPc = (rPc + 1u) & (kMemSize - 1);
        DISPATCH_NEXT();
    }
    pushStack(la, lc);
    pushStack(rPc, rSr);
    la = endAddr;
    lc = cnt;
    rSr = (rSr & ~SR_FV) | SR_LF;
    laPlus1 = (la + 1u) & (kMemSize - 1);
    DISPATCH_NEXT();
}

L_Mpyi: {
    uint32_t imm24 = pP[rPc & (kMemSize - 1)];
    rPc = (rPc + 1u) & (kMemSize - 1);
    int64_t s1 = signExt24(imm24);
    int64_t s2 = signExt24(xyP[dec->a]);
    int64_t prod = (s1 * s2) << 1;
    if (dec->b & 4u) prod = -prod;
    int dIdx = (dec->b >> 3) & 1;
    uint8_t kind = dec->b & 3u;
    int64_t res = (kind >= 2) ? ((dIdx == 0 ? rA : rB) + prod) : prod;
    if (kind == 1 || kind == 3) res = roundAcc56(res, rSr);
    int64_t res56 = signExt56(res);
    if (dIdx == 0) rA = res56; else rB = res56;
    fastCcr(res56);
    if (res != res56) rSr |= (SR_V | SR_L);
    DISPATCH_NEXT();
}

L_Extractu: {
    uint32_t ctrl = fastRdReg(dec->a);
    uint32_t width  = (ctrl >> 12) & 0x3Fu;
    uint32_t offset = ctrl & 0x3Fu;
    int64_t s2v = (dec->b & 1u) ? rB : rA;
    uint64_t uVal = static_cast<uint64_t>(s2v) & 0x00FFFFFFFFFFFFFFULL;
    uint64_t resU = 0;
    if (width > 0 && offset < 56) {
        uint64_t shifted = uVal >> offset;
        uint64_t mask = (width >= 56) ? 0x00FFFFFFFFFFFFFFULL : ((1ULL << width) - 1ULL);
        resU = shifted & mask;
    }
    int64_t res56 = signExt56(static_cast<int64_t>(resU));
    if (dec->b & 2u) rB = res56; else rA = res56;
    fastCcr(res56);
    rSr &= ~SR_C;
    DISPATCH_NEXT();
}

L_JsrEa: {
    uint8_t eaMode = dec->a;
    uint32_t target;
    if (((eaMode >> 3) & 7u) == 6u) {
        target = pP[rPc & (kMemSize - 1)];
        rPc = (rPc + 1u) & (kMemSize - 1);
    } else {
        target = fastEaInline(eaMode);
    }
    pushStack(rPc, rSr);
    rPc = target & (kMemSize - 1);
    DISPATCH_CHECK_BUDGET();
}

L_Div: {
    uint32_t s24 = xyP[dec->a];
    int64_t accD = dec->b ? rB : rA;
    bool prevSame = (((accD >> 55) & 1LL) == ((s24 >> 23) & 1u));
    int64_t shifted = signExt56((accD << 1) | ((rSr & SR_C) ? 1LL : 0LL));
    int64_t s56 = int64_t(signExt24(s24)) << 24;
    int64_t res = prevSame ? signExt56(shifted - s56) : signExt56(shifted + s56);
    if (dec->b) rB = res; else rA = res;
    if (res >= 0) rSr |= SR_C; else rSr &= ~SR_C;
    DISPATCH_NEXT();
}

L_ParPm1: {
    int64_t aOut = rA, bOut = rB; bool wA = false, wB = false;
    evalAluLocal(dec, aOut, bOut, wA, wB, true);
    uint32_t op = dec->raw;
    uint8_t memspace = static_cast<uint8_t>((op >> 14) & 1u);
    bool isRead = ((op >> 15) & 1u) != 0;
    uint8_t eaMode = static_cast<uint8_t>((op >> 8) & 0x3Fu);
    uint32_t addr; bool isImm = false;
    if (((eaMode >> 3) & 7u) == 6u) {
        addr = pP[rPc & (kMemSize - 1)]; rPc = (rPc + 1u) & (kMemSize - 1);
        isImm = (eaMode & 4u) != 0;
    } else {
        addr = fastEaInline(eaMode);
    }
    bool mA = false, mB = false;
    auto mark = [&](uint8_t rg) { if (rg == REG_A) mA = true; else if (rg == REG_B) mB = true; };
    if (memspace == 1) {
        static constexpr uint8_t kD2[4] = { REG_Y0, REG_Y1, REG_A, REG_B };
        uint8_t d2 = kD2[(op >> 16) & 3u];
        uint8_t s1 = static_cast<uint8_t>(REG_A  + ((op >> 19) & 1u));
        uint8_t d1 = static_cast<uint8_t>(REG_X0 + ((op >> 18) & 1u));
        uint32_t vS1 = fastRdReg(s1);
        if (isRead) { uint32_t vM = isImm ? addr : fastRdY(addr); fastWrReg(d1, vS1); fastWrReg(d2, vM); mark(d2); }
        else        { uint32_t vD = fastRdReg(d2); fastWrReg(d1, vS1); fastWrY(addr, vD); }
    } else {
        static constexpr uint8_t kD1[4] = { REG_X0, REG_X1, REG_A, REG_B };
        uint8_t d1 = kD1[(op >> 18) & 3u];
        uint8_t s2 = static_cast<uint8_t>(REG_A  + ((op >> 17) & 1u));
        uint8_t d2 = static_cast<uint8_t>(REG_Y0 + ((op >> 16) & 1u));
        uint32_t vS2 = fastRdReg(s2);
        if (isRead) { uint32_t vM = isImm ? addr : fastRdX(addr); fastWrReg(d1, vM); mark(d1); fastWrReg(d2, vS2); }
        else        { uint32_t vD = fastRdReg(d1); fastWrX(addr, vD); fastWrReg(d2, vS2); }
    }
    if (wA && !mA) rA = aOut;
    if (wB && !mB) rB = bOut;
    DISPATCH_NEXT();
}

L_ParGeneric:
    syncOut();
    execDecoded(*dec);
    syncIn();
    DISPATCH_NEXT();

L_NonParFallback:
    syncOut();
    execNonParallel(dec->raw);
    if (__builtin_expect(inRep, 0)) {
        uint32_t repPc = pc;
        const DecodedOp& repDec = getDecoded(repPc);
        uint32_t reps = lc ? lc : 1u;
        for (uint32_t rep = 0; rep < reps; ++rep) {
            execDecoded(repDec);
            ++executed;
        }
        lc = savedLc;
        inRep = false;
        pc = (repPc + 1u) & kMask24;
    }
    syncIn();
    if (__builtin_expect(!pHandlersBound, 0)) {
        for (uint32_t i = 0; i < kMemSize; ++i) {
            cache[i].handler = kDispatch[static_cast<size_t>(cache[i].kind)];
        }
        pHandlersBound = true;
    }
    if (__builtin_expect(waitingForFrame, 0)) goto L_EXIT;
    DISPATCH_CHECK_BUDGET();

L_EXIT:
    syncOut();
    totalInsns += 4000u; // Nominal pair cycle count for telemetry
#undef DISPATCH_NEXT
#undef DISPATCH_CHECK_BUDGET
#undef NL3_INL
#else
    while (executed < maxInsns) {
        uint32_t curPc = pc;
        uint32_t idx = curPc & (kMemSize - 1);
        if (cache[idx].kind == DecKind::Uncompiled) decodeSlot(idx);
        const DecodedOp& dec = cache[idx];

        if (!inRep) {
            pc = (curPc + dec.stepPc) & kMask24;
            execDecoded(dec);
            executed += dec.stepPc;
            if (!inRep && (sr & SR_LF) && pc == ((la + 1) & kMask24)) {
                checkLoopEnd();
            }
            if (waitingForFrame) break;
        } else {
            uint32_t reps = lc ? lc : 1u;
            for (uint32_t rep = 0; rep < reps; ++rep) {
                execDecoded(dec);
                ++executed;
            }
            lc = savedLc;
            inRep = false;
            pc = (curPc + 1) & kMask24;
            if ((sr & SR_LF) && pc == ((la + 1) & kMask24)) {
                checkLoopEnd();
            }
            if (waitingForFrame) break;
        }
    }
    totalInsns += static_cast<uint64_t>(executed);
#endif
}

} // namespace nl3
