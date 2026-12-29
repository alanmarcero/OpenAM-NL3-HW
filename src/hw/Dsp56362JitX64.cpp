#include "hw/Dsp56362JitX64.h"
#include "hw/Dsp56362.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <mutex>
#include <vector>

#if defined(__x86_64__) || defined(_M_X64)
#define NL3_JIT_X64 1
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <sys/mman.h>
#if !defined(MAP_ANONYMOUS) && defined(MAP_ANON)
#define MAP_ANONYMOUS MAP_ANON
#endif
#endif
#else
#define NL3_JIT_X64 0
#endif

namespace nl3 {

#if NL3_JIT_X64

namespace {

enum RegX64 : uint8_t {
    RAX = 0, RCX = 1, RDX = 2, RBX = 3,
    RSP = 4, RBP = 5, RSI = 6, RDI = 7,
    R8  = 8, R9  = 9, R10 = 10, R11 = 11,
    R12 = 12, R13 = 13, R14 = 14, R15 = 15
};

// Pinned JIT register assignment:
//   RBX = Dsp56362* dsp
//   RBP = uint32_t rSr
//   R12 = uint32_t* xMem.data()
//   R13 = uint32_t* yMem.data()
//   R14 = int64_t rA (56-bit sign-extended)
//   R15 = int64_t rB (56-bit sign-extended)
//   R8D..R11D = X0, X1, Y0, Y1 (24-bit unsigned)
// Stack frame (72 bytes allocated after 8 pushes -> RSP 16-byte aligned):
//   [RSP +  0..31] : 32-byte Win64 shadow space
//   [RSP + 32]     : int32_t remainingBudget
//   [RSP + 36]     : int32_t initialBudget
//   [RSP + 56]     : const void** pcEntries_

constexpr int32_t kStkBudget    = 32;
constexpr int32_t kStkInitBudg  = 36;
constexpr int32_t kStkPcEntries = 56;

constexpr uint8_t kTccPairsJit[16][2] = {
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

int64_t cRoundAcc56Cold(int64_t acc, uint32_t srFlags) noexcept {
    const bool twoComplementRound = (srFlags & Dsp56362::SR_RM) != 0;
    if ((srFlags & (Dsp56362::SR_S0 | Dsp56362::SR_S1)) != 0u) {
        const int64_t half = (srFlags & Dsp56362::SR_S1) ? 0x00400000LL : 0x01000000LL;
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

struct X64Emitter {
    uint8_t* buf = nullptr;
    uint32_t cap = 0;
    uint32_t len = 0;
    bool overflow = false;

    struct Rel32Patch {
        uint32_t patchPos;
        uint32_t targetPc;
    };
    std::vector<Rel32Patch> pcRelPatches;

    void emit8(uint8_t b) noexcept {
        if (len >= cap) { overflow = true; return; }
        buf[len++] = b;
    }
    void emit32(uint32_t v) noexcept {
        if (len + 4 > cap) { overflow = true; return; }
        std::memcpy(buf + len, &v, 4);
        len += 4;
    }
    void emit64(uint64_t v) noexcept {
        if (len + 8 > cap) { overflow = true; return; }
        std::memcpy(buf + len, &v, 8);
        len += 8;
    }
    void patchRel32(uint32_t pos, uint32_t targetOffset) noexcept {
        const int32_t rel = static_cast<int32_t>(targetOffset) - static_cast<int32_t>(pos + 4);
        std::memcpy(buf + pos, &rel, 4);
    }

    void emitRex(bool w, uint8_t reg, uint8_t rm, uint8_t idx = 0) noexcept {
        uint8_t rex = 0x40u | (w ? 0x08u : 0u)
                    | ((reg & 8u) ? 0x04u : 0u)
                    | ((idx & 8u) ? 0x02u : 0u)
                    | ((rm  & 8u) ? 0x01u : 0u);
        if (rex != 0x40u) emit8(rex);
    }
    void emitRexByte(uint8_t reg, uint8_t rm) noexcept {
        uint8_t rex = 0x40u | ((reg & 8u) ? 0x04u : 0u) | ((rm & 8u) ? 0x01u : 0u);
        if (rex != 0x40u || reg >= 4u || rm >= 4u) emit8(rex);
    }

    void emitModRmDisp(uint8_t reg, uint8_t base, int32_t disp) noexcept {
        const uint8_t b3 = base & 7u;
        const uint8_t r3 = reg & 7u;
        if (disp == 0 && b3 != RBP) {
            emit8(static_cast<uint8_t>((0x00u << 6) | (r3 << 3) | b3));
            if (b3 == RSP) emit8(0x24u);
            return;
        }
        if (disp >= -128 && disp <= 127) {
            emit8(static_cast<uint8_t>((0x01u << 6) | (r3 << 3) | b3));
            if (b3 == RSP) emit8(0x24u);
            emit8(static_cast<uint8_t>(static_cast<int8_t>(disp)));
            return;
        }
        emit8(static_cast<uint8_t>((0x02u << 6) | (r3 << 3) | b3));
        if (b3 == RSP) emit8(0x24u);
        emit32(static_cast<uint32_t>(disp));
    }

    // [base + idx*scale + disp], scalePow = 0(1x), 1(2x), 2(4x), 3(8x)
    void emitModRmSib(uint8_t reg, uint8_t base, uint8_t idx, uint8_t scalePow, int32_t disp = 0) noexcept {
        const uint8_t b3 = base & 7u;
        const uint8_t i3 = idx & 7u;
        const uint8_t r3 = reg & 7u;
        const uint8_t sib = static_cast<uint8_t>(((scalePow & 3u) << 6) | (i3 << 3) | b3);
        if (disp == 0 && b3 != RBP) {
            emit8(static_cast<uint8_t>((0x00u << 6) | (r3 << 3) | 4u));
            emit8(sib);
            return;
        }
        if (disp >= -128 && disp <= 127) {
            emit8(static_cast<uint8_t>((0x01u << 6) | (r3 << 3) | 4u));
            emit8(sib);
            emit8(static_cast<uint8_t>(static_cast<int8_t>(disp)));
            return;
        }
        emit8(static_cast<uint8_t>((0x02u << 6) | (r3 << 3) | 4u));
        emit8(sib);
        emit32(static_cast<uint32_t>(disp));
    }

    void push64(uint8_t r) noexcept {
        if (r & 8u) emit8(0x41u);
        emit8(static_cast<uint8_t>(0x50u + (r & 7u)));
    }
    void pop64(uint8_t r) noexcept {
        if (r & 8u) emit8(0x41u);
        emit8(static_cast<uint8_t>(0x58u + (r & 7u)));
    }
    void ret() noexcept { emit8(0xC3u); }

    void mov64(uint8_t dst, uint8_t src) noexcept {
        if (dst == src) return;
        emitRex(true, src, dst);
        emit8(0x89u);
        emit8(static_cast<uint8_t>(0xC0u | ((src & 7u) << 3) | (dst & 7u)));
    }
    void mov32(uint8_t dst, uint8_t src) noexcept {
        emitRex(false, src, dst);
        emit8(0x89u);
        emit8(static_cast<uint8_t>(0xC0u | ((src & 7u) << 3) | (dst & 7u)));
    }
    void movImm32(uint8_t dst, uint32_t imm) noexcept {
        if (imm == 0) {
            xor32(dst, dst);
            return;
        }
        if (dst & 8u) emit8(0x41u);
        emit8(static_cast<uint8_t>(0xB8u + (dst & 7u)));
        emit32(imm);
    }
    void movImm64(uint8_t dst, uint64_t imm) noexcept {
        emitRex(true, 0, dst);
        emit8(static_cast<uint8_t>(0xB8u + (dst & 7u)));
        emit64(imm);
    }

    void load64(uint8_t dst, uint8_t base, int32_t disp) noexcept {
        emitRex(true, dst, base);
        emit8(0x8Bu);
        emitModRmDisp(dst, base, disp);
    }
    void store64(uint8_t base, int32_t disp, uint8_t src) noexcept {
        emitRex(true, src, base);
        emit8(0x89u);
        emitModRmDisp(src, base, disp);
    }
    void load32(uint8_t dst, uint8_t base, int32_t disp) noexcept {
        emitRex(false, dst, base);
        emit8(0x8Bu);
        emitModRmDisp(dst, base, disp);
    }
    void store32(uint8_t base, int32_t disp, uint8_t src) noexcept {
        emitRex(false, src, base);
        emit8(0x89u);
        emitModRmDisp(src, base, disp);
    }
    void storeImm32(uint8_t base, int32_t disp, uint32_t imm) noexcept {
        emitRex(false, 0, base);
        emit8(0xC7u);
        emitModRmDisp(0, base, disp);
        emit32(imm);
    }
    void loadZx8(uint8_t dst32, uint8_t base, int32_t disp) noexcept {
        emitRex(false, dst32, base);
        emit8(0x0Fu);
        emit8(0xB6u);
        emitModRmDisp(dst32, base, disp);
    }
    void store8(uint8_t base, int32_t disp, uint8_t src) noexcept {
        emitRexByte(src, base);
        emit8(0x88u);
        emitModRmDisp(src, base, disp);
    }

    void load32Idx4(uint8_t dst, uint8_t base, uint8_t idx, int32_t disp = 0) noexcept {
        emitRex(false, dst, base, idx);
        emit8(0x8Bu);
        emitModRmSib(dst, base, idx, 2, disp);
    }
    void store32Idx4(uint8_t base, uint8_t idx, uint8_t src, int32_t disp = 0) noexcept {
        emitRex(false, src, base, idx);
        emit8(0x89u);
        emitModRmSib(src, base, idx, 2, disp);
    }
    void load64Idx8(uint8_t dst, uint8_t base, uint8_t idx, int32_t disp = 0) noexcept {
        emitRex(true, dst, base, idx);
        emit8(0x8Bu);
        emitModRmSib(dst, base, idx, 3, disp);
    }
    void lea32Disp(uint8_t dst, uint8_t base, int32_t disp) noexcept {
        emitRex(false, dst, base);
        emit8(0x8Du);
        emitModRmDisp(dst, base, disp);
    }

    void xor32(uint8_t dst, uint8_t src) noexcept {
        emitRex(false, src, dst);
        emit8(0x31u);
        emit8(static_cast<uint8_t>(0xC0u | ((src & 7u) << 3) | (dst & 7u)));
    }
    void add64(uint8_t dst, uint8_t src) noexcept {
        emitRex(true, src, dst);
        emit8(0x01u);
        emit8(static_cast<uint8_t>(0xC0u | ((src & 7u) << 3) | (dst & 7u)));
    }
    void sub64(uint8_t dst, uint8_t src) noexcept {
        emitRex(true, src, dst);
        emit8(0x29u);
        emit8(static_cast<uint8_t>(0xC0u | ((src & 7u) << 3) | (dst & 7u)));
    }
    void add64Imm32(uint8_t dst, int32_t imm) noexcept {
        emitRex(true, 0, dst);
        if (imm >= -128 && imm <= 127) {
            emit8(0x83u);
            emit8(static_cast<uint8_t>(0xC0u | (dst & 7u)));
            emit8(static_cast<uint8_t>(static_cast<int8_t>(imm)));
            return;
        }
        emit8(0x81u);
        emit8(static_cast<uint8_t>(0xC0u | (dst & 7u)));
        emit32(static_cast<uint32_t>(imm));
    }
    void sub64Imm32(uint8_t dst, int32_t imm) noexcept {
        emitRex(true, 0, dst);
        if (imm >= -128 && imm <= 127) {
            emit8(0x83u);
            emit8(static_cast<uint8_t>(0xE8u | (dst & 7u)));
            emit8(static_cast<uint8_t>(static_cast<int8_t>(imm)));
            return;
        }
        emit8(0x81u);
        emit8(static_cast<uint8_t>(0xE8u | (dst & 7u)));
        emit32(static_cast<uint32_t>(imm));
    }
    void and64Imm32(uint8_t dst, int32_t imm) noexcept {
        emitRex(true, 0, dst);
        if (imm >= -128 && imm <= 127) {
            emit8(0x83u);
            emit8(static_cast<uint8_t>(0xE0u | (dst & 7u)));
            emit8(static_cast<uint8_t>(static_cast<int8_t>(imm)));
            return;
        }
        emit8(0x81u);
        emit8(static_cast<uint8_t>(0xE0u | (dst & 7u)));
        emit32(static_cast<uint32_t>(imm));
    }
    void or64(uint8_t dst, uint8_t src) noexcept {
        emitRex(true, src, dst);
        emit8(0x09u);
        emit8(static_cast<uint8_t>(0xC0u | ((src & 7u) << 3) | (dst & 7u)));
    }
    void and64(uint8_t dst, uint8_t src) noexcept {
        emitRex(true, src, dst);
        emit8(0x21u);
        emit8(static_cast<uint8_t>(0xC0u | ((src & 7u) << 3) | (dst & 7u)));
    }
    void xor64(uint8_t dst, uint8_t src) noexcept {
        emitRex(true, src, dst);
        emit8(0x31u);
        emit8(static_cast<uint8_t>(0xC0u | ((src & 7u) << 3) | (dst & 7u)));
    }
    void neg64(uint8_t dst) noexcept {
        emitRex(true, 0, dst);
        emit8(0xF7u);
        emit8(static_cast<uint8_t>(0xD8u | (dst & 7u)));
    }
    void neg32(uint8_t dst) noexcept {
        emitRex(false, 0, dst);
        emit8(0xF7u);
        emit8(static_cast<uint8_t>(0xD8u | (dst & 7u)));
    }
    void imul64(uint8_t dst, uint8_t src) noexcept {
        emitRex(true, dst, src);
        emit8(0x0Fu);
        emit8(0xAFu);
        emit8(static_cast<uint8_t>(0xC0u | ((dst & 7u) << 3) | (src & 7u)));
    }

    void add32(uint8_t dst, uint8_t src) noexcept {
        emitRex(false, src, dst);
        emit8(0x01u);
        emit8(static_cast<uint8_t>(0xC0u | ((src & 7u) << 3) | (dst & 7u)));
    }
    void sub32(uint8_t dst, uint8_t src) noexcept {
        emitRex(false, src, dst);
        emit8(0x29u);
        emit8(static_cast<uint8_t>(0xC0u | ((src & 7u) << 3) | (dst & 7u)));
    }
    void add32Imm(uint8_t dst, int32_t imm) noexcept {
        if (imm == 0) return;
        emitRex(false, 0, dst);
        if (imm >= -128 && imm <= 127) {
            emit8(0x83u);
            emit8(static_cast<uint8_t>(0xC0u | (dst & 7u)));
            emit8(static_cast<uint8_t>(static_cast<int8_t>(imm)));
            return;
        }
        emit8(0x81u);
        emit8(static_cast<uint8_t>(0xC0u | (dst & 7u)));
        emit32(static_cast<uint32_t>(imm));
    }
    void subMem32Imm8(uint8_t base, int32_t disp, int8_t imm) noexcept {
        emitRex(false, 0, base);
        emit8(0x83u);
        emitModRmDisp(5, base, disp);
        emit8(static_cast<uint8_t>(imm));
    }
    void and32Imm(uint8_t dst, uint32_t imm) noexcept {
        emitRex(false, 0, dst);
        emit8(0x81u);
        emit8(static_cast<uint8_t>(0xE0u | (dst & 7u)));
        emit32(imm);
    }
    void or32Imm(uint8_t dst, uint32_t imm) noexcept {
        if (imm == 0) return;
        emitRex(false, 0, dst);
        if (imm <= 127u) {
            emit8(0x83u);
            emit8(static_cast<uint8_t>(0xC8u | (dst & 7u)));
            emit8(static_cast<uint8_t>(imm));
            return;
        }
        emit8(0x81u);
        emit8(static_cast<uint8_t>(0xC8u | (dst & 7u)));
        emit32(imm);
    }
    void or32(uint8_t dst, uint8_t src) noexcept {
        emitRex(false, src, dst);
        emit8(0x09u);
        emit8(static_cast<uint8_t>(0xC0u | ((src & 7u) << 3) | (dst & 7u)));
    }
    void and32(uint8_t dst, uint8_t src) noexcept {
        emitRex(false, src, dst);
        emit8(0x21u);
        emit8(static_cast<uint8_t>(0xC0u | ((src & 7u) << 3) | (dst & 7u)));
    }
    void not32(uint8_t dst) noexcept {
        emitRex(false, 0, dst);
        emit8(0xF7u);
        emit8(static_cast<uint8_t>(0xD0u | (dst & 7u)));
    }

    void shl64Imm(uint8_t dst, uint8_t sh) noexcept {
        if (sh == 0) return;
        emitRex(true, 0, dst);
        if (sh == 1) { emit8(0xD1u); emit8(static_cast<uint8_t>(0xE0u | (dst & 7u))); return; }
        emit8(0xC1u); emit8(static_cast<uint8_t>(0xE0u | (dst & 7u))); emit8(sh);
    }
    void shr64Imm(uint8_t dst, uint8_t sh) noexcept {
        if (sh == 0) return;
        emitRex(true, 0, dst);
        if (sh == 1) { emit8(0xD1u); emit8(static_cast<uint8_t>(0xE8u | (dst & 7u))); return; }
        emit8(0xC1u); emit8(static_cast<uint8_t>(0xE8u | (dst & 7u))); emit8(sh);
    }
    void sar64Imm(uint8_t dst, uint8_t sh) noexcept {
        if (sh == 0) return;
        emitRex(true, 0, dst);
        if (sh == 1) { emit8(0xD1u); emit8(static_cast<uint8_t>(0xF8u | (dst & 7u))); return; }
        emit8(0xC1u); emit8(static_cast<uint8_t>(0xF8u | (dst & 7u))); emit8(sh);
    }
    void shl64Cl(uint8_t dst) noexcept {
        emitRex(true, 0, dst);
        emit8(0xD3u);
        emit8(static_cast<uint8_t>(0xE0u | (dst & 7u)));
    }
    void shr64Cl(uint8_t dst) noexcept {
        emitRex(true, 0, dst);
        emit8(0xD3u);
        emit8(static_cast<uint8_t>(0xE8u | (dst & 7u)));
    }
    void sar64Cl(uint8_t dst) noexcept {
        emitRex(true, 0, dst);
        emit8(0xD3u);
        emit8(static_cast<uint8_t>(0xF8u | (dst & 7u)));
    }
    void shl32Imm(uint8_t dst, uint8_t sh) noexcept {
        if (sh == 0) return;
        emitRex(false, 0, dst);
        if (sh == 1) { emit8(0xD1u); emit8(static_cast<uint8_t>(0xE0u | (dst & 7u))); return; }
        emit8(0xC1u); emit8(static_cast<uint8_t>(0xE0u | (dst & 7u))); emit8(sh);
    }
    void shr32Imm(uint8_t dst, uint8_t sh) noexcept {
        if (sh == 0) return;
        emitRex(false, 0, dst);
        if (sh == 1) { emit8(0xD1u); emit8(static_cast<uint8_t>(0xE8u | (dst & 7u))); return; }
        emit8(0xC1u); emit8(static_cast<uint8_t>(0xE8u | (dst & 7u))); emit8(sh);
    }
    void sar32Imm(uint8_t dst, uint8_t sh) noexcept {
        if (sh == 0) return;
        emitRex(false, 0, dst);
        if (sh == 1) { emit8(0xD1u); emit8(static_cast<uint8_t>(0xF8u | (dst & 7u))); return; }
        emit8(0xC1u); emit8(static_cast<uint8_t>(0xF8u | (dst & 7u))); emit8(sh);
    }

    void test64(uint8_t r1, uint8_t r2) noexcept {
        emitRex(true, r2, r1);
        emit8(0x85u);
        emit8(static_cast<uint8_t>(0xC0u | ((r2 & 7u) << 3) | (r1 & 7u)));
    }
    void test32(uint8_t r1, uint8_t r2) noexcept {
        emitRex(false, r2, r1);
        emit8(0x85u);
        emit8(static_cast<uint8_t>(0xC0u | ((r2 & 7u) << 3) | (r1 & 7u)));
    }
    void test32Imm(uint8_t r, uint32_t imm) noexcept {
        emitRex(false, 0, r);
        emit8(0xF7u);
        emit8(static_cast<uint8_t>(0xC0u | (r & 7u)));
        emit32(imm);
    }
    void cmp64(uint8_t r1, uint8_t r2) noexcept {
        emitRex(true, r2, r1);
        emit8(0x39u);
        emit8(static_cast<uint8_t>(0xC0u | ((r2 & 7u) << 3) | (r1 & 7u)));
    }
    void cmp32(uint8_t r1, uint8_t r2) noexcept {
        emitRex(false, r2, r1);
        emit8(0x39u);
        emit8(static_cast<uint8_t>(0xC0u | ((r2 & 7u) << 3) | (r1 & 7u)));
    }
    void cmp32ImmS8(uint8_t r, int8_t imm) noexcept {
        emitRex(false, 0, r);
        emit8(0x83u);
        emit8(static_cast<uint8_t>(0xF8u | (r & 7u)));
        emit8(static_cast<uint8_t>(imm));
    }
    void cmp64Imm8(uint8_t r, int8_t imm) noexcept {
        emitRex(true, 0, r);
        emit8(0x83u);
        emit8(static_cast<uint8_t>(0xF8u | (r & 7u)));
        emit8(static_cast<uint8_t>(imm));
    }
    void cmp32Imm(uint8_t r, uint32_t imm) noexcept {
        emitRex(false, 0, r);
        if (imm <= 127u) {
            emit8(0x83u);
            emit8(static_cast<uint8_t>(0xF8u | (r & 7u)));
            emit8(static_cast<uint8_t>(imm));
            return;
        }
        emit8(0x81u);
        emit8(static_cast<uint8_t>(0xF8u | (r & 7u)));
        emit32(imm);
    }
    void cmpMem32Imm(uint8_t base, int32_t disp, uint32_t imm) noexcept {
        emitRex(false, 0, base);
        if (imm <= 127u) {
            emit8(0x83u);
            emitModRmDisp(7, base, disp);
            emit8(static_cast<uint8_t>(imm));
            return;
        }
        emit8(0x81u);
        emitModRmDisp(7, base, disp);
        emit32(imm);
    }

    // x86 condition codes: O=0x0, NO=0x1, B/C=0x2, AE/NC=0x3, E/Z=0x4, NE/NZ=0x5,
    // BE/NA=0x6, A=0x7, S=0x8, NS=0x9, L=0xC, GE=0xD, LE=0xE, G=0xF
    void setcc(uint8_t x86cc, uint8_t dstByteReg) noexcept {
        emitRexByte(0, dstByteReg);
        emit8(0x0Fu);
        emit8(static_cast<uint8_t>(0x90u + (x86cc & 0xFu)));
        emit8(static_cast<uint8_t>(0xC0u | (dstByteReg & 7u)));
    }
    void movzxByteTo32(uint8_t dst, uint8_t srcByte) noexcept {
        uint8_t rex = 0x40u | ((dst & 8u) ? 0x04u : 0u) | ((srcByte & 8u) ? 0x01u : 0u);
        if (rex != 0x40u || srcByte >= 4u) emit8(rex);
        emit8(0x0Fu);
        emit8(0xB6u);
        emit8(static_cast<uint8_t>(0xC0u | ((dst & 7u) << 3) | (srcByte & 7u)));
    }
    void cmovs32(uint8_t dst, uint8_t src) noexcept {
        emitRex(false, dst, src);
        emit8(0x0Fu);
        emit8(0x48u);
        emit8(static_cast<uint8_t>(0xC0u | ((dst & 7u) << 3) | (src & 7u)));
    }
    void cmovcc32(uint8_t x86cc, uint8_t dst, uint8_t src) noexcept {
        emitRex(false, dst, src);
        emit8(0x0Fu);
        emit8(static_cast<uint8_t>(0x40u + (x86cc & 0xFu)));
        emit8(static_cast<uint8_t>(0xC0u | ((dst & 7u) << 3) | (src & 7u)));
    }
    void cmovcc64(uint8_t x86cc, uint8_t dst, uint8_t src) noexcept {
        emitRex(true, dst, src);
        emit8(0x0Fu);
        emit8(static_cast<uint8_t>(0x40u + (x86cc & 0xFu)));
        emit8(static_cast<uint8_t>(0xC0u | ((dst & 7u) << 3) | (src & 7u)));
    }
    void bsr64(uint8_t dst, uint8_t src) noexcept {
        emitRex(true, dst, src);
        emit8(0x0Fu);
        emit8(0xBDu);
        emit8(static_cast<uint8_t>(0xC0u | ((dst & 7u) << 3) | (src & 7u)));
    }

    uint32_t jccRel32Placeholder(uint8_t x86cc) noexcept {
        emit8(0x0Fu);
        emit8(static_cast<uint8_t>(0x80u + (x86cc & 0xFu)));
        uint32_t pos = len;
        emit32(0);
        return pos;
    }
    void jccRel32To(uint8_t x86cc, uint32_t targetOffset) noexcept {
        uint32_t pos = jccRel32Placeholder(x86cc);
        patchRel32(pos, targetOffset);
    }
    void jccToDspPc(uint8_t x86cc, uint32_t dspPc) noexcept {
        uint32_t pos = jccRel32Placeholder(x86cc);
        pcRelPatches.push_back({ pos, dspPc & (Dsp56362JitX64::kJitMaxPc - 1u) });
    }
    uint32_t jmpRel32Placeholder() noexcept {
        emit8(0xE9u);
        uint32_t pos = len;
        emit32(0);
        return pos;
    }
    void jmpRel32To(uint32_t targetOffset) noexcept {
        uint32_t pos = jmpRel32Placeholder();
        patchRel32(pos, targetOffset);
    }
    void jmpToDspPc(uint32_t dspPc) noexcept {
        uint32_t pos = jmpRel32Placeholder();
        pcRelPatches.push_back({ pos, dspPc & (Dsp56362JitX64::kJitMaxPc - 1u) });
    }
    void callRel32To(uint32_t targetOffset) noexcept {
        emit8(0xE8u);
        uint32_t pos = len;
        emit32(0);
        patchRel32(pos, targetOffset);
    }
    void jmpReg64(uint8_t r) noexcept {
        if (r & 8u) emit8(0x41u);
        emit8(0xFFu);
        emit8(static_cast<uint8_t>(0xE0u | (r & 7u)));
    }
    void callReg64(uint8_t r) noexcept {
        if (r & 8u) emit8(0x41u);
        emit8(0xFFu);
        emit8(static_cast<uint8_t>(0xD0u | (r & 7u)));
    }
};

} // namespace

// Static C++ bridge helpers called from JIT trampolines (friend access via Dsp56362JitHelper)
struct Dsp56362JitBridge {
    static uint32_t readPeriphX(Dsp56362* dsp, uint32_t addr) noexcept {
        return dsp->readPeriphX(addr) & Dsp56362::kMask24;
    }
    static void writePeriphX(Dsp56362* dsp, uint32_t addr, uint32_t val) noexcept {
        dsp->writePeriphX(addr, val & Dsp56362::kMask24);
    }
    static uint32_t aguStep(Dsp56362* dsp, uint32_t eaMode) noexcept {
        return dsp->fastCalcEaNoExt(static_cast<uint8_t>(eaMode));
    }
    static uint32_t aguDisp24(Dsp56362* dsp, uint32_t rn, uint32_t dispUnsigned) noexcept {
        const uint8_t rIdx = static_cast<uint8_t>(rn & 7u);
        const uint32_t saved = dsp->r[rIdx];
        dsp->updateAddrReg(rIdx, static_cast<int32_t>(dispUnsigned));
        const uint32_t res = dsp->r[rIdx] & Dsp56362::kMask24;
        dsp->r[rIdx] = saved;
        return res;
    }
    static void writeMReg(Dsp56362* dsp, uint32_t mIdx, uint32_t val) noexcept {
        const uint8_t idx = static_cast<uint8_t>(mIdx & 7u);
        dsp->m[idx] = val & Dsp56362::kMask24;
        dsp->updateModCache(idx);
    }
    static uint32_t readColdReg(Dsp56362* dsp, uint32_t regIdx) noexcept {
        return dsp->readReg(static_cast<uint8_t>(regIdx)) & Dsp56362::kMask24;
    }
    static void writeColdReg(Dsp56362* dsp, uint32_t regIdx, uint32_t val) noexcept {
        dsp->writeReg(static_cast<uint8_t>(regIdx), val & Dsp56362::kMask24);
    }
    // Executes a fallback slot; returns (nextPc) or -1 if waitingForFrame triggered!
    static int32_t execFallbackSlot(Dsp56362* dsp, uint32_t curPc) noexcept {
        const auto& dec = dsp->pCache[curPc & (Dsp56362::kMemSize - 1u)];
        if (dec.kind == Dsp56362::DecKind::NonParFallback) {
            dsp->pc = (curPc + 1u) & Dsp56362::kMask24;
            dsp->execNonParallel(dec.raw);
            if (dsp->inRep) {
                const uint32_t repPc = dsp->pc;
                const auto& repDec = dsp->getDecoded(repPc);
                const uint32_t reps = dsp->lc ? dsp->lc : 1u;
                for (uint32_t rep = 0; rep < reps; ++rep)
                    dsp->execDecoded(repDec);
                dsp->lc = dsp->savedLc;
                dsp->inRep = false;
                dsp->pc = (repPc + 1u) & Dsp56362::kMask24;
            }
            if (dsp->waitingForFrame)
                return -1;
            return static_cast<int32_t>(dsp->pc & Dsp56362::kMask24);
        }
        dsp->pc = (curPc + dec.stepPc) & Dsp56362::kMask24;
        dsp->execDecoded(dec);
        if (dsp->waitingForFrame)
            return -1;
        return static_cast<int32_t>(dsp->pc & Dsp56362::kMask24);
    }
};

struct Dsp56362JitProgram {
    uint8_t* codeBuf = nullptr;
    uint32_t codeCap = 0;
    uint32_t codeLen = 0;
    uint8_t  constMFlags = 0;
    bool     constNoScaling = false;
    bool     trackSrL = true;
    std::array<uint32_t, 8> compiledM{};
    uint64_t keyHash = 0;
    std::array<uint32_t, Dsp56362JitX64::kJitMaxPc> pSnap{};
    std::array<uint8_t,  Dsp56362JitX64::kJitMaxPc> ccrSnap{};
    std::array<uint8_t,  Dsp56362JitX64::kJitMaxPc> loopChkSnap{};
    std::array<uint16_t, Dsp56362JitX64::kJitMaxPc> loopHintSnap{};
    const void* entryFn = nullptr;
    const void* pcEntries[Dsp56362JitX64::kJitMaxPc]{};

    ~Dsp56362JitProgram() noexcept {
        if (codeBuf != nullptr) {
#if defined(_WIN32)
            VirtualFree(codeBuf, 0, MEM_RELEASE);
#else
            munmap(codeBuf, codeCap);
#endif
            codeBuf = nullptr;
        }
    }
};

namespace {
std::mutex& jitCacheMutex() noexcept {
    static std::mutex m;
    return m;
}
std::vector<std::shared_ptr<Dsp56362JitProgram>>& jitProgramCache() noexcept {
    static std::vector<std::shared_ptr<Dsp56362JitProgram>> c;
    return c;
}
} // namespace

Dsp56362JitX64::~Dsp56362JitX64() noexcept = default;

bool Dsp56362JitX64::compile(Dsp56362& dsp, const uint8_t* isLoopCheckPc, const uint16_t* loopStartHint) noexcept {
    compiled_ = false;
    prog_.reset();

    uint8_t constMFlags_ = allowedConstM_;
    std::array<uint32_t, 8> compiledM_{};
    for (uint8_t i = 0; i < 8; ++i) {
        compiledM_[i] = dsp.m[i] & Dsp56362::kMask24;
    }
    bool constNoScaling = allowConstNoScaling_ &&
                          ((dsp.sr & (Dsp56362::SR_S0 | Dsp56362::SR_S1 | Dsp56362::SR_RM)) == 0u);
    bool trackSrL = false;

    for (uint32_t a = 0; a < kJitMaxPc; ++a) {
        const auto& d = dsp.pCache[a];
        const uint32_t op = dsp.pMem[a];
        if (op == 0u) continue;
        auto markDynIfM = [&](uint8_t regIdx) {
            if (regIdx >= Dsp56362::REG_M0 && regIdx <= Dsp56362::REG_M7) {
                constMFlags_ &= static_cast<uint8_t>(~(1u << (regIdx - Dsp56362::REG_M0)));
            }
            if (regIdx == Dsp56362::REG_SR) {
                constNoScaling = false;
            }
        };
        auto checkReadSr = [&](uint8_t regIdx) {
            if (regIdx == Dsp56362::REG_SR || regIdx == Dsp56362::REG_SSL) {
                trackSrL = true;
            }
        };

        if (d.kind == Dsp56362::DecKind::ParIfcc || d.kind == Dsp56362::DecKind::Jcc12 ||
            d.kind == Dsp56362::DecKind::BccShort || d.kind == Dsp56362::DecKind::BccLong ||
            d.kind == Dsp56362::DecKind::Tcc) {
            const uint8_t cc = d.a & 0xFu;
            if (cc == 0x6u || cc == 0xEu) trackSrL = true;
        }
        if (d.kind == Dsp56362::DecKind::Jmp12 && (d.raw & 0xFFFu) == a) {
            trackSrL = true;
        } else if (d.kind == Dsp56362::DecKind::BraShort) {
            int32_t rel = static_cast<int32_t>(((d.raw >> 1) & 0x1E0u) | (d.raw & 0x1Fu));
            if (rel & 0x100) rel |= ~0x1FF;
            if (((static_cast<uint32_t>(int32_t(a) + rel)) & (Dsp56362::kMemSize - 1u)) == a)
                trackSrL = true;
        }
        if (d.kind == Dsp56362::DecKind::BraLong) {
            const uint32_t ext = dsp.pMem[(a + 1u) & (Dsp56362::kMemSize - 1u)] & Dsp56362::kMask24;
            if (ext == 0u) trackSrL = true;
        }
        if (d.kind == Dsp56362::DecKind::Uncompiled || d.kind == Dsp56362::DecKind::ParGeneric) {
            trackSrL = true;
            constNoScaling = false;
            constMFlags_ = 0u;
        } else if (d.kind == Dsp56362::DecKind::NonParFallback && a >= 0x0100u) {
            if (op == 0x000004u || op == 0x000084u) {
                // RTI / RESET (only in interrupt handlers, guarded at entry)
            } else if ((op & 0xFFC000u) == 0x070000u || (op & 0xFFC000u) == 0x074000u) {
                // MOVEM P:ea <-> reg
                const uint8_t r6 = static_cast<uint8_t>(op & 0x3Fu);
                markDynIfM(r6);
                checkReadSr(r6);
            }
            if (((op >> 16) == 0x0Du || (op >> 12) == 0x058u) &&
                ((op & 0xFu) == 0x6u || (op & 0xFu) == 0xEu)) {
                trackSrL = true;
            }
        }
        if (d.kind == Dsp56362::DecKind::AndiOri && d.b == 0u && d.c != 0u) {
            if (((uint32_t(d.a) << 8) & (Dsp56362::SR_S0 | Dsp56362::SR_S1)) != 0u)
                constNoScaling = false;
        }

        if (d.kind == Dsp56362::DecKind::FastPm4WrX || d.kind == Dsp56362::DecKind::FastPm4WrY ||
            d.kind == Dsp56362::DecKind::FastPm2RegNoAlu || d.kind == Dsp56362::DecKind::ParPm2Reg ||
            d.kind == Dsp56362::DecKind::Normf || d.kind == Dsp56362::DecKind::Extractu) {
            checkReadSr(d.a);
        } else if ((d.kind == Dsp56362::DecKind::FastPm4Mpy || d.kind == Dsp56362::DecKind::ParPm4Single) && (d.c & 2u) == 0u) {
            checkReadSr(d.a);
        } else if (d.kind == Dsp56362::DecKind::MovecAa && (d.c & 1u) == 0u) {
            checkReadSr(d.a);
        } else if (d.kind == Dsp56362::DecKind::MovepReg && (d.c & 1u) != 0u) {
            checkReadSr(d.a);
        } else if (d.kind == Dsp56362::DecKind::MoveRnDisp && (d.d & 1u) == 0u) {
            checkReadSr(d.b);
        } else if (d.kind == Dsp56362::DecKind::MoveLongDisp && (d.c & 1u) == 0u) {
            checkReadSr(d.b);
        }

        if (d.kind == Dsp56362::DecKind::MovecImm) {
            if (d.a >= Dsp56362::REG_M0 && d.a <= Dsp56362::REG_M7) {
                const uint8_t mIdx = static_cast<uint8_t>(d.a - Dsp56362::REG_M0);
                if (((compiledM_[mIdx] ^ uint32_t(d.b)) & 0xFFFFu) != 0u) {
                    constMFlags_ &= static_cast<uint8_t>(~(1u << mIdx));
                }
            } else {
                markDynIfM(d.a);
            }
        } else if (d.kind == Dsp56362::DecKind::FastPm4RdX ||
                   d.kind == Dsp56362::DecKind::FastPm4RdY ||
                   d.kind == Dsp56362::DecKind::ParPm2Imm) {
            markDynIfM(d.a);
        } else if ((d.kind == Dsp56362::DecKind::ParPm4Single || d.kind == Dsp56362::DecKind::FastPm4Mpy) && (d.c & 2u) != 0u) {
            markDynIfM(d.a);
        } else if (d.kind == Dsp56362::DecKind::MovecAa && (d.c & 1u) != 0u) {
            markDynIfM(d.a);
        } else if (d.kind == Dsp56362::DecKind::MovepReg && (d.c & 1u) == 0u) {
            markDynIfM(d.a);
        } else if (d.kind == Dsp56362::DecKind::ParPm2Reg || d.kind == Dsp56362::DecKind::FastPm2RegNoAlu) {
            markDynIfM(d.b);
        } else if (d.kind == Dsp56362::DecKind::MoveRnDisp && (d.d & 1u) != 0u) {
            markDynIfM(d.b);
        } else if (d.kind == Dsp56362::DecKind::MoveLongDisp && (d.c & 1u) != 0u) {
            markDynIfM(d.b);
        }
    }

    std::array<uint8_t, kJitMaxPc> curCcr{};
    const uint64_t modeBits = (uint64_t(constMFlags_) << 2) | (uint64_t(constNoScaling) << 1) | uint64_t(trackSrL);
    uint64_t hash = 14695981039346656037ULL ^ modeBits;
    for (uint8_t i = 0; i < 8; ++i) {
        if (constMFlags_ & (1u << i))
            hash = (hash ^ (compiledM_[i] & 0xFFFFu)) * 1099511628211ULL;
    }
    for (uint32_t a = 0; a < kJitMaxPc; ++a) {
        curCcr[a] = dsp.pCache[a].needCcr;
        const uint64_t w = (uint64_t(dsp.pMem[a]) << 8) | curCcr[a];
        hash = (hash ^ w) * 1099511628211ULL;
    }
    {
        std::lock_guard<std::mutex> lk(jitCacheMutex());
        for (const auto& entry : jitProgramCache()) {
            if (entry->keyHash != hash || entry->constMFlags != constMFlags_ ||
                entry->constNoScaling != constNoScaling || entry->trackSrL != trackSrL) continue;
            bool mOk = true;
            for (uint8_t i = 0; i < 8; ++i) {
                if ((constMFlags_ & (1u << i)) && ((entry->compiledM[i] ^ compiledM_[i]) & 0xFFFFu) != 0u) {
                    mOk = false;
                    break;
                }
            }
            if (!mOk) continue;
            if (std::memcmp(entry->pSnap.data(), dsp.pMem.data(), kJitMaxPc * sizeof(uint32_t)) != 0) continue;
            if (std::memcmp(entry->ccrSnap.data(), curCcr.data(), kJitMaxPc) != 0) continue;
            if (std::memcmp(entry->loopChkSnap.data(), isLoopCheckPc, kJitMaxPc) != 0) continue;
            if (std::memcmp(entry->loopHintSnap.data(), loopStartHint, kJitMaxPc * sizeof(uint16_t)) != 0) continue;
            prog_ = entry;
            compiled_ = true;
            return true;
        }
    }

    auto newProg = std::make_shared<Dsp56362JitProgram>();
    constexpr uint32_t kAllocSize = 1024u * 1024u;
#if defined(_WIN32)
    newProg->codeBuf = static_cast<uint8_t*>(VirtualAlloc(nullptr, kAllocSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
#else
    void* p = mmap(nullptr, kAllocSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p != MAP_FAILED) newProg->codeBuf = static_cast<uint8_t*>(p);
#endif
    if (newProg->codeBuf == nullptr) return false;
    newProg->codeCap = kAllocSize;
    newProg->constMFlags = constMFlags_;
    newProg->constNoScaling = constNoScaling;
    newProg->trackSrL = trackSrL;
    newProg->compiledM = compiledM_;
    newProg->keyHash = hash;
    std::memcpy(newProg->pSnap.data(), dsp.pMem.data(), kJitMaxPc * sizeof(uint32_t));
    newProg->ccrSnap = curCcr;
    std::memcpy(newProg->loopChkSnap.data(), isLoopCheckPc, kJitMaxPc);
    std::memcpy(newProg->loopHintSnap.data(), loopStartHint, kJitMaxPc * sizeof(uint16_t));
    uint8_t* const codeBuf_ = newProg->codeBuf;
    const uint32_t codeCap_ = newProg->codeCap;

    const auto offOf = [&](const void* field) noexcept -> int32_t {
        return static_cast<int32_t>(reinterpret_cast<const uint8_t*>(field) - reinterpret_cast<const uint8_t*>(&dsp));
    };
    const int32_t offA      = offOf(&dsp.a);
    const int32_t offB      = offOf(&dsp.b);
    const int32_t offXy     = offOf(&dsp.xy[0]);
    const int32_t offR      = offOf(&dsp.r[0]);
    const int32_t offN      = offOf(&dsp.n[0]);
    const int32_t offM      = offOf(&dsp.m[0]);
    const int32_t offMMask  = offOf(&dsp.mBaseMask[0]);
    const int32_t offMMod   = offOf(&dsp.mModVal[0]);
    const int32_t offPc     = offOf(&dsp.pc);
    const int32_t offSr     = offOf(&dsp.sr);
    const int32_t offOmr    = offOf(&dsp.omr);
    const int32_t offLa     = offOf(&dsp.la);
    const int32_t offLc     = offOf(&dsp.lc);
    const int32_t offSp     = offOf(&dsp.sp);
    const int32_t offStackH = offOf(&dsp.stackH[0]);
    const int32_t offStackL = offOf(&dsp.stackL[0]);
    const int32_t offWaitFr = offOf(&dsp.waitingForFrame);

    constexpr uint32_t kHotCap = 768u * 1024u;
    X64Emitter em;
    em.buf = codeBuf_;
    em.cap = kHotCap;
    em.len = 0;

    X64Emitter coldEm;
    coldEm.buf = codeBuf_;
    coldEm.cap = codeCap_;
    coldEm.len = kHotCap;

    auto emitSyncStateOut = [&]() {
        em.store64(RBX, offA, R14);
        em.store64(RBX, offB, R15);
        em.store32(RBX, offSr, RBP);
        em.store32(RBX, offXy + 0,  R8);
        em.store32(RBX, offXy + 4,  R9);
        em.store32(RBX, offXy + 8,  R10);
        em.store32(RBX, offXy + 12, R11);
    };
    auto emitSyncStateIn = [&]() {
        em.load64(R14, RBX, offA);
        em.load64(R15, RBX, offB);
        em.load32(RBP, RBX, offSr);
        em.load32(R8,  RBX, offXy + 0);
        em.load32(R9,  RBX, offXy + 4);
        em.load32(R10, RBX, offXy + 8);
        em.load32(R11, RBX, offXy + 12);
    };

    // Helper to call a C++ function (arg0=RBX(dsp), arg1=ECX, arg2=EDX) across Win64 & SysV ABI
    auto emitCallCpp2 = [&](const void* fnPtr) {
#if defined(_WIN32)
        // Win64: rcx=arg0, edx=arg1; currently arg1 is in ecx -> move ecx to edx, rbx to rcx
        em.mov32(RDX, RCX);
        em.mov64(RCX, RBX);
#else
        // SysV: rdi=arg0, esi=arg1
        em.mov64(RDI, RBX);
        em.mov32(RSI, RCX);
#endif
        em.movImm64(RAX, reinterpret_cast<uint64_t>(fnPtr));
        em.callReg64(RAX);
    };
    auto emitCallCpp3 = [&](const void* fnPtr) {
#if defined(_WIN32)
        // Win64: rcx=dsp, edx=arg1(was ecx), r8d=arg2(was edx)
        em.mov32(R8, RDX);
        em.mov32(RDX, RCX);
        em.mov64(RCX, RBX);
#else
        // SysV: rdi=dsp, esi=arg1(was ecx), edx=arg2(already edx)
        em.mov64(RDI, RBX);
        em.mov32(RSI, RCX);
#endif
        em.movImm64(RAX, reinterpret_cast<uint64_t>(fnPtr));
        em.callReg64(RAX);
    };

    // 1. Entry Prologue: int jitEntry(Dsp56362* dsp, int maxInsns, uint32_t* xPtr, uint32_t* yPtr)
    const uint32_t offEntry = em.len;
    em.push64(RBX);
    em.push64(RBP);
    em.push64(RSI);
    em.push64(RDI);
    em.push64(R12);
    em.push64(R13);
    em.push64(R14);
    em.push64(R15);
    em.sub64Imm32(RSP, 72);
#if defined(_WIN32)
    em.mov64(RBX, RCX);
    em.store32(RSP, kStkBudget, RDX);
    em.store32(RSP, kStkInitBudg, RDX);
    em.mov64(R12, R8);
    em.mov64(R13, R9);
#else
    em.mov64(RBX, RDI);
    em.store32(RSP, kStkBudget, RSI);
    em.store32(RSP, kStkInitBudg, RSI);
    em.mov64(R12, RDX);
    em.mov64(R13, RCX);
#endif
    em.movImm64(RAX, reinterpret_cast<uint64_t>( &newProg->pcEntries[0] ));
    em.store64(RSP, kStkPcEntries, RAX);
    emitSyncStateIn();
    em.load32(RCX, RBX, offPc);
    em.and32Imm(RCX, kJitMaxPc - 1u);
    em.load64(RAX, RSP, kStkPcEntries);
    em.load64Idx8(RAX, RAX, RCX);
    em.jmpReg64(RAX);

    // 2. Exit Epilogue (expects EAX = next DSP PC to store into dsp->pc)
    const uint32_t offExit = em.len;
    em.and32Imm(RAX, Dsp56362::kMask24);
    em.store32(RBX, offPc, RAX);
    emitSyncStateOut();
    em.load32(RAX, RSP, kStkInitBudg);
    em.load32(RCX, RSP, kStkBudget);
    em.sub32(RAX, RCX);
    em.add64Imm32(RSP, 72);
    em.pop64(R15);
    em.pop64(R14);
    em.pop64(R13);
    em.pop64(R12);
    em.pop64(RDI);
    em.pop64(RSI);
    em.pop64(RBP);
    em.pop64(RBX);
    em.ret();

    // 3. Shared Trampoline Stubs (inside a call -> sub rsp, 72 keeps 16-byte stack alignment across Win64 & SysV)
    auto emitSaveCallerRegsInStub = [&]() {
        em.sub64Imm32(RSP, 72);
        em.store32(RSP, 32, R8);
        em.store32(RSP, 36, R9);
        em.store32(RSP, 40, R10);
        em.store32(RSP, 44, R11);
        em.store64(RSP, 48, RSI);
        em.store64(RSP, 56, RDI);
    };
    auto emitRestoreCallerRegsInStub = [&]() {
        em.load32(R8,  RSP, 32);
        em.load32(R9,  RSP, 36);
        em.load32(R10, RSP, 40);
        em.load32(R11, RSP, 44);
        em.load64(RSI, RSP, 48);
        em.load64(RDI, RSP, 56);
        em.add64Imm32(RSP, 72);
        em.ret();
    };

    const uint32_t stubReadPeriphX = em.len;
    emitSaveCallerRegsInStub();
    emitCallCpp2(reinterpret_cast<const void*>(&Dsp56362JitBridge::readPeriphX));
    emitRestoreCallerRegsInStub();

    const uint32_t stubWritePeriphX = em.len;
    emitSaveCallerRegsInStub();
    emitCallCpp3(reinterpret_cast<const void*>(&Dsp56362JitBridge::writePeriphX));
    emitRestoreCallerRegsInStub();

    const uint32_t stubAguStep = em.len;
    emitSaveCallerRegsInStub();
    emitCallCpp2(reinterpret_cast<const void*>(&Dsp56362JitBridge::aguStep));
    emitRestoreCallerRegsInStub();

    const uint32_t stubAguDisp = em.len;
    emitSaveCallerRegsInStub();
    emitCallCpp3(reinterpret_cast<const void*>(&Dsp56362JitBridge::aguDisp24));
    emitRestoreCallerRegsInStub();

    const uint32_t stubWriteMReg = em.len;
    emitSaveCallerRegsInStub();
    emitCallCpp3(reinterpret_cast<const void*>(&Dsp56362JitBridge::writeMReg));
    emitRestoreCallerRegsInStub();

    const uint32_t stubRoundCold = em.len; // input RAX = acc, output RAX = rounded
    emitSaveCallerRegsInStub();
#if defined(_WIN32)
    em.mov64(RCX, RAX);
    em.mov32(RDX, RBP);
#else
    em.mov64(RDI, RAX);
    em.mov32(RSI, RBP);
#endif
    em.movImm64(RAX, reinterpret_cast<uint64_t>(&cRoundAcc56Cold));
    em.callReg64(RAX);
    emitRestoreCallerRegsInStub();

    // Cold register read/write (syncs state into dsp so SSH/SR/A2/B2/LA/LC/SP work seamlessly)
    const uint32_t stubReadColdReg = em.len; // input ECX = regIdx, output EAX = val
    em.sub64Imm32(RSP, 72);
    em.store64(RSP, 48, RSI);
    em.store64(RSP, 56, RDI);
    emitSyncStateOut();
    emitCallCpp2(reinterpret_cast<const void*>(&Dsp56362JitBridge::readColdReg));
    emitSyncStateIn();
    em.load64(RSI, RSP, 48);
    em.load64(RDI, RSP, 56);
    em.add64Imm32(RSP, 72);
    em.ret();

    const uint32_t stubWriteColdReg = em.len; // input ECX = regIdx, EDX = val
    em.sub64Imm32(RSP, 72);
    em.store64(RSP, 48, RSI);
    em.store64(RSP, 56, RDI);
    emitSyncStateOut();
    emitCallCpp3(reinterpret_cast<const void*>(&Dsp56362JitBridge::writeColdReg));
    emitSyncStateIn();
    em.load64(RSI, RSP, 48);
    em.load64(RDI, RSP, 56);
    em.add64Imm32(RSP, 72);
    em.ret();

    // SubUpdateEu: input RAX = res56 (preserved!), updates SR_E | SR_U in EBP
    const uint32_t subUpdateEu = em.len;
    em.and32Imm(RBP, ~(Dsp56362::SR_E | Dsp56362::SR_U));
    em.mov64(RCX, RAX);
    em.test32Imm(RBP, Dsp56362::SR_S0 | Dsp56362::SR_S1);
    const uint32_t jNoScaleEu = em.jccRel32Placeholder(0x4); // JZ
    em.test32Imm(RBP, Dsp56362::SR_S1);
    const uint32_t jS0Eu = em.jccRel32Placeholder(0x4); // JZ -> S0
    em.shl64Imm(RCX, 1);
    const uint32_t jDoneScaleEu = em.jmpRel32Placeholder();
    em.patchRel32(jS0Eu, em.len);
    em.sar64Imm(RCX, 1);
    em.patchRel32(jDoneScaleEu, em.len);
    em.patchRel32(jNoScaleEu, em.len);
    // ext = v >> 47: if (ext != 0 && ext != -1) SR_E
    em.mov64(RDX, RCX);
    em.sar64Imm(RDX, 47);
    em.add64Imm32(RDX, 1);
    em.cmp64Imm8(RDX, 1);
    const uint32_t jNoE = em.jccRel32Placeholder(0x6); // JBE
    em.or32Imm(RBP, Dsp56362::SR_E);
    em.patchRel32(jNoE, em.len);
    // if (((v ^ (v << 1)) & (1LL << 47)) == 0) SR_U
    em.mov64(RDX, RCX);
    em.shl64Imm(RDX, 1);
    em.emitRex(true, RCX, RDX); em.emit8(0x31u); em.emit8(0xCAu); // xor rdx, rcx
    em.shr64Imm(RDX, 47);
    em.test32Imm(RDX, 1u);
    const uint32_t jNoU = em.jccRel32Placeholder(0x5); // JNZ
    em.or32Imm(RBP, Dsp56362::SR_U);
    em.patchRel32(jNoU, em.len);
    em.ret();

    // StubExecFallback: jumped-to (NOT called!) with ECX = curPc
    const uint32_t stubExecFallback = em.len;
    emitSyncStateOut();
    em.sub64Imm32(RSP, 48); // RSP was 16-aligned in main body -> 48 keeps 16-byte alignment!
    emitCallCpp2(reinterpret_cast<const void*>(&Dsp56362JitBridge::execFallbackSlot));
    em.add64Imm32(RSP, 48);
    emitSyncStateIn();
    // EAX = nextPc or -1 (waitingForFrame)
    em.test32Imm(RAX, 0x80000000u);
    const uint32_t jWaitExit = em.jccRel32Placeholder(0x5); // JNZ -> waitingForFrame!
    em.subMem32Imm8(RSP, kStkBudget, 4);
    em.jccRel32To(0xE, offExit); // JLE -> budget exhausted (EAX already holds nextPc!)
    em.cmp32Imm(RAX, kJitMaxPc);
    em.jccRel32To(0x3, offExit); // JAE -> out of JIT range
    em.mov32(RCX, RAX);
    em.load64(RAX, RSP, kStkPcEntries);
    em.load64Idx8(RAX, RAX, RCX);
    em.jmpReg64(RAX);
    em.patchRel32(jWaitExit, em.len);
    em.load32(RAX, RBX, offPc);
    em.jmpRel32To(offExit);

    // Shared pure-x86_64 micro-helpers to keep active P-RAM machine code inside 32 KB L1i cache
    auto emitLimAccSub = [&](uint8_t accReg) -> uint32_t {
        const uint32_t entry = em.len;
        if (constNoScaling && !trackSrL) {
            em.mov64(RAX, accReg);
            em.sar64Imm(RAX, 24);
            em.movImm32(RCX, 0x007FFFFFu);
            em.cmp32(RAX, RCX);
            em.cmovcc32(0xF, RAX, RCX);
            em.movImm32(RCX, 0xFF800000u);
            em.cmp32(RAX, RCX);
            em.cmovcc32(0xC, RAX, RCX);
            em.and32Imm(RAX, Dsp56362::kMask24);
            em.ret();
            return entry;
        }
        em.mov64(RAX, accReg);
        em.sar64Imm(RAX, 47);
        em.add64Imm32(RAX, 1);
        em.mov32(RCX, RBP);
        em.and32Imm(RCX, Dsp56362::SR_S0 | Dsp56362::SR_S1);
        em.or64(RAX, RCX);
        em.cmp64Imm8(RAX, 1);
        const uint32_t jSlow = em.jccRel32Placeholder(0x7);
        em.mov64(RAX, accReg);
        em.shr64Imm(RAX, 24);
        em.and32Imm(RAX, Dsp56362::kMask24);
        em.ret();

        em.patchRel32(jSlow, em.len);
        em.mov64(RAX, accReg);
        em.test32Imm(RBP, Dsp56362::SR_S0 | Dsp56362::SR_S1);
        const uint32_t jNoScale = em.jccRel32Placeholder(0x4);
        em.test32Imm(RBP, Dsp56362::SR_S1);
        const uint32_t jS0 = em.jccRel32Placeholder(0x4);
        em.shl64Imm(RAX, 1);
        const uint32_t jScaleDone = em.jmpRel32Placeholder();
        em.patchRel32(jS0, em.len);
        em.sar64Imm(RAX, 1);
        em.patchRel32(jScaleDone, em.len);
        em.patchRel32(jNoScale, em.len);
        em.mov64(RCX, RAX);
        em.sar64Imm(RCX, 47);
        em.add64Imm32(RCX, 1);
        em.cmp64Imm8(RCX, 1);
        const uint32_t jSat = em.jccRel32Placeholder(0x7);
        em.shr64Imm(RAX, 24);
        em.and32Imm(RAX, Dsp56362::kMask24);
        em.ret();
        em.patchRel32(jSat, em.len);
        em.or32Imm(RBP, Dsp56362::SR_L);
        em.test64(RAX, RAX);
        em.movImm32(RAX, 0x007FFFFFu);
        em.movImm32(RCX, 0x00800000u);
        em.cmovs32(RAX, RCX);
        em.ret();
        return entry;
    };
    const uint32_t subLimAccA = emitLimAccSub(R14);
    const uint32_t subLimAccB = emitLimAccSub(R15);

    const uint32_t subRoundRax56 = em.len;
    if (constNoScaling) {
        em.mov64(RCX, RAX);
        em.shr64Imm(RCX, 24);
        em.and32Imm(RCX, 1u);
        em.add64(RAX, RCX);
        em.add64Imm32(RAX, 0x007FFFFF);
        em.and64Imm32(RAX, ~0x00FFFFFF);
        em.ret();
    } else {
        em.test32Imm(RBP, Dsp56362::SR_RM | Dsp56362::SR_S0 | Dsp56362::SR_S1);
        const uint32_t jRoundCold = em.jccRel32Placeholder(0x5);
        em.add64Imm32(RAX, 0x00800000);
        em.test32Imm(RAX, 0x00FFFFFFu);
        const uint32_t jNotTieSub = em.jccRel32Placeholder(0x5);
        em.and64Imm32(RAX, ~0x01000000);
        em.patchRel32(jNotTieSub, em.len);
        em.and64Imm32(RAX, ~0x00FFFFFF);
        em.ret();
        em.patchRel32(jRoundCold, em.len);
        em.jmpRel32To(stubRoundCold);
    }

    auto emitModuloCalcCore = [&](uint8_t reg, bool updateRn, uint32_t& jColdBitRevOut) {
        em.test32(RDX, RDX);
        jColdBitRevOut = em.jccRel32Placeholder(0x4);
        em.and32(RDX, RAX);
        em.mov32(RDI, RAX);
        em.add32(RDI, RCX);
        em.load32(RCX, RBX, offMMod + int32_t(reg) * 4);
        em.add32(RDX, RCX);
        em.cmp32(RDI, RDX);
        const uint32_t jCheckLo = em.jccRel32Placeholder(0xE);
        em.add32Imm(RCX, 1);
        em.sub32(RDI, RCX);
        const uint32_t jWrapped = em.jmpRel32Placeholder();
        em.patchRel32(jCheckLo, em.len);
        em.sub32(RDX, RCX);
        em.cmp32(RDI, RDX);
        const uint32_t jInBounds = em.jccRel32Placeholder(0xD);
        em.add32Imm(RCX, 1);
        em.add32(RDI, RCX);
        em.patchRel32(jInBounds, em.len);
        em.patchRel32(jWrapped, em.len);
        em.and32Imm(RDI, Dsp56362::kMask24);
        if (updateRn) em.store32(RBX, offR + int32_t(reg) * 4, RDI);
    };

    uint32_t subAguOffsetMod[8]{};
    for (uint8_t rn = 0; rn < 8; ++rn) {
        subAguOffsetMod[rn] = em.len;
        uint32_t jBitRev = 0;
        emitModuloCalcCore(rn, false, jBitRev);
        em.mov32(RAX, RDI);
        em.ret();
        em.patchRel32(jBitRev, em.len);
        em.mov32(RDX, RCX);
        em.movImm32(RCX, rn);
        em.jmpRel32To(stubAguDisp);
    }

    uint32_t subEaMod[64]{};
    for (uint8_t eaMode = 0; eaMode < 64; ++eaMode) {
        const uint8_t mode = (eaMode >> 3) & 7u;
        const uint8_t reg  = eaMode & 7u;
        if (mode == 4u || mode == 6u) continue;
        subEaMod[eaMode] = em.len;
        if (mode == 3u || mode == 2u || mode == 7u) {
            em.movImm32(RCX, static_cast<uint32_t>((mode == 3u) ? 1 : -1));
        }
        uint32_t jBitRev = 0;
        emitModuloCalcCore(reg, mode != 5u, jBitRev);
        if (mode == 5u || mode == 7u) em.mov32(RAX, RDI);
        em.ret();
        em.patchRel32(jBitRev, em.len);
        em.movImm32(RCX, eaMode);
        em.jmpRel32To(stubAguStep);
    }

    // -------------------------------------------------------------------------
    // Composable Inline Instruction Emitters
    // -------------------------------------------------------------------------
    auto xyRegFor = [](uint8_t xyIdx) noexcept -> uint8_t {
        return static_cast<uint8_t>(R8 + (xyIdx & 3u));
    };

    auto emitLoadXySignExt64 = [&](uint8_t dst64, uint8_t xyIdx) {
        em.mov32(dst64, xyRegFor(xyIdx));
        em.shl64Imm(dst64, 40);
        em.sar64Imm(dst64, 40);
    };

    auto emitLimAccToEax = [&](uint8_t accReg) {
        em.callRel32To(accReg == R14 ? subLimAccA : subLimAccB);
    };

    // Read any 6-bit DSP register into 24-bit unsigned dst32 (usually EAX or EDI/EDX)
    auto emitReadReg24 = [&](uint8_t dst32, uint8_t regIdx) {
        if (regIdx >= Dsp56362::REG_X0 && regIdx <= Dsp56362::REG_Y1) {
            em.mov32(dst32, xyRegFor(regIdx - Dsp56362::REG_X0));
            return;
        }
        if (regIdx >= Dsp56362::REG_R0 && regIdx <= Dsp56362::REG_R7) {
            em.load32(dst32, RBX, offR + int32_t(regIdx - Dsp56362::REG_R0) * 4);
            return;
        }
        if (regIdx >= Dsp56362::REG_N0 && regIdx <= Dsp56362::REG_N7) {
            em.load32(dst32, RBX, offN + int32_t(regIdx - Dsp56362::REG_N0) * 4);
            return;
        }
        if (regIdx >= Dsp56362::REG_M0 && regIdx <= Dsp56362::REG_M7) {
            em.load32(dst32, RBX, offM + int32_t(regIdx - Dsp56362::REG_M0) * 4);
            return;
        }
        if (regIdx == Dsp56362::REG_A || regIdx == Dsp56362::REG_B) {
            emitLimAccToEax(regIdx == Dsp56362::REG_A ? R14 : R15);
            if (dst32 != RAX) em.mov32(dst32, RAX);
            return;
        }
        if (regIdx == Dsp56362::REG_A1 || regIdx == Dsp56362::REG_B1) {
            em.mov64(dst32, regIdx == Dsp56362::REG_A1 ? R14 : R15);
            em.shr64Imm(dst32, 24);
            em.and32Imm(dst32, Dsp56362::kMask24);
            return;
        }
        if (regIdx == Dsp56362::REG_A0 || regIdx == Dsp56362::REG_B0) {
            em.mov32(dst32, regIdx == Dsp56362::REG_A0 ? R14 : R15);
            em.and32Imm(dst32, Dsp56362::kMask24);
            return;
        }
        em.movImm32(RCX, regIdx);
        em.callRel32To(stubReadColdReg);
        if (dst32 != RAX) em.mov32(dst32, RAX);
    };

    // Write 24-bit value in src32 into any 6-bit DSP register (clobbers RAX, RCX, RDX)
    auto emitWriteReg24 = [&](uint8_t regIdx, uint8_t src32) {
        if (regIdx >= Dsp56362::REG_X0 && regIdx <= Dsp56362::REG_Y1) {
            const uint8_t dst = xyRegFor(regIdx - Dsp56362::REG_X0);
            if (dst != src32) em.mov32(dst, src32);
            em.and32Imm(dst, Dsp56362::kMask24);
            return;
        }
        if (regIdx >= Dsp56362::REG_R0 && regIdx <= Dsp56362::REG_R7) {
            if (src32 != RAX) em.mov32(RAX, src32);
            em.and32Imm(RAX, Dsp56362::kMask24);
            em.store32(RBX, offR + int32_t(regIdx - Dsp56362::REG_R0) * 4, RAX);
            return;
        }
        if (regIdx >= Dsp56362::REG_N0 && regIdx <= Dsp56362::REG_N7) {
            if (src32 != RAX) em.mov32(RAX, src32);
            em.and32Imm(RAX, Dsp56362::kMask24);
            em.store32(RBX, offN + int32_t(regIdx - Dsp56362::REG_N0) * 4, RAX);
            return;
        }
        if (regIdx >= Dsp56362::REG_M0 && regIdx <= Dsp56362::REG_M7) {
            const int32_t mIdx = int32_t(regIdx - Dsp56362::REG_M0);
            if (src32 != RDX) em.mov32(RDX, src32);
            em.and32Imm(RDX, Dsp56362::kMask24);
            em.mov32(RAX, RDX);
            em.not32(RAX);
            em.test32Imm(RAX, 0x0000FFFFu);
            const uint32_t jNonLinM = em.jccRel32Placeholder(0x5); // JNZ
            em.store32(RBX, offM + mIdx * 4, RDX);
            em.storeImm32(RBX, offMMask + mIdx * 4, 0xFFFFFFFFu);
            em.storeImm32(RBX, offMMod + mIdx * 4, 0u);
            const uint32_t jDoneM = em.jmpRel32Placeholder();
            em.patchRel32(jNonLinM, em.len);
            em.movImm32(RCX, static_cast<uint32_t>(mIdx));
            em.callRel32To(stubWriteMReg);
            em.patchRel32(jDoneM, em.len);
            return;
        }
        if (regIdx == Dsp56362::REG_A || regIdx == Dsp56362::REG_B) {
            const uint8_t acc = (regIdx == Dsp56362::REG_A) ? R14 : R15;
            em.mov32(acc, src32);
            em.shl64Imm(acc, 40);
            em.sar64Imm(acc, 16);
            return;
        }
        if (regIdx == Dsp56362::REG_A1 || regIdx == Dsp56362::REG_B1) {
            const uint8_t acc = (regIdx == Dsp56362::REG_A1) ? R14 : R15;
            em.mov32(RAX, src32);
            em.and32Imm(RAX, Dsp56362::kMask24);
            em.shl64Imm(RAX, 24);
            em.movImm64(RCX, ~0x0000FFFFFF000000ULL);
            em.emitRex(true, RCX, acc); em.emit8(0x21u); em.emit8(static_cast<uint8_t>(0xC0u | (RCX << 3) | (acc & 7u)));
            em.or64(acc, RAX);
            em.shl64Imm(acc, 8);
            em.sar64Imm(acc, 8);
            return;
        }
        if (regIdx == Dsp56362::REG_A0 || regIdx == Dsp56362::REG_B0) {
            const uint8_t acc = (regIdx == Dsp56362::REG_A0) ? R14 : R15;
            em.mov32(RAX, src32);
            em.and32Imm(RAX, Dsp56362::kMask24);
            em.and64Imm32(acc, ~int32_t(Dsp56362::kMask24));
            em.or64(acc, RAX);
            return;
        }
        if (src32 != RDX) em.mov32(RDX, src32);
        em.movImm32(RCX, regIdx);
        em.callRel32To(stubWriteColdReg);
    };

    // Compute (Rn + constDisp) with compile-time M specialization + fallthrough linear path
    auto emitAguOffsetConst = [&](uint8_t outAddr32, uint8_t rn, int32_t disp) {
        if (disp == 0) {
            em.load32(outAddr32, RBX, offR + int32_t(rn) * 4);
            return;
        }
        if (constMFlags_ & (1u << rn)) {
            const uint32_t m16 = compiledM_[rn] & 0xFFFFu;
            if (m16 == 0xFFFFu) {
                em.load32(outAddr32, RBX, offR + int32_t(rn) * 4);
                em.add32Imm(outAddr32, disp);
                em.and32Imm(outAddr32, Dsp56362::kMask24);
                return;
            }
            if (m16 >= 1u && m16 <= 0x7FFFu &&
                disp >= -static_cast<int32_t>(m16 + 1u) && disp <= static_cast<int32_t>(m16 + 1u)) {
                if ((m16 & (m16 + 1u)) == 0u) {
                    em.load32(RAX, RBX, offR + int32_t(rn) * 4);
                    em.mov32(RDX, RAX);
                    em.and32Imm(RDX, Dsp56362::kMask24 & ~m16);
                    em.add32Imm(RAX, disp);
                    em.and32Imm(RAX, m16);
                    em.or32(RAX, RDX);
                    if (outAddr32 != RAX) em.mov32(outAddr32, RAX);
                    return;
                }
                uint32_t p2 = 1u;
                while (p2 <= m16) p2 <<= 1;
                const uint32_t baseMask = ~(p2 - 1u);
                const int32_t span = static_cast<int32_t>(m16 + 1u);
                em.load32(RAX, RBX, offR + int32_t(rn) * 4);
                em.mov32(RDX, RAX);
                em.and32Imm(RDX, baseMask); // EDX = lo
                em.lea32Disp(RDI, RAX, disp); // EDI = next
                em.lea32Disp(RCX, RDX, static_cast<int32_t>(m16)); // ECX = hi
                em.lea32Disp(RAX, RDI, -span);
                em.cmp32(RDI, RCX);
                em.cmovcc32(0xF, RDI, RAX); // if (next > hi) next -= span
                em.lea32Disp(RAX, RDI, span);
                em.cmp32(RDI, RDX);
                em.cmovcc32(0xC, RDI, RAX); // if (next < lo) next += span
                em.and32Imm(RDI, Dsp56362::kMask24);
                if (outAddr32 != RDI) em.mov32(outAddr32, RDI);
                return;
            }
        }
        em.load32(RAX, RBX, offR + int32_t(rn) * 4);
        em.load32(RDX, RBX, offMMask + int32_t(rn) * 4);
        em.cmp32ImmS8(RDX, -1);
        const uint32_t jCold = em.jccRel32Placeholder(0x5); // JNE -> coldEm
        if (outAddr32 != RAX) em.mov32(outAddr32, RAX);
        em.add32Imm(outAddr32, disp);
        em.and32Imm(outAddr32, Dsp56362::kMask24);

        em.patchRel32(jCold, coldEm.len);
        coldEm.movImm32(RCX, static_cast<uint32_t>(disp));
        coldEm.callRel32To(subAguOffsetMod[rn & 7u]);
        if (outAddr32 != RAX) coldEm.mov32(outAddr32, RAX);
        coldEm.jmpRel32To(em.len);
    };

    // Compute EA (non-ext modes 0..5, 7) into 32-bit outAddr32 (preserves RSI!)
    auto emitEaNoExt = [&](uint8_t outAddr32, uint8_t eaMode) {
        const uint8_t mode = (eaMode >> 3) & 7u;
        const uint8_t reg  = eaMode & 7u;
        if (mode == 4u) {
            em.load32(outAddr32, RBX, offR + int32_t(reg) * 4);
            return;
        }
        if (mode == 6u) {
            em.movImm32(RCX, eaMode);
            em.callRel32To(stubAguStep);
            if (outAddr32 != RAX) em.mov32(outAddr32, RAX);
            return;
        }

        const bool updateRn = (mode != 5u);
        const bool returnNew = (mode == 5u || mode == 7u);
        const bool constDelta = (mode == 3u || mode == 2u || mode == 7u);
        const int32_t cDelta = (mode == 3u) ? 1 : -1;

        if (constMFlags_ & (1u << reg)) {
            const uint32_t m16 = compiledM_[reg] & 0xFFFFu;
            if (m16 == 0xFFFFu) {
                if (constDelta && !returnNew) {
                    em.load32(outAddr32, RBX, offR + int32_t(reg) * 4);
                    const uint8_t tmp = (outAddr32 == RDI) ? RAX : RDI;
                    em.lea32Disp(tmp, outAddr32, cDelta);
                    em.and32Imm(tmp, Dsp56362::kMask24);
                    em.store32(RBX, offR + int32_t(reg) * 4, tmp);
                    return;
                }
                em.load32(RAX, RBX, offR + int32_t(reg) * 4);
                if (!constDelta) {
                    em.load32(RCX, RBX, offN + int32_t(reg) * 4);
                    em.shl32Imm(RCX, 8);
                    em.sar32Imm(RCX, 8);
                    if (mode == 0u) em.neg32(RCX);
                }
                if (constDelta) em.lea32Disp(RDI, RAX, cDelta);
                else            { em.mov32(RDI, RAX); em.add32(RDI, RCX); }
                em.and32Imm(RDI, Dsp56362::kMask24);
                if (updateRn) em.store32(RBX, offR + int32_t(reg) * 4, RDI);
                const uint8_t resReg = returnNew ? RDI : RAX;
                if (outAddr32 != resReg) em.mov32(outAddr32, resReg);
                return;
            }
            if (m16 >= 1u && m16 <= 0x7FFFu && constDelta) {
                if ((m16 & (m16 + 1u)) == 0u) {
                    em.load32(RAX, RBX, offR + int32_t(reg) * 4);
                    em.mov32(RDX, RAX);
                    em.and32Imm(RDX, Dsp56362::kMask24 & ~m16);
                    em.lea32Disp(RDI, RAX, cDelta);
                    em.and32Imm(RDI, m16);
                    em.or32(RDI, RDX);
                    if (updateRn) em.store32(RBX, offR + int32_t(reg) * 4, RDI);
                    const uint8_t resReg = returnNew ? RDI : RAX;
                    if (outAddr32 != resReg) em.mov32(outAddr32, resReg);
                    return;
                }
                uint32_t p2 = 1u;
                while (p2 <= m16) p2 <<= 1;
                const uint32_t baseMask = ~(p2 - 1u);
                const int32_t span = static_cast<int32_t>(m16 + 1u);
                em.load32(RAX, RBX, offR + int32_t(reg) * 4);
                em.mov32(RDX, RAX);
                em.and32Imm(RDX, baseMask); // EDX = lo
                em.lea32Disp(RDI, RAX, cDelta); // EDI = next
                if (cDelta == 1) {
                    em.add32Imm(RDX, static_cast<int32_t>(m16)); // EDX = hi
                    em.lea32Disp(RCX, RDI, -span);
                    em.cmp32(RDI, RDX);
                    em.cmovcc32(0xF, RDI, RCX); // CMOVG
                } else {
                    em.lea32Disp(RCX, RDX, static_cast<int32_t>(m16));
                    em.cmp32(RDI, RCX);
                    const uint32_t jNotAbove = em.jccRel32Placeholder(0xE); // JLE
                    em.add32Imm(RDI, -span);
                    em.patchRel32(jNotAbove, em.len);
                    em.lea32Disp(RCX, RDI, span);
                    em.cmp32(RDI, RDX);
                    em.cmovcc32(0xC, RDI, RCX); // CMOVL
                }
                em.and32Imm(RDI, Dsp56362::kMask24);
                if (updateRn) em.store32(RBX, offR + int32_t(reg) * 4, RDI);
                const uint8_t resReg = returnNew ? RDI : RAX;
                if (outAddr32 != resReg) em.mov32(outAddr32, resReg);
                return;
            }
            if (m16 >= 1u && m16 <= 0x7FFFu) {
                em.load32(RAX, RBX, offR + int32_t(reg) * 4);
                if (!constDelta) {
                    em.load32(RCX, RBX, offN + int32_t(reg) * 4);
                    em.shl32Imm(RCX, 8);
                    em.sar32Imm(RCX, 8);
                    if (mode == 0u) em.neg32(RCX);
                }
                em.load32(RDX, RBX, offMMask + int32_t(reg) * 4);
                em.callRel32To(subEaMod[eaMode & 63u]);
                if (outAddr32 != RAX) em.mov32(outAddr32, RAX);
                return;
            }
        }

        em.load32(RAX, RBX, offR + int32_t(reg) * 4);
        if (!constDelta) {
            em.load32(RCX, RBX, offN + int32_t(reg) * 4);
            em.shl32Imm(RCX, 8);
            em.sar32Imm(RCX, 8);
            if (mode == 0u) em.neg32(RCX);
        }
        em.load32(RDX, RBX, offMMask + int32_t(reg) * 4);
        em.cmp32ImmS8(RDX, -1);
        const uint32_t jCold = em.jccRel32Placeholder(0x5); // JNE -> coldEm

        em.mov32(RDI, RAX);
        if (constDelta) em.add32Imm(RDI, cDelta);
        else            em.add32(RDI, RCX);
        em.and32Imm(RDI, Dsp56362::kMask24);
        if (updateRn) em.store32(RBX, offR + int32_t(reg) * 4, RDI);
        const uint8_t resReg = returnNew ? RDI : RAX;
        if (outAddr32 != resReg) em.mov32(outAddr32, resReg);

        em.patchRel32(jCold, coldEm.len);
        coldEm.callRel32To(subEaMod[eaMode & 63u]);
        if (outAddr32 != RAX) coldEm.mov32(outAddr32, RAX);
        coldEm.jmpRel32To(em.len);
    };

    auto emitReadMemConst = [&](uint8_t dst32, bool isY, uint32_t constAddr) {
        const uint32_t a24 = constAddr & Dsp56362::kMask24;
        if (a24 < 0xFFFF80u) {
            const int32_t byteOff = static_cast<int32_t>(a24 & (Dsp56362::kMemSize - 1u)) * 4;
            em.load32(dst32, isY ? R13 : R12, byteOff);
            return;
        }
        em.movImm32(RCX, a24);
        em.callRel32To(stubReadPeriphX);
        if (dst32 != RAX) em.mov32(dst32, RAX);
    };

    auto emitWriteMemConst = [&](bool isY, uint32_t constAddr, uint8_t src32) {
        const uint32_t a24 = constAddr & Dsp56362::kMask24;
        if (a24 < 0xFFFF80u) {
            const int32_t byteOff = static_cast<int32_t>(a24 & (Dsp56362::kMemSize - 1u)) * 4;
            if (src32 != RAX) em.mov32(RAX, src32);
            em.and32Imm(RAX, Dsp56362::kMask24);
            em.store32(isY ? R13 : R12, byteOff, RAX);
            return;
        }
        if (src32 != RDX) em.mov32(RDX, src32);
        em.movImm32(RCX, a24);
        em.callRel32To(stubWritePeriphX);
    };

    auto emitReadRamFast = [&](uint8_t dst32, bool isY, uint8_t addr32) {
        if (addr32 != RCX) em.mov32(RCX, addr32);
        em.and32Imm(RCX, Dsp56362::kMemSize - 1u);
        em.load32Idx4(dst32, isY ? R13 : R12, RCX);
    };

    auto emitWriteRamFast = [&](bool isY, uint8_t addr32, uint8_t src32) {
        uint8_t valReg = src32;
        if (valReg < R8 || valReg > R11) {
            if (valReg == addr32) {
                const uint8_t tmp = (addr32 == RAX) ? RDX : RAX;
                em.mov32(tmp, valReg);
                valReg = tmp;
            }
            em.and32Imm(valReg, Dsp56362::kMask24);
        }
        const uint8_t idxReg = (valReg == RCX) ? RDX : RCX;
        if (addr32 != idxReg) em.mov32(idxReg, addr32);
        em.and32Imm(idxReg, Dsp56362::kMemSize - 1u);
        em.store32Idx4(isY ? R13 : R12, idxReg, valReg);
    };

    auto emitReadMemDyn = [&](uint8_t dst32, bool isY, uint8_t addr32) {
        if (isY) {
            emitReadRamFast(dst32, true, addr32);
            return;
        }
        em.test32Imm(addr32, 0x00FFF000u);
        const uint32_t jNonLow = em.jccRel32Placeholder(0x5); // JNZ -> coldEm
        em.load32Idx4(dst32, R12, addr32);

        em.patchRel32(jNonLow, coldEm.len);
        coldEm.cmp32Imm(addr32, 0xFFFF80u);
        const uint32_t jPeriph = coldEm.jccRel32Placeholder(0x3); // JAE
        coldEm.mov32(RCX, addr32);
        coldEm.and32Imm(RCX, Dsp56362::kMemSize - 1u);
        coldEm.load32Idx4(dst32, R12, RCX);
        coldEm.jmpRel32To(em.len);

        coldEm.patchRel32(jPeriph, coldEm.len);
        if (addr32 != RCX) coldEm.mov32(RCX, addr32);
        coldEm.callRel32To(stubReadPeriphX);
        if (dst32 != RAX) coldEm.mov32(dst32, RAX);
        coldEm.jmpRel32To(em.len);
    };

    auto emitWriteMemDyn = [&](bool isY, uint8_t addr32, uint8_t src32) {
        if (isY) {
            emitWriteRamFast(true, addr32, src32);
            return;
        }
        uint8_t valReg = src32;
        if (valReg < R8 || valReg > R11) {
            if (valReg == addr32) {
                const uint8_t tmp = (addr32 == RAX) ? RDX : RAX;
                em.mov32(tmp, valReg);
                valReg = tmp;
            }
            em.and32Imm(valReg, Dsp56362::kMask24);
        }
        em.test32Imm(addr32, 0x00FFF000u);
        const uint32_t jNonLow = em.jccRel32Placeholder(0x5); // JNZ -> coldEm
        em.store32Idx4(R12, addr32, valReg);

        em.patchRel32(jNonLow, coldEm.len);
        coldEm.cmp32Imm(addr32, 0xFFFF80u);
        const uint32_t jPeriph = coldEm.jccRel32Placeholder(0x3); // JAE
        coldEm.mov32(RCX, addr32);
        coldEm.and32Imm(RCX, Dsp56362::kMemSize - 1u);
        coldEm.store32Idx4(R12, RCX, valReg);
        coldEm.jmpRel32To(em.len);

        coldEm.patchRel32(jPeriph, coldEm.len);
        if (valReg == RCX && addr32 == RDX) {
            coldEm.mov32(RAX, RCX);
            coldEm.mov32(RCX, RDX);
            coldEm.mov32(RDX, RAX);
        } else if (valReg == RCX) {
            coldEm.mov32(RDX, RCX);
            if (addr32 != RCX) coldEm.mov32(RCX, addr32);
        } else {
            if (addr32 != RCX) coldEm.mov32(RCX, addr32);
            if (valReg != RDX) coldEm.mov32(RDX, valReg);
        }
        coldEm.callRel32To(stubWritePeriphX);
        coldEm.jmpRel32To(em.len);
    };

    // Update N/Z/V (+ optional E/U) from 56-bit res56 in RAX
    auto emitFastCcrFromRax = [&](uint8_t ccrMask) {
        if ((ccrMask & 3u) == 0u) return;
        const uint32_t clr = Dsp56362::SR_N | Dsp56362::SR_Z | Dsp56362::SR_V
                           | ((ccrMask & 2u) ? (Dsp56362::SR_E | Dsp56362::SR_U) : 0u);
        em.and32Imm(RBP, ~clr);
        em.test64(RAX, RAX);
        em.setcc(0x4, RCX); // Z
        em.setcc(0x8, RDX); // S (N)
        em.movzxByteTo32(RCX, RCX);
        em.movzxByteTo32(RDX, RDX);
        em.shl32Imm(RCX, 2); // SR_Z = 4
        em.shl32Imm(RDX, 3); // SR_N = 8
        em.or32(RBP, RCX);
        em.or32(RBP, RDX);
        if (ccrMask & 2u) {
            em.callRel32To(subUpdateEu);
        }
    };

    auto emitRoundRax56 = [&]() {
        em.callRel32To(subRoundRax56);
    };

    // Branch on DSP56300 4-bit condition code `cc`: jumps to `jOut` placeholder if condition is FALSE!
    auto emitSkipIfCondFalse = [&](uint8_t cc) -> uint32_t {
        switch (cc & 0xFu) {
            case 0x0: // CC (!C) -> skip if C != 0 (JNZ)
                em.test32Imm(RBP, Dsp56362::SR_C);
                return em.jccRel32Placeholder(0x5);
            case 0x8: // CS (C) -> skip if C == 0 (JZ)
                em.test32Imm(RBP, Dsp56362::SR_C);
                return em.jccRel32Placeholder(0x4);
            case 0x2: // NE (!Z) -> skip if Z != 0 (JNZ)
                em.test32Imm(RBP, Dsp56362::SR_Z);
                return em.jccRel32Placeholder(0x5);
            case 0xA: // EQ (Z) -> skip if Z == 0 (JZ)
                em.test32Imm(RBP, Dsp56362::SR_Z);
                return em.jccRel32Placeholder(0x4);
            case 0x3: // PL (!N) -> skip if N != 0 (JNZ)
                em.test32Imm(RBP, Dsp56362::SR_N);
                return em.jccRel32Placeholder(0x5);
            case 0xB: // MI (N) -> skip if N == 0 (JZ)
                em.test32Imm(RBP, Dsp56362::SR_N);
                return em.jccRel32Placeholder(0x4);
            case 0x5: // EC (!E) -> skip if E != 0
                em.test32Imm(RBP, Dsp56362::SR_E);
                return em.jccRel32Placeholder(0x5);
            case 0xD: // ES (E) -> skip if E == 0
                em.test32Imm(RBP, Dsp56362::SR_E);
                return em.jccRel32Placeholder(0x4);
            case 0x6: // LC (!L) -> skip if L != 0
                em.test32Imm(RBP, Dsp56362::SR_L);
                return em.jccRel32Placeholder(0x5);
            case 0xE: // LS (L) -> skip if L == 0
                em.test32Imm(RBP, Dsp56362::SR_L);
                return em.jccRel32Placeholder(0x4);
            case 0x1:   // GE (N == V)
            case 0x9: { // LT (N != V)
                em.mov32(RAX, RBP);
                em.emitRex(false, 0, RAX); em.emit8(0xC1u); em.emit8(0xE8u); em.emit8(2); // shr eax, 2 (N->bit1)
                em.emitRex(false, RBP, RAX); em.emit8(0x31u); em.emit8(0xE8u);             // xor eax, ebp (bit1 = N^V)
                em.test32Imm(RAX, Dsp56362::SR_V);
                return em.jccRel32Placeholder((cc & 0xFu) == 0x1 ? 0x5 : 0x4);
            }
            case 0x7:   // GT (!Z && N == V)
            case 0xF: { // LE (Z || N != V)
                em.mov32(RAX, RBP);
                em.emitRex(false, 0, RAX); em.emit8(0xC1u); em.emit8(0xE8u); em.emit8(2);
                em.emitRex(false, RBP, RAX); em.emit8(0x31u); em.emit8(0xE8u);
                em.and32Imm(RAX, Dsp56362::SR_V);
                em.mov32(RCX, RBP);
                em.and32Imm(RCX, Dsp56362::SR_Z);
                em.or32(RAX, RCX); // nonzero iff (Z || N != V) == LE!
                em.test32Imm(RAX, Dsp56362::SR_Z | Dsp56362::SR_V);
                return em.jccRel32Placeholder((cc & 0xFu) == 0x7 ? 0x5 : 0x4);
            }
            case 0x4:   // NN: !(Z || (!U && !E))
            case 0xC: { // NR:  (Z || (!U && !E))
                // (!U && !E) <-> (SR & (SR_U | SR_E)) == 0
                em.mov32(RAX, RBP);
                em.and32Imm(RAX, Dsp56362::SR_U | Dsp56362::SR_E);
                em.setcc(0x4, RAX); // AL = 1 iff (!U && !E)
                em.movzxByteTo32(RAX, RAX);
                em.mov32(RCX, RBP);
                em.and32Imm(RCX, Dsp56362::SR_Z);
                em.or32(RAX, RCX);  // nonzero iff NR!
                em.test32Imm(RAX, 0xFFu);
                return em.jccRel32Placeholder((cc & 0xFu) == 0x4 ? 0x5 : 0x4);
            }
        }
        return em.jccRel32Placeholder(0x5);
    };

    // Evaluate Parallel ALU into RSI (without mutating R14/R15 yet!) and return {wroteA, wroteB}.
    // Returns false if AluKind::Generic (caller delegates whole slot to stubExecFallback).
    struct AluEmitInfo { bool ok = true; bool wA = false; bool wB = false; };
    auto emitParallelAluToRsi = [&](const Dsp56362::DecodedOp& dec, bool allowCcr) -> AluEmitInfo {
        const uint8_t ccrMask = allowCcr ? dec.needCcr : 0u;
        switch (dec.aluKind) {
            case Dsp56362::AluKind::Nop:
                return { true, false, false };

            case Dsp56362::AluKind::Mpy: {
                const uint8_t meta = dec.aluMeta;
                const int dIdx = meta & 1;
                emitLoadXySignExt64(RAX, static_cast<uint8_t>((meta >> 4) & 3u));
                emitLoadXySignExt64(RCX, static_cast<uint8_t>((meta >> 6) & 3u));
                em.imul64(RAX, RCX);
                em.shl64Imm(RAX, 1);
                if (meta & 2u) em.neg64(RAX);
                if ((meta & 8u) == 0u) {
                    if (meta & 4u) emitRoundRax56();
                    em.mov64(RSI, RAX);
                    if (allowCcr && (ccrMask & 3u)) emitFastCcrFromRax(ccrMask);
                    return { true, dIdx == 0, dIdx != 0 };
                }
                em.add64(RAX, dIdx == 0 ? R14 : R15);
                if (meta & 4u) emitRoundRax56();
                em.mov64(RSI, RAX);
                em.shl64Imm(RSI, 8);
                em.sar64Imm(RSI, 8);
                if (allowCcr) {
                    if (ccrMask & 3u) {
                        em.mov64(RDI, RAX);
                        em.mov64(RAX, RSI);
                        emitFastCcrFromRax(ccrMask);
                        em.cmp64(RDI, RSI);
                        const uint32_t jNoOvf = em.jccRel32Placeholder(0x4); // JE
                        em.or32Imm(RBP, Dsp56362::SR_V | (trackSrL ? Dsp56362::SR_L : 0u));
                        em.patchRel32(jNoOvf, em.len);
                    } else if (trackSrL) {
                        em.cmp64(RAX, RSI);
                        const uint32_t jNoOvf = em.jccRel32Placeholder(0x4);
                        em.or32Imm(RBP, Dsp56362::SR_L);
                        em.patchRel32(jNoOvf, em.len);
                    }
                }
                return { true, dIdx == 0, dIdx != 0 };
            }

            case Dsp56362::AluKind::AddSubAcc:
            case Dsp56362::AluKind::AddSubXy:
            case Dsp56362::AluKind::AddSubPair: {
                const uint8_t meta = dec.aluMeta;
                const int dIdx = meta & 1;
                const bool isSub  = (meta & 2u) != 0;
                const bool isXy   = (dec.aluKind == Dsp56362::AluKind::AddSubXy);
                const bool isPair = (dec.aluKind == Dsp56362::AluKind::AddSubPair);
                const bool isCmp  = (meta & 8u) != 0;
                const uint8_t effMask = (allowCcr && isCmp && ccrMask == 0u) ? 0x1u : ccrMask;

                if ((!allowCcr || (effMask == 0u && !trackSrL)) && !isCmp) {
                    em.mov64(RSI, dIdx == 0 ? R14 : R15);
                    if (isPair) {
                        const bool pairY = (meta & 16u) != 0;
                        em.mov32(RCX, pairY ? R11 : R9);
                        em.shl64Imm(RCX, 40);
                        em.sar64Imm(RCX, 16);
                        em.mov32(RDX, pairY ? R10 : R8);
                        em.or64(RCX, RDX);
                        if (isSub) em.sub64(RSI, RCX);
                        else       em.add64(RSI, RCX);
                    } else if (!isXy) {
                        if (isSub) em.sub64(RSI, dIdx == 0 ? R15 : R14);
                        else       em.add64(RSI, dIdx == 0 ? R15 : R14);
                    } else {
                        em.mov32(RCX, xyRegFor(static_cast<uint8_t>((meta >> 4) & 3u)));
                        em.shl64Imm(RCX, 40);
                        em.sar64Imm(RCX, 16);
                        if (isSub) em.sub64(RSI, RCX);
                        else       em.add64(RSI, RCX);
                    }
                    em.shl64Imm(RSI, 8);
                    em.sar64Imm(RSI, 8);
                    return { true, dIdx == 0, dIdx != 0 };
                }

                em.mov64(RAX, dIdx == 0 ? R14 : R15);
                em.shl64Imm(RAX, 8);
                if (isPair) {
                    const bool pairY = (meta & 16u) != 0;
                    em.mov32(RCX, pairY ? R11 : R9); // hi = Y1 or X1
                    em.shl64Imm(RCX, 40);
                    em.sar64Imm(RCX, 8);
                    em.mov32(RDX, pairY ? R10 : R8); // lo = Y0 or X0
                    em.shl64Imm(RDX, 8);
                    em.or64(RCX, RDX);
                } else if (!isXy) {
                    em.mov64(RCX, dIdx == 0 ? R15 : R14);
                    em.shl64Imm(RCX, 8);
                } else {
                    em.mov32(RCX, xyRegFor(static_cast<uint8_t>((meta >> 4) & 3u)));
                    em.shl64Imm(RCX, 40);
                    em.sar64Imm(RCX, 8);
                }
                if (isSub) em.sub64(RAX, RCX);
                else       em.add64(RAX, RCX);

                if (!allowCcr) {
                    em.sar64Imm(RAX, 8);
                    em.mov64(RSI, RAX);
                } else if (effMask == 0u) {
                    const uint32_t jNoOvf = em.jccRel32Placeholder(0x1); // JNO
                    em.or32Imm(RBP, Dsp56362::SR_L);
                    em.patchRel32(jNoOvf, em.len);
                    em.sar64Imm(RAX, 8);
                    em.mov64(RSI, RAX);
                } else {
                    // Capture CF, OF, ZF, SF before modifying EFLAGS!
                    em.setcc(0x2, RCX); // CF
                    em.setcc(0x0, RDX); // OF
                    em.setcc(0x4, RSI); // ZF
                    em.setcc(0x8, RDI); // SF
                    em.movzxByteTo32(RCX, RCX);
                    em.movzxByteTo32(RDX, RDX);
                    em.movzxByteTo32(RSI, RSI);
                    em.movzxByteTo32(RDI, RDI);
                    em.sar64Imm(RAX, 8);

                    uint32_t clr = 0u;
                    if (effMask & 1u) clr |= (Dsp56362::SR_N | Dsp56362::SR_Z | Dsp56362::SR_V);
                    if (effMask & 2u) clr |= (Dsp56362::SR_E | Dsp56362::SR_U);
                    if (effMask & 4u) clr |= Dsp56362::SR_C;
                    if (clr != 0u) em.and32Imm(RBP, ~clr);

                    if (effMask & 4u) em.or32(RBP, RCX);
                    if (effMask & 1u) {
                        em.shl32Imm(RSI, 2); // SR_Z = 4
                        em.shl32Imm(RDI, 3); // SR_N = 8
                        em.or32(RBP, RSI);
                        em.or32(RBP, RDI);
                    }
                    // Overflow sets SR_L (and SR_V if NZV tracked)
                    em.test32Imm(RDX, 1u);
                    const uint32_t jNoOvf = em.jccRel32Placeholder(0x4); // JZ
                    em.or32Imm(RBP, Dsp56362::SR_L | ((effMask & 1u) ? Dsp56362::SR_V : 0u));
                    em.patchRel32(jNoOvf, em.len);

                    if (effMask & 2u) em.callRel32To(subUpdateEu);
                    em.mov64(RSI, RAX);
                }
                if (isCmp) return { true, false, false };
                return { true, dIdx == 0, dIdx != 0 };
            }

            case Dsp56362::AluKind::TfrAcc: {
                const int dIdx = dec.aluMeta & 1;
                em.mov64(RSI, dIdx == 0 ? R15 : R14);
                return { true, dIdx == 0, dIdx != 0 };
            }

            case Dsp56362::AluKind::TfrXy: {
                const int dIdx = dec.aluMeta & 1;
                em.mov32(RSI, xyRegFor(static_cast<uint8_t>((dec.aluMeta >> 4) & 3u)));
                em.shl64Imm(RSI, 40);
                em.sar64Imm(RSI, 16);
                return { true, dIdx == 0, dIdx != 0 };
            }

            case Dsp56362::AluKind::Clr: {
                const int dIdx = dec.aluMeta & 1;
                em.xor32(RSI, RSI);
                if (allowCcr && (ccrMask & 3u)) {
                    em.and32Imm(RBP, ~(Dsp56362::SR_N | Dsp56362::SR_E | Dsp56362::SR_V));
                    em.or32Imm(RBP, Dsp56362::SR_Z | Dsp56362::SR_U);
                }
                return { true, dIdx == 0, dIdx != 0 };
            }

            case Dsp56362::AluKind::Shift1: {
                const int dIdx = dec.aluMeta & 1;
                const bool isAsl = (dec.aluMeta & 2u) != 0;
                const uint8_t srcAcc = (dIdx == 0) ? R14 : R15;
                if (isAsl) {
                    em.mov64(RAX, srcAcc);
                    em.shl64Imm(RAX, 8);
                    em.add64(RAX, RAX); // << 1 at bit 63: CF = old bit 55, OF = bit55 ^ bit54!
                    if (allowCcr && ccrMask != 0u) {
                        em.setcc(0x2, RCX); // CF
                        em.setcc(0x0, RDX); // OF
                        em.movzxByteTo32(RCX, RCX);
                        em.movzxByteTo32(RDX, RDX);
                        // Pack CF (bit 0) and OF (bit 1) into RDI so emitFastCcrFromRax cannot clobber them!
                        em.shl32Imm(RDX, 1);
                        em.or32(RCX, RDX);
                        em.mov32(RDI, RCX);
                        em.sar64Imm(RAX, 8);
                        em.mov64(RSI, RAX);
                        if (ccrMask & 3u) emitFastCcrFromRax(ccrMask);
                        if (ccrMask & 4u) {
                            em.mov32(RCX, RDI);
                            em.and32Imm(RCX, 1u);
                            em.and32Imm(RBP, ~Dsp56362::SR_C);
                            em.or32(RBP, RCX);
                        }
                        em.test32Imm(RDI, 2u);
                        const uint32_t jNoOvf = em.jccRel32Placeholder(0x4);
                        em.or32Imm(RBP, Dsp56362::SR_L | ((ccrMask & 1u) ? Dsp56362::SR_V : 0u));
                        em.patchRel32(jNoOvf, em.len);
                    } else {
                        if (allowCcr && trackSrL) {
                            const uint32_t jNoOvf = em.jccRel32Placeholder(0x1); // JNO
                            em.or32Imm(RBP, Dsp56362::SR_L);
                            em.patchRel32(jNoOvf, em.len);
                        }
                        em.sar64Imm(RAX, 8);
                        em.mov64(RSI, RAX);
                    }
                } else {
                    em.mov64(RAX, srcAcc);
                    em.sar64Imm(RAX, 1); // CF = old bit 0!
                    if (allowCcr && (ccrMask & 4u)) {
                        em.setcc(0x2, RDI);
                        em.movzxByteTo32(RDI, RDI);
                    }
                    em.mov64(RSI, RAX);
                    if (allowCcr) {
                        if (ccrMask & 3u) emitFastCcrFromRax(ccrMask);
                        if (ccrMask & 4u) {
                            em.and32Imm(RBP, ~Dsp56362::SR_C);
                            em.or32(RBP, RDI);
                        }
                    }
                }
                return { true, dIdx == 0, dIdx != 0 };
            }

            case Dsp56362::AluKind::LsrLsl1: {
                const int dIdx = dec.aluMeta & 1;
                const bool isLsl = (dec.aluMeta & 2u) != 0;
                const uint8_t srcAcc = (dIdx == 0) ? R14 : R15;
                em.mov64(RAX, srcAcc);
                em.shr64Imm(RAX, 24);
                em.and32Imm(RAX, Dsp56362::kMask24);
                if (!isLsl) {
                    em.mov32(RDI, RAX);
                    em.and32Imm(RDI, 1u);
                    em.shr32Imm(RAX, 1);
                } else {
                    em.mov32(RDI, RAX);
                    em.shr32Imm(RDI, 23);
                    em.and32Imm(RDI, 1u);
                    em.add32(RAX, RAX);
                    em.and32Imm(RAX, Dsp56362::kMask24);
                }
                if (allowCcr && ccrMask != 0u) {
                    if (ccrMask & 1u) {
                        em.and32Imm(RBP, ~(Dsp56362::SR_N | Dsp56362::SR_Z | Dsp56362::SR_V));
                        em.test32(RAX, RAX);
                        em.setcc(0x4, RCX);
                        em.movzxByteTo32(RCX, RCX);
                        em.shl32Imm(RCX, 2);
                        em.or32(RBP, RCX);
                        if (isLsl) {
                            em.mov32(RCX, RAX);
                            em.shr32Imm(RCX, 20);
                            em.and32Imm(RCX, Dsp56362::SR_N);
                            em.or32(RBP, RCX);
                        }
                    }
                    if (ccrMask & 4u) {
                        em.and32Imm(RBP, ~Dsp56362::SR_C);
                        em.or32(RBP, RDI);
                    }
                }
                em.shl64Imm(RAX, 24);
                em.mov64(RSI, srcAcc);
                em.movImm64(RCX, ~0x0000FFFFFF000000ULL);
                em.and64(RSI, RCX);
                em.or64(RSI, RAX);
                return { true, dIdx == 0, dIdx != 0 };
            }

            case Dsp56362::AluKind::AbsNeg: {
                const int dIdx = dec.aluMeta & 1;
                const bool isNeg = (dec.aluMeta & 2u) != 0;
                const uint8_t srcAcc = (dIdx == 0) ? R14 : R15;
                if (!allowCcr || ((ccrMask & 3u) == 0u && !trackSrL)) {
                    em.mov64(RSI, srcAcc);
                    em.shl64Imm(RSI, 8);
                    if (!isNeg) {
                        em.mov64(RAX, RSI);
                        em.neg64(RAX);
                        em.test64(RSI, RSI);
                        em.cmovcc64(0x8, RSI, RAX);
                    } else {
                        em.neg64(RSI);
                    }
                    em.sar64Imm(RSI, 8);
                    return { true, dIdx == 0, dIdx != 0 };
                }
                em.mov64(RAX, srcAcc);
                em.shl64Imm(RAX, 8);
                em.xor32(RDI, RDI);
                if (!isNeg) {
                    em.test64(RAX, RAX);
                    const uint32_t jPos = em.jccRel32Placeholder(0x9); // JNS
                    em.neg64(RAX);
                    em.setcc(0x0, RDI); // SETO (-2^55)
                    em.movzxByteTo32(RDI, RDI);
                    em.patchRel32(jPos, em.len);
                } else {
                    em.neg64(RAX);
                    em.setcc(0x0, RDI);
                    em.movzxByteTo32(RDI, RDI);
                }
                em.sar64Imm(RAX, 8);
                em.mov64(RSI, RAX);
                if (allowCcr) {
                    if (ccrMask & 3u) emitFastCcrFromRax(ccrMask);
                    em.test32Imm(RDI, 1u);
                    const uint32_t jNoOvf = em.jccRel32Placeholder(0x4);
                    em.or32Imm(RBP, Dsp56362::SR_L | ((ccrMask & 1u) ? Dsp56362::SR_V : 0u));
                    em.patchRel32(jNoOvf, em.len);
                }
                return { true, dIdx == 0, dIdx != 0 };
            }

            case Dsp56362::AluKind::Cmpm: {
                if (!allowCcr) return { true, false, false };
                const uint8_t meta = dec.aluMeta;
                const int dIdx = meta & 1;
                const uint8_t effMask = (ccrMask == 0u) ? 0x1u : ccrMask;

                em.mov64(RAX, dIdx == 0 ? R14 : R15);
                em.mov64(RCX, RAX);
                em.neg64(RCX);
                em.test64(RAX, RAX);
                em.cmovcc64(0x8, RAX, RCX); // CMOVS: RAX = |accD| in [0, 2^55]

                if (meta & 4u) {
                    em.mov32(RCX, xyRegFor(static_cast<uint8_t>((meta >> 4) & 3u)));
                    em.shl64Imm(RCX, 40);
                    em.sar64Imm(RCX, 16);
                } else {
                    em.mov64(RCX, dIdx == 0 ? R15 : R14);
                }
                em.mov64(RDX, RCX);
                em.neg64(RDX);
                em.test64(RCX, RCX);
                em.cmovcc64(0x8, RCX, RDX); // CMOVS: RCX = |src| in [0, 2^55]

                em.sub64(RAX, RCX);         // CF = (|accD| < |src|), RAX = full
                em.setcc(0x2, RDI);         // CF
                em.movzxByteTo32(RDI, RDI);
                em.mov64(RSI, RAX);
                em.shl64Imm(RSI, 8);
                em.sar64Imm(RSI, 8);        // RSI = res56 = signExt56(full)
                em.cmp64(RAX, RSI);
                em.setcc(0x5, RDX);         // NE -> ovf = (full != res56)
                em.movzxByteTo32(RDX, RDX);
                em.shl32Imm(RDX, 1);
                em.or32(RDI, RDX);          // EDI: bit0=CF, bit1=ovf

                em.mov64(RAX, RSI);
                if (effMask & 3u) emitFastCcrFromRax(effMask);
                if (effMask & 4u) {
                    em.mov32(RCX, RDI);
                    em.and32Imm(RCX, 1u);
                    em.and32Imm(RBP, ~Dsp56362::SR_C);
                    em.or32(RBP, RCX);
                }
                em.test32Imm(RDI, 2u);
                const uint32_t jNoOvf = em.jccRel32Placeholder(0x4);
                em.or32Imm(RBP, Dsp56362::SR_L | ((effMask & 1u) ? Dsp56362::SR_V : 0u));
                em.patchRel32(jNoOvf, em.len);
                return { true, false, false };
            }

            case Dsp56362::AluKind::Maxm: {
                if (dec.aluMeta & 1u) {
                    em.mov64(RAX, R14);
                    em.mov64(RCX, RAX);
                    em.neg64(RCX);
                    em.test64(RAX, RAX);
                    em.cmovcc64(0x8, RAX, RCX);
                    em.mov64(RDX, R15);
                    em.mov64(RCX, RDX);
                    em.neg64(RCX);
                    em.test64(RDX, RDX);
                    em.cmovcc64(0x8, RDX, RCX);
                    em.cmp64(RAX, RDX);
                } else {
                    em.cmp64(R14, R15);
                }
                em.mov64(RSI, R15);
                em.cmovcc64(0xD, RSI, R14); // CMOVGE: if (A >= B) RSI = A
                if (allowCcr) {
                    em.setcc(0xD, RCX);     // SETGE
                    em.movzxByteTo32(RCX, RCX);
                    em.and32Imm(RBP, ~Dsp56362::SR_C);
                    em.or32(RBP, RCX);
                }
                return { true, false, true };
            }

            case Dsp56362::AluKind::Tst: {
                if (allowCcr && (ccrMask & 3u)) {
                    em.mov64(RAX, ((dec.aluMeta & 1u) == 0) ? R14 : R15);
                    emitFastCcrFromRax(ccrMask);
                }
                return { true, false, false };
            }

            case Dsp56362::AluKind::Rnd: {
                const int dIdx = dec.aluMeta & 1;
                em.mov64(RAX, dIdx == 0 ? R14 : R15);
                emitRoundRax56();
                em.mov64(RSI, RAX);
                em.shl64Imm(RSI, 8);
                em.sar64Imm(RSI, 8);
                if (allowCcr) {
                    if (ccrMask & 3u) {
                        em.mov64(RDI, RAX);
                        em.mov64(RAX, RSI);
                        emitFastCcrFromRax(ccrMask);
                        em.cmp64(RDI, RSI);
                        const uint32_t jNoOvf = em.jccRel32Placeholder(0x4);
                        em.or32Imm(RBP, Dsp56362::SR_V | Dsp56362::SR_L);
                        em.patchRel32(jNoOvf, em.len);
                    } else if (trackSrL) {
                        em.cmp64(RAX, RSI);
                        const uint32_t jNoOvf = em.jccRel32Placeholder(0x4);
                        em.or32Imm(RBP, Dsp56362::SR_L);
                        em.patchRel32(jNoOvf, em.len);
                    }
                }
                return { true, dIdx == 0, dIdx != 0 };
            }

            case Dsp56362::AluKind::Generic:
                return { false, false, false };
        }
        return { false, false, false };
    };

    auto regWritesA = [](uint8_t r) noexcept {
        return r == Dsp56362::REG_A || r == Dsp56362::REG_A0 || r == Dsp56362::REG_A1 || r == Dsp56362::REG_A2;
    };
    auto regWritesB = [](uint8_t r) noexcept {
        return r == Dsp56362::REG_B || r == Dsp56362::REG_B0 || r == Dsp56362::REG_B1 || r == Dsp56362::REG_B2;
    };

    auto emitPushStack = [&](uint8_t hiReg32, uint8_t loReg32) {
        em.loadZx8(RAX, RBX, offSp);
        em.and32Imm(RAX, 15u);
        if (hiReg32 != RCX) em.mov32(RCX, hiReg32);
        em.and32Imm(RCX, Dsp56362::kMask24);
        em.store32Idx4(RBX, RAX, RCX, offStackH);
        if (loReg32 != RCX) em.mov32(RCX, loReg32);
        em.and32Imm(RCX, Dsp56362::kMask24);
        em.store32Idx4(RBX, RAX, RCX, offStackL);
        em.loadZx8(RAX, RBX, offSp);
        em.add32Imm(RAX, 1);
        em.and32Imm(RAX, 15u);
        em.store8(RBX, offSp, RAX);
    };

    auto emitBudgetCheckIfBackward = [&](uint32_t curAddr, uint32_t targetPc) {
        if (targetPc > curAddr) return;
        em.subMem32Imm8(RSP, kStkBudget, 16);
        const uint32_t jOk = em.jccRel32Placeholder(0xF); // JG
        em.movImm32(RAX, targetPc);
        em.jmpRel32To(offExit);
        em.patchRel32(jOk, em.len);
    };

    // Collect up to 2 static JSR return-PC predictions per RTS slot so hot subroutines
    // (such as P:$0300, P:$0450, and filter/FM helpers) predict via direct JE instead of indirect JMP.
    struct RtsPred { uint8_t count = 0; uint16_t ret[2]{}; };
    std::vector<RtsPred> rtsPreds(kJitMaxPc);
    {
        std::vector<std::vector<uint16_t>> subCallers(kJitMaxPc);
        for (uint32_t a = 0; a < kJitMaxPc; ++a) {
            if (dsp.pMem[a] == 0u) continue;
            const auto& d = dsp.pCache[a];
            if (d.kind == Dsp56362::DecKind::Jsr12) {
                const uint32_t tgt = d.raw & 0xFFFu;
                const uint32_t retPc = (a + d.stepPc) & (Dsp56362::kMemSize - 1u);
                if (tgt < kJitMaxPc && retPc < kJitMaxPc)
                    subCallers[tgt].push_back(static_cast<uint16_t>(retPc));
            } else if (d.kind == Dsp56362::DecKind::JsrEa && (((d.a >> 3) & 7u) == 6u)) {
                const uint32_t tgt = dsp.pMem[(a + 1u) & (Dsp56362::kMemSize - 1u)] & (Dsp56362::kMemSize - 1u);
                const uint32_t retPc = (a + 2u) & (Dsp56362::kMemSize - 1u);
                if (tgt < kJitMaxPc && retPc < kJitMaxPc)
                    subCallers[tgt].push_back(static_cast<uint16_t>(retPc));
            }
        }
        std::vector<uint8_t> seen(kJitMaxPc, 0);
        std::vector<uint32_t> q;
        q.reserve(128);
        for (uint32_t entry = 0; entry < kJitMaxPc; ++entry) {
            if (subCallers[entry].empty()) continue;
            std::fill(seen.begin(), seen.end(), 0);
            q.clear();
            q.push_back(entry);
            seen[entry] = 1;
            auto pushVis = [&](uint32_t t) {
                if (t < kJitMaxPc && !seen[t]) { seen[t] = 1; q.push_back(t); }
            };
            for (size_t qi = 0; qi < q.size(); ++qi) {
                const uint32_t u = q[qi];
                const auto& d = dsp.pCache[u];
                if (d.kind == Dsp56362::DecKind::Rts) {
                    auto& rp = rtsPreds[u];
                    for (uint16_t rPc : subCallers[entry]) {
                        bool dup = false;
                        for (uint8_t k = 0; k < rp.count; ++k) if (rp.ret[k] == rPc) dup = true;
                        if (dup) continue;
                        if (rp.count < 2u) rp.ret[rp.count++] = rPc;
                        else { rp.count = 3u; break; }
                    }
                    continue;
                }
                if (d.kind == Dsp56362::DecKind::Jmp12) {
                    pushVis(d.raw & 0xFFFu);
                    continue;
                }
                if (d.kind == Dsp56362::DecKind::BraShort) {
                    int32_t rel = static_cast<int32_t>(((d.raw >> 1) & 0x1E0u) | (d.raw & 0x1Fu));
                    if (rel & 0x100) rel |= ~0x1FF;
                    pushVis(static_cast<uint32_t>(int32_t(u) + rel) & (Dsp56362::kMemSize - 1u));
                    continue;
                }
                if (d.kind == Dsp56362::DecKind::BraLong) {
                    const uint32_t ext = dsp.pMem[(u + 1u) & (Dsp56362::kMemSize - 1u)] & Dsp56362::kMask24;
                    const int32_t rel = static_cast<int32_t>(ext << 8) >> 8;
                    pushVis(static_cast<uint32_t>(int32_t(u) + rel) & (Dsp56362::kMemSize - 1u));
                    continue;
                }
                if (d.kind == Dsp56362::DecKind::Jcc12) {
                    pushVis(d.raw & 0xFFFu);
                } else if (d.kind == Dsp56362::DecKind::BccShort) {
                    int32_t rel = static_cast<int32_t>(((d.raw >> 1) & 0x1E0u) | (d.raw & 0x1Fu));
                    if (rel & 0x100) rel |= ~0x1FF;
                    pushVis(static_cast<uint32_t>(int32_t(u) + rel) & (Dsp56362::kMemSize - 1u));
                } else if (d.kind == Dsp56362::DecKind::BccLong) {
                    const uint32_t ext = dsp.pMem[(u + 1u) & (Dsp56362::kMemSize - 1u)] & Dsp56362::kMask24;
                    const int32_t rel = static_cast<int32_t>(ext << 8) >> 8;
                    pushVis(static_cast<uint32_t>(int32_t(u) + rel) & (Dsp56362::kMemSize - 1u));
                }
                const uint32_t step = (d.stepPc >= 1u && d.stepPc <= 2u) ? d.stepPc : 1u;
                pushVis(u + step);
            }
        }
    }

    // -------------------------------------------------------------------------
    // 4. Compile All P-RAM Slots [0 .. kJitMaxPc - 1]
    // -------------------------------------------------------------------------
    // Mark branch/jump/call/loop targets so 2-word extension slots not targeted by branches
    // can be skipped cleanly with zero extra jump instructions.
    std::vector<uint8_t> isTarget(kJitMaxPc, 0);
    for (uint32_t a = 0; a < kJitMaxPc; ++a) {
        if (isLoopCheckPc[a]) isTarget[a] = 1;
        const auto& d = dsp.pCache[a];
        if (d.kind == Dsp56362::DecKind::Jmp12 || d.kind == Dsp56362::DecKind::Jsr12 || d.kind == Dsp56362::DecKind::Jcc12) {
            const uint32_t t = d.raw & 0xFFFu;
            if (t < kJitMaxPc) isTarget[t] = 1;
        } else if (d.kind == Dsp56362::DecKind::BraShort || d.kind == Dsp56362::DecKind::BccShort) {
            int32_t rel = static_cast<int32_t>(((d.raw >> 1) & 0x1E0u) | (d.raw & 0x1Fu));
            if (rel & 0x100) rel |= ~0x1FF;
            const uint32_t t = static_cast<uint32_t>(int32_t(a) + rel) & (Dsp56362::kMemSize - 1u);
            if (t < kJitMaxPc) isTarget[t] = 1;
        } else if (d.kind == Dsp56362::DecKind::BraLong || d.kind == Dsp56362::DecKind::BccLong) {
            const uint32_t ext = dsp.pMem[(a + 1u) & (Dsp56362::kMemSize - 1u)] & Dsp56362::kMask24;
            const int32_t rel = static_cast<int32_t>(ext << 8) >> 8;
            const uint32_t t = static_cast<uint32_t>(int32_t(a) + rel) & (Dsp56362::kMemSize - 1u);
            if (t < kJitMaxPc) isTarget[t] = 1;
        } else if (d.kind == Dsp56362::DecKind::DoImm) {
            const uint32_t endAddr = dsp.pMem[(a + 1u) & (Dsp56362::kMemSize - 1u)] & (Dsp56362::kMemSize - 1u);
            if ((endAddr + 1u) < kJitMaxPc) isTarget[endAddr + 1u] = 1;
            if ((a + 2u) < kJitMaxPc) isTarget[a + 2u] = 1;
        } else if (d.kind == Dsp56362::DecKind::JsrEa && (((d.a >> 3) & 7u) == 6u)) {
            const uint32_t t = dsp.pMem[(a + 1u) & (Dsp56362::kMemSize - 1u)] & (Dsp56362::kMemSize - 1u);
            if (t < kJitMaxPc) isTarget[t] = 1;
        }
    }

    std::vector<uint32_t> pcCodeOff(kJitMaxPc, offExit);

    for (uint32_t addr = 0; addr < kJitMaxPc; ) {
        pcCodeOff[addr] = em.len;

        // Hardware DO loop-end check at addr == (la + 1)
        if (isLoopCheckPc[addr]) {
            em.test32Imm(RBP, Dsp56362::SR_LF);
            const uint32_t jNoLf = em.jccRel32Placeholder(0x4); // JZ
            em.cmpMem32Imm(RBX, offLa, (addr - 1u) & (Dsp56362::kMemSize - 1u));
            const uint32_t jNoMatch = em.jccRel32Placeholder(0x5); // JNE

            // Budget check on loop iteration
            em.subMem32Imm8(RSP, kStkBudget, 8);
            const uint32_t jBudgOk = em.jccRel32Placeholder(0xF); // JG
            em.movImm32(RAX, addr);
            em.jmpRel32To(offExit);
            em.patchRel32(jBudgOk, em.len);

            em.test32Imm(RBP, Dsp56362::SR_FV);
            const uint32_t jLoopBackFv = em.jccRel32Placeholder(0x5); // JNZ -> DO FOREVER loop back!
            em.load32(RAX, RBX, offLc);
            em.cmp32Imm(RAX, 1u);
            const uint32_t jPopLoop = em.jccRel32Placeholder(0x6); // JBE -> lc <= 1, pop loop!
            em.add32Imm(RAX, -1);
            em.store32(RBX, offLc, RAX);

            em.patchRel32(jLoopBackFv, em.len);
            em.loadZx8(RCX, RBX, offSp);
            em.add32Imm(RCX, -1);
            em.and32Imm(RCX, 15u);
            em.load32Idx4(RCX, RBX, RCX, offStackH);
            if (loopStartHint != nullptr && loopStartHint[addr] < kJitMaxPc) {
                em.cmp32Imm(RCX, loopStartHint[addr]);
                em.jccToDspPc(0x4, loopStartHint[addr]); // Predicted direct JE to loop start!
            }
            em.and32Imm(RCX, kJitMaxPc - 1u);
            em.load64(RAX, RSP, kStkPcEntries);
            em.load64Idx8(RAX, RAX, RCX);
            em.jmpReg64(RAX);

            // Pop completed DO loop: pop (dummyH, savedSr), pop (la, lc)
            em.patchRel32(jPopLoop, em.len);
            em.loadZx8(RAX, RBX, offSp);
            em.add32Imm(RAX, -1);
            em.and32Imm(RAX, 15u);
            em.load32Idx4(RCX, RBX, RAX, offStackL); // savedSr
            em.add32Imm(RAX, -1);
            em.and32Imm(RAX, 15u);
            em.store8(RBX, offSp, RAX);
            em.load32Idx4(RDX, RBX, RAX, offStackH); // outer la
            em.store32(RBX, offLa, RDX);
            em.load32Idx4(RDX, RBX, RAX, offStackL); // outer lc
            em.store32(RBX, offLc, RDX);
            em.and32Imm(RBP, ~(Dsp56362::SR_LF | Dsp56362::SR_FV));
            em.and32Imm(RCX, (Dsp56362::SR_LF | Dsp56362::SR_FV));
            em.or32(RBP, RCX);

            em.patchRel32(jNoMatch, em.len);
            em.patchRel32(jNoLf, em.len);
        }

        const auto& dec = dsp.pCache[addr];
        uint32_t wordsConsumed = 1u;

        auto emitFallbackHere = [&]() {
            em.movImm32(RCX, addr);
            em.jmpRel32To(stubExecFallback);
        };

        switch (dec.kind) {
            case Dsp56362::DecKind::Nop:
                break;

            case Dsp56362::DecKind::FastPm4RdX:
            case Dsp56362::DecKind::FastPm4RdY: {
                const bool isY = (dec.kind == Dsp56362::DecKind::FastPm4RdY);
                if (dec.c & 1u) {
                    const uint8_t eaMode = dec.b;
                    if (((eaMode >> 3) & 7u) == 6u) {
                        wordsConsumed = 2u;
                        const uint32_t extW = dsp.pMem[(addr + 1u) & (Dsp56362::kMemSize - 1u)] & Dsp56362::kMask24;
                        if (eaMode & 4u) {
                            em.movImm32(RAX, extW);
                            emitWriteReg24(dec.a, RAX);
                        } else {
                            emitReadMemConst(RAX, isY, extW);
                            emitWriteReg24(dec.a, RAX);
                        }
                    } else {
                        emitEaNoExt(RAX, eaMode);
                        emitReadMemDyn(RAX, isY, RAX);
                        emitWriteReg24(dec.a, RAX);
                    }
                } else {
                    emitReadMemConst(RAX, isY, dec.b);
                    emitWriteReg24(dec.a, RAX);
                }
                break;
            }

            case Dsp56362::DecKind::FastPm4WrX:
            case Dsp56362::DecKind::FastPm4WrY: {
                const bool isY = (dec.kind == Dsp56362::DecKind::FastPm4WrY);
                if (dec.c & 1u) {
                    const uint8_t eaMode = dec.b;
                    if (((eaMode >> 3) & 7u) == 6u) {
                        wordsConsumed = 2u;
                        const uint32_t extW = dsp.pMem[(addr + 1u) & (Dsp56362::kMemSize - 1u)] & Dsp56362::kMask24;
                        emitReadReg24(RAX, dec.a);
                        emitWriteMemConst(isY, extW, RAX);
                    } else {
                        emitEaNoExt(RDI, eaMode);
                        emitReadReg24(RAX, dec.a);
                        emitWriteMemDyn(isY, RDI, RAX);
                    }
                } else {
                    emitReadReg24(RAX, dec.a);
                    emitWriteMemConst(isY, dec.b, RAX);
                }
                break;
            }

            case Dsp56362::DecKind::FastPm2RegNoAlu: {
                if (dec.a >= Dsp56362::REG_X0 && dec.a <= Dsp56362::REG_Y1) {
                    emitWriteReg24(dec.b, xyRegFor(dec.a - Dsp56362::REG_X0));
                } else {
                    emitReadReg24(RAX, dec.a);
                    emitWriteReg24(dec.b, RAX);
                }
                break;
            }

            case Dsp56362::DecKind::FastAluMpy:
            case Dsp56362::DecKind::ParNone: {
                const auto alu = emitParallelAluToRsi(dec, true);
                if (!alu.ok) { emitFallbackHere(); break; }
                if (alu.wA) em.mov64(R14, RSI);
                if (alu.wB) em.mov64(R15, RSI);
                break;
            }

            case Dsp56362::DecKind::FastPm4Mpy:
            case Dsp56362::DecKind::ParPm4Single: {
                const auto alu = emitParallelAluToRsi(dec, true);
                if (!alu.ok) { emitFallbackHere(); break; }
                const uint8_t flags = dec.c;
                const bool isY = (flags & 4u) != 0;
                const bool isRead = (flags & 2u) != 0;
                const uint8_t reg = dec.a;
                if (flags & 1u) {
                    const uint8_t eaMode = dec.b;
                    if (((eaMode >> 3) & 7u) == 6u) {
                        wordsConsumed = 2u;
                        const uint32_t extW = dsp.pMem[(addr + 1u) & (Dsp56362::kMemSize - 1u)] & Dsp56362::kMask24;
                        if (isRead) {
                            if (eaMode & 4u) em.movImm32(RAX, extW);
                            else             emitReadMemConst(RAX, isY, extW);
                            emitWriteReg24(reg, RAX);
                        } else {
                            emitReadReg24(RAX, reg);
                            emitWriteMemConst(isY, extW, RAX);
                        }
                    } else if (isRead) {
                        emitEaNoExt(RAX, eaMode);
                        emitReadMemDyn(RAX, isY, RAX);
                        emitWriteReg24(reg, RAX);
                    } else {
                        emitEaNoExt(RDI, eaMode);
                        emitReadReg24(RAX, reg);
                        emitWriteMemDyn(isY, RDI, RAX);
                    }
                } else if (isRead) {
                    emitReadMemConst(RAX, isY, dec.b);
                    emitWriteReg24(reg, RAX);
                } else {
                    emitReadReg24(RAX, reg);
                    emitWriteMemConst(isY, dec.b, RAX);
                }
                if (alu.wA && !(isRead && regWritesA(reg))) em.mov64(R14, RSI);
                if (alu.wB && !(isRead && regWritesB(reg))) em.mov64(R15, RSI);
                break;
            }

            case Dsp56362::DecKind::FastPm8NoAlu:
            case Dsp56362::DecKind::FastPm8Mpy:
            case Dsp56362::DecKind::ParPm8Dual: {
                AluEmitInfo alu{ true, false, false };
                if (dec.kind != Dsp56362::DecKind::FastPm8NoAlu) {
                    alu = emitParallelAluToRsi(dec, true);
                    if (!alu.ok) { emitFallbackHere(); break; }
                }
                const bool rx = (dec.d & 0x40u) != 0;
                const bool ry = (dec.d & 0x80u) != 0;
                const uint8_t r1 = dec.a;
                const uint8_t r2 = dec.b;

                if (rx && ry) {
                    emitEaNoExt(RCX, dec.c);
                    if (r1 >= Dsp56362::REG_X0 && r1 <= Dsp56362::REG_X1) {
                        emitReadRamFast(xyRegFor(r1 - Dsp56362::REG_X0), false, RCX);
                    } else {
                        emitReadRamFast(RAX, false, RCX);
                        emitWriteReg24(r1, RAX);
                    }
                    emitEaNoExt(RCX, static_cast<uint8_t>(dec.d & 0x3Fu));
                    if (r2 >= Dsp56362::REG_Y0 && r2 <= Dsp56362::REG_Y1) {
                        emitReadRamFast(xyRegFor(r2 - Dsp56362::REG_X0), true, RCX);
                    } else {
                        emitReadRamFast(RAX, true, RCX);
                        emitWriteReg24(r2, RAX);
                    }
                    const bool mA = (r1 == Dsp56362::REG_A) || (r2 == Dsp56362::REG_A);
                    const bool mB = (r1 == Dsp56362::REG_B) || (r2 == Dsp56362::REG_B);
                    if (alu.wA && !mA) em.mov64(R14, RSI);
                    if (alu.wB && !mB) em.mov64(R15, RSI);
                    break;
                }

                if (!rx && ry) {
                    emitEaNoExt(RDI, dec.c);
                    if (r1 >= Dsp56362::REG_X0 && r1 <= Dsp56362::REG_Y1) {
                        emitWriteRamFast(false, RDI, xyRegFor(r1 - Dsp56362::REG_X0));
                    } else {
                        emitReadReg24(RAX, r1);
                        emitWriteRamFast(false, RDI, RAX);
                    }
                    emitEaNoExt(RCX, static_cast<uint8_t>(dec.d & 0x3Fu));
                    if (r2 >= Dsp56362::REG_Y0 && r2 <= Dsp56362::REG_Y1) {
                        emitReadRamFast(xyRegFor(r2 - Dsp56362::REG_X0), true, RCX);
                    } else {
                        emitReadRamFast(RAX, true, RCX);
                        emitWriteReg24(r2, RAX);
                    }
                    if (alu.wA && r2 != Dsp56362::REG_A) em.mov64(R14, RSI);
                    if (alu.wB && r2 != Dsp56362::REG_B) em.mov64(R15, RSI);
                    break;
                }

                if (rx && !ry && r1 != r2) {
                    emitEaNoExt(RCX, dec.c);
                    if (r1 >= Dsp56362::REG_X0 && r1 <= Dsp56362::REG_X1) {
                        emitReadRamFast(xyRegFor(r1 - Dsp56362::REG_X0), false, RCX);
                    } else {
                        emitReadRamFast(RAX, false, RCX);
                        emitWriteReg24(r1, RAX);
                    }
                    emitEaNoExt(RDI, static_cast<uint8_t>(dec.d & 0x3Fu));
                    if (r2 >= Dsp56362::REG_X0 && r2 <= Dsp56362::REG_Y1) {
                        emitWriteRamFast(true, RDI, xyRegFor(r2 - Dsp56362::REG_X0));
                    } else {
                        emitReadReg24(RAX, r2);
                        emitWriteRamFast(true, RDI, RAX);
                    }
                    if (alu.wA && r1 != Dsp56362::REG_A) em.mov64(R14, RSI);
                    if (alu.wB && r1 != Dsp56362::REG_B) em.mov64(R15, RSI);
                    break;
                }

                if (!rx && !ry) {
                    emitEaNoExt(RDI, dec.c);
                    if (r1 >= Dsp56362::REG_X0 && r1 <= Dsp56362::REG_Y1) {
                        emitWriteRamFast(false, RDI, xyRegFor(r1 - Dsp56362::REG_X0));
                    } else {
                        emitReadReg24(RAX, r1);
                        emitWriteRamFast(false, RDI, RAX);
                    }
                    emitEaNoExt(RDI, static_cast<uint8_t>(dec.d & 0x3Fu));
                    if (r2 >= Dsp56362::REG_X0 && r2 <= Dsp56362::REG_Y1) {
                        emitWriteRamFast(true, RDI, xyRegFor(r2 - Dsp56362::REG_X0));
                    } else {
                        emitReadReg24(RAX, r2);
                        emitWriteRamFast(true, RDI, RAX);
                    }
                    if (alu.wA) em.mov64(R14, RSI);
                    if (alu.wB) em.mov64(R15, RSI);
                    break;
                }

                emitEaNoExt(RAX, dec.c);
                em.store32(RSP, 40, RAX);
                emitEaNoExt(RAX, static_cast<uint8_t>(dec.d & 0x3Fu));
                em.store32(RSP, 44, RAX);

                if (rx) {
                    em.load32(RAX, RSP, 40);
                    emitReadMemDyn(RAX, false, RAX);
                } else {
                    emitReadReg24(RAX, r1);
                }
                em.store32(RSP, 48, RAX);

                if (ry) {
                    em.load32(RAX, RSP, 44);
                    emitReadMemDyn(RAX, true, RAX);
                } else {
                    emitReadReg24(RAX, r2);
                }
                em.store32(RSP, 52, RAX);

                em.load32(RAX, RSP, 48);
                if (rx) {
                    emitWriteReg24(r1, RAX);
                } else {
                    em.load32(RDI, RSP, 40);
                    emitWriteMemDyn(false, RDI, RAX);
                }

                em.load32(RAX, RSP, 52);
                if (ry) {
                    emitWriteReg24(r2, RAX);
                } else {
                    em.load32(RDI, RSP, 44);
                    emitWriteMemDyn(true, RDI, RAX);
                }

                const bool mA = (rx && r1 == Dsp56362::REG_A) || (ry && r2 == Dsp56362::REG_A);
                const bool mB = (rx && r1 == Dsp56362::REG_B) || (ry && r2 == Dsp56362::REG_B);
                if (alu.wA && !mA) em.mov64(R14, RSI);
                if (alu.wB && !mB) em.mov64(R15, RSI);
                break;
            }

            case Dsp56362::DecKind::ParPm2Reg: {
                const auto alu = emitParallelAluToRsi(dec, true);
                if (!alu.ok) { emitFallbackHere(); break; }
                emitReadReg24(RAX, dec.a);
                emitWriteReg24(dec.b, RAX);
                if (alu.wA && !regWritesA(dec.b)) em.mov64(R14, RSI);
                if (alu.wB && !regWritesB(dec.b)) em.mov64(R15, RSI);
                break;
            }

            case Dsp56362::DecKind::ParPm2Imm: {
                const auto alu = emitParallelAluToRsi(dec, true);
                if (!alu.ok) { emitFallbackHere(); break; }
                const uint8_t dst = dec.a;
                const bool isFrac = (dst >= Dsp56362::REG_X0 && dst <= Dsp56362::REG_Y1)
                                 || dst == Dsp56362::REG_A || dst == Dsp56362::REG_B;
                const uint32_t val = isFrac ? (uint32_t(dec.b) << 16) : uint32_t(dec.b);
                em.movImm32(RAX, val);
                emitWriteReg24(dst, RAX);
                if (alu.wA && !regWritesA(dst)) em.mov64(R14, RSI);
                if (alu.wB && !regWritesB(dst)) em.mov64(R15, RSI);
                break;
            }

            case Dsp56362::DecKind::ParPm2Ea: {
                const auto alu = emitParallelAluToRsi(dec, true);
                if (!alu.ok) { emitFallbackHere(); break; }
                emitEaNoExt(RAX, dec.a);
                if (alu.wA) em.mov64(R14, RSI);
                if (alu.wB) em.mov64(R15, RSI);
                break;
            }

            case Dsp56362::DecKind::ParIfcc: {
                if (dec.aluKind == Dsp56362::AluKind::Generic) { emitFallbackHere(); break; }
                const uint32_t jSkip = emitSkipIfCondFalse(dec.a);
                const auto alu = emitParallelAluToRsi(dec, dec.b != 0);
                if (alu.wA) em.mov64(R14, RSI);
                if (alu.wB) em.mov64(R15, RSI);
                em.patchRel32(jSkip, em.len);
                break;
            }

            case Dsp56362::DecKind::ParLMove: {
                if (dec.aluKind == Dsp56362::AluKind::Generic) { emitFallbackHere(); break; }
                const auto alu = emitParallelAluToRsi(dec, true);
                bool constAddr = false;
                uint32_t cAddr = 0;
                if (dec.c & 1u) {
                    const uint8_t eaMode = dec.b;
                    if (((eaMode >> 3) & 7u) == 6u) {
                        wordsConsumed = 2u;
                        constAddr = true;
                        cAddr = dsp.pMem[(addr + 1u) & (Dsp56362::kMemSize - 1u)] & Dsp56362::kMask24;
                    } else {
                        emitEaNoExt(RDI, eaMode);
                    }
                } else {
                    constAddr = true;
                    cAddr = dec.b;
                }

                bool mA = false, mB = false;
                if (dec.c & 2u) {
                    if (constAddr && (cAddr & Dsp56362::kMask24) >= 0xFFFF80u) {
                        emitReadMemConst(RAX, false, cAddr);
                        em.store32(RSP, 48, RAX);
                        emitReadMemConst(RDX, true, cAddr);
                        em.load32(RAX, RSP, 48);
                    } else if (constAddr) {
                        const int32_t byteOff = static_cast<int32_t>(cAddr & (Dsp56362::kMemSize - 1u)) * 4;
                        em.load32(RAX, R12, byteOff);
                        em.load32(RDX, R13, byteOff);
                    } else {
                        em.and32Imm(RDI, Dsp56362::kMemSize - 1u);
                        em.load32Idx4(RAX, R12, RDI);
                        em.load32Idx4(RDX, R13, RDI);
                    }
                    switch (dec.a) {
                        case 0:
                        case 1: {
                            const uint8_t acc = (dec.a == 0) ? R14 : R15;
                            em.shl64Imm(RAX, 24);
                            em.or64(RAX, RDX);
                            em.shr64Imm(acc, 48);
                            em.shl64Imm(acc, 48);
                            em.or64(acc, RAX);
                            em.shl64Imm(acc, 8);
                            em.sar64Imm(acc, 8);
                            if (dec.a == 0) mA = true; else mB = true;
                            break;
                        }
                        case 2: em.mov32(R9, RAX);  em.mov32(R8, RDX);  break;
                        case 3: em.mov32(R11, RAX); em.mov32(R10, RDX); break;
                        case 4:
                        case 5: {
                            const uint8_t acc = (dec.a == 4) ? R14 : R15;
                            em.shl64Imm(RAX, 40);
                            em.sar64Imm(RAX, 16);
                            em.or64(RAX, RDX);
                            em.mov64(acc, RAX);
                            if (dec.a == 4) mA = true; else mB = true;
                            break;
                        }
                        case 6:
                            em.shl64Imm(RAX, 40); em.sar64Imm(RAX, 16); em.mov64(R14, RAX);
                            em.shl64Imm(RDX, 40); em.sar64Imm(RDX, 16); em.mov64(R15, RDX);
                            mA = mB = true;
                            break;
                        case 7:
                            em.shl64Imm(RAX, 40); em.sar64Imm(RAX, 16); em.mov64(R15, RAX);
                            em.shl64Imm(RDX, 40); em.sar64Imm(RDX, 16); em.mov64(R14, RDX);
                            mA = mB = true;
                            break;
                    }
                } else {
                    auto emitLimAcc48ToRegs = [&](uint8_t accReg) {
                        em.mov64(RAX, accReg);
                        if (!constNoScaling) {
                            em.test32Imm(RBP, Dsp56362::SR_S0 | Dsp56362::SR_S1);
                            const uint32_t jNs = em.jccRel32Placeholder(0x4);
                            em.test32Imm(RBP, Dsp56362::SR_S1);
                            const uint32_t jS0 = em.jccRel32Placeholder(0x4);
                            em.shl64Imm(RAX, 1);
                            const uint32_t jSd = em.jmpRel32Placeholder();
                            em.patchRel32(jS0, em.len);
                            em.sar64Imm(RAX, 1);
                            em.patchRel32(jSd, em.len);
                            em.patchRel32(jNs, em.len);
                        }
                        em.mov64(RCX, RAX);
                        em.sar64Imm(RCX, 47);
                        em.add64Imm32(RCX, 1);
                        em.cmp64Imm8(RCX, 1);
                        const uint32_t jSat = em.jccRel32Placeholder(0x7); // JA -> coldEm
                        em.mov32(RDX, RAX);
                        em.and32Imm(RDX, Dsp56362::kMask24);
                        em.shr64Imm(RAX, 24);
                        em.and32Imm(RAX, Dsp56362::kMask24);
                        const uint32_t hotResume = em.len;

                        em.patchRel32(jSat, coldEm.len);
                        if (trackSrL) coldEm.or32Imm(RBP, Dsp56362::SR_L);
                        coldEm.test64(RAX, RAX);
                        coldEm.movImm32(RAX, 0x7FFFFFu);
                        coldEm.movImm32(RDX, 0xFFFFFFu);
                        coldEm.movImm32(RCX, 0x800000u);
                        coldEm.cmovs32(RAX, RCX);
                        coldEm.emit8(static_cast<uint8_t>(0xB8u + RCX));
                        coldEm.emit32(0u);
                        coldEm.cmovs32(RDX, RCX);
                        coldEm.jmpRel32To(hotResume);
                    };

                    if (!constAddr) em.and32Imm(RDI, Dsp56362::kMemSize - 1u);
                    switch (dec.a) {
                        case 0:
                        case 1: {
                            const uint8_t acc = (dec.a == 0) ? R14 : R15;
                            em.mov64(RAX, acc); em.shr64Imm(RAX, 24); em.and32Imm(RAX, Dsp56362::kMask24);
                            em.mov32(RDX, acc); em.and32Imm(RDX, Dsp56362::kMask24);
                            break;
                        }
                        case 2: em.mov32(RAX, R9);  em.mov32(RDX, R8);  break;
                        case 3: em.mov32(RAX, R11); em.mov32(RDX, R10); break;
                        case 4: emitLimAcc48ToRegs(R14); break;
                        case 5: emitLimAcc48ToRegs(R15); break;
                        case 6:
                            emitLimAccToEax(R14); em.mov32(RDX, RAX);
                            emitLimAccToEax(R15);
                            em.mov32(RCX, RDX); em.mov32(RDX, RAX); em.mov32(RAX, RCX);
                            break;
                        case 7:
                            emitLimAccToEax(R15); em.mov32(RDX, RAX);
                            emitLimAccToEax(R14);
                            em.mov32(RCX, RDX); em.mov32(RDX, RAX); em.mov32(RAX, RCX);
                            break;
                    }
                    if (constAddr && (cAddr & Dsp56362::kMask24) >= 0xFFFF80u) {
                        em.store32(RSP, 52, RDX);
                        emitWriteMemConst(false, cAddr, RAX);
                        em.load32(RAX, RSP, 52);
                        emitWriteMemConst(true, cAddr, RAX);
                    } else if (constAddr) {
                        const int32_t byteOff = static_cast<int32_t>(cAddr & (Dsp56362::kMemSize - 1u)) * 4;
                        em.store32(R12, byteOff, RAX);
                        em.store32(R13, byteOff, RDX);
                    } else {
                        em.store32Idx4(R12, RDI, RAX);
                        em.store32Idx4(R13, RDI, RDX);
                    }
                }
                if (alu.wA && !mA) em.mov64(R14, RSI);
                if (alu.wB && !mB) em.mov64(R15, RSI);
                break;
            }

            case Dsp56362::DecKind::ParPm1: {
                const auto alu = emitParallelAluToRsi(dec, true);
                if (!alu.ok) { emitFallbackHere(); break; }
                const uint32_t op = dec.raw;
                const bool memY = ((op >> 14) & 1u) != 0;
                const bool isRead = ((op >> 15) & 1u) != 0;
                const uint8_t eaMode = static_cast<uint8_t>((op >> 8) & 0x3Fu);
                const bool isExt = (((eaMode >> 3) & 7u) == 6u);
                uint32_t extW = 0;
                if (isExt) {
                    wordsConsumed = 2u;
                    extW = dsp.pMem[(addr + 1u) & (Dsp56362::kMemSize - 1u)] & Dsp56362::kMask24;
                } else {
                    emitEaNoExt(RDI, eaMode);
                }
                bool mA = false, mB = false;
                if (memY) {
                    static constexpr uint8_t kD2[4] = { Dsp56362::REG_Y0, Dsp56362::REG_Y1, Dsp56362::REG_A, Dsp56362::REG_B };
                    const uint8_t d2 = kD2[(op >> 16) & 3u];
                    const uint8_t s1 = static_cast<uint8_t>(Dsp56362::REG_A  + ((op >> 19) & 1u));
                    const uint8_t d1 = static_cast<uint8_t>(Dsp56362::REG_X0 + ((op >> 18) & 1u));
                    emitReadReg24(RAX, s1);
                    em.store32(RSP, 48, RAX);
                    if (isRead) {
                        if (isExt) {
                            if (eaMode & 4u) em.movImm32(RAX, extW);
                            else             emitReadMemConst(RAX, true, extW);
                        } else {
                            emitReadMemDyn(RAX, true, RDI);
                        }
                        em.store32(RSP, 52, RAX);
                        em.load32(RAX, RSP, 48);
                        emitWriteReg24(d1, RAX);
                        em.load32(RAX, RSP, 52);
                        emitWriteReg24(d2, RAX);
                        if (d2 == Dsp56362::REG_A) mA = true;
                        if (d2 == Dsp56362::REG_B) mB = true;
                    } else {
                        emitReadReg24(RAX, d2);
                        em.store32(RSP, 52, RAX);
                        em.load32(RAX, RSP, 48);
                        emitWriteReg24(d1, RAX);
                        em.load32(RAX, RSP, 52);
                        if (isExt) emitWriteMemConst(true, extW, RAX);
                        else       emitWriteMemDyn(true, RDI, RAX);
                    }
                } else {
                    static constexpr uint8_t kD1[4] = { Dsp56362::REG_X0, Dsp56362::REG_X1, Dsp56362::REG_A, Dsp56362::REG_B };
                    const uint8_t d1 = kD1[(op >> 18) & 3u];
                    const uint8_t s2 = static_cast<uint8_t>(Dsp56362::REG_A  + ((op >> 17) & 1u));
                    const uint8_t d2 = static_cast<uint8_t>(Dsp56362::REG_Y0 + ((op >> 16) & 1u));
                    emitReadReg24(RAX, s2);
                    em.store32(RSP, 48, RAX);
                    if (isRead) {
                        if (isExt) {
                            if (eaMode & 4u) em.movImm32(RAX, extW);
                            else             emitReadMemConst(RAX, false, extW);
                        } else {
                            emitReadMemDyn(RAX, false, RDI);
                        }
                        emitWriteReg24(d1, RAX);
                        if (d1 == Dsp56362::REG_A) mA = true;
                        if (d1 == Dsp56362::REG_B) mB = true;
                        em.load32(RAX, RSP, 48);
                        emitWriteReg24(d2, RAX);
                    } else {
                        emitReadReg24(RAX, d1);
                        if (isExt) emitWriteMemConst(false, extW, RAX);
                        else       emitWriteMemDyn(false, RDI, RAX);
                        em.load32(RAX, RSP, 48);
                        emitWriteReg24(d2, RAX);
                    }
                }
                if (alu.wA && !mA) em.mov64(R14, RSI);
                if (alu.wB && !mB) em.mov64(R15, RSI);
                break;
            }

            case Dsp56362::DecKind::ParPm0: {
                const auto alu = emitParallelAluToRsi(dec, true);
                if (!alu.ok) { emitFallbackHere(); break; }
                const uint8_t eaMode = dec.a;
                const bool isY = (dec.b & 1u) != 0;
                const bool isB = (dec.b & 2u) != 0;
                const bool isExt = (((eaMode >> 3) & 7u) == 6u);
                uint32_t extW = 0;
                if (isExt) {
                    wordsConsumed = 2u;
                    extW = dsp.pMem[(addr + 1u) & (Dsp56362::kMemSize - 1u)] & Dsp56362::kMask24;
                } else {
                    emitEaNoExt(RDI, eaMode);
                }
                emitLimAccToEax(isB ? R15 : R14);
                if (isExt) emitWriteMemConst(isY, extW, RAX);
                else       emitWriteMemDyn(isY, RDI, RAX);
                emitWriteReg24(isB ? Dsp56362::REG_B : Dsp56362::REG_A, isY ? R10 : R8);
                if (alu.wA && isB)  em.mov64(R14, RSI);
                if (alu.wB && !isB) em.mov64(R15, RSI);
                break;
            }

            case Dsp56362::DecKind::LuaOff7: {
                int32_t off7 = static_cast<int32_t>(dec.c);
                if (off7 & 0x40) off7 -= 128;
                emitAguOffsetConst(RAX, dec.a, off7);
                if (dec.b & 8u) em.store32(RBX, offN + int32_t(dec.b & 7u) * 4, RAX);
                else            em.store32(RBX, offR + int32_t(dec.b & 7u) * 4, RAX);
                break;
            }

            case Dsp56362::DecKind::MoveRnDisp: {
                int32_t off7 = static_cast<int32_t>(dec.c);
                if (off7 & 0x40) off7 -= 128;
                const bool isRead = (dec.d & 1u) != 0;
                const bool isY    = (dec.d & 2u) != 0;
                if (isRead) {
                    emitAguOffsetConst(RAX, dec.a, off7);
                    emitReadMemDyn(RAX, isY, RAX);
                    emitWriteReg24(dec.b, RAX);
                } else {
                    emitAguOffsetConst(RDI, dec.a, off7);
                    emitReadReg24(RAX, dec.b);
                    emitWriteMemDyn(isY, RDI, RAX);
                }
                break;
            }

            case Dsp56362::DecKind::MoveLongDisp: {
                wordsConsumed = 2u;
                const uint32_t ext = dsp.pMem[(addr + 1u) & (Dsp56362::kMemSize - 1u)] & Dsp56362::kMask24;
                const int32_t disp = static_cast<int32_t>(ext << 8) >> 8;
                const bool isRead = (dec.c & 1u) != 0;
                const bool isY    = (dec.c & 2u) != 0;
                if (isRead) {
                    emitAguOffsetConst(RAX, dec.a, disp);
                    emitReadMemDyn(RAX, isY, RAX);
                    emitWriteReg24(dec.b, RAX);
                } else {
                    emitAguOffsetConst(RDI, dec.a, disp);
                    emitReadReg24(RAX, dec.b);
                    emitWriteMemDyn(isY, RDI, RAX);
                }
                break;
            }

            case Dsp56362::DecKind::MulShift: {
                const uint8_t shift = dec.a;
                const int dIdx = (dec.c >> 3) & 1;
                const uint8_t kind = dec.c & 3u;
                emitLoadXySignExt64(RAX, dec.b);
                if (shift <= 24) em.shl64Imm(RAX, static_cast<uint8_t>(24 - shift));
                else             em.sar64Imm(RAX, static_cast<uint8_t>(shift - 24));
                if (dec.c & 4u) em.neg64(RAX);
                if (kind >= 2u) em.add64(RAX, dIdx == 0 ? R14 : R15);
                if (kind == 1u || kind == 3u) emitRoundRax56();
                em.mov64(RSI, RAX);
                em.shl64Imm(RSI, 8);
                em.sar64Imm(RSI, 8);
                if (dIdx == 0) em.mov64(R14, RSI); else em.mov64(R15, RSI);
                if (dec.needCcr & 3u) {
                    em.mov64(RDI, RAX);
                    em.mov64(RAX, RSI);
                    emitFastCcrFromRax(dec.needCcr);
                    em.cmp64(RDI, RSI);
                    const uint32_t jNoOvf = em.jccRel32Placeholder(0x4);
                    em.or32Imm(RBP, Dsp56362::SR_V | (trackSrL ? Dsp56362::SR_L : 0u));
                    em.patchRel32(jNoOvf, em.len);
                } else if (trackSrL) {
                    em.cmp64(RAX, RSI);
                    const uint32_t jNoOvf = em.jccRel32Placeholder(0x4);
                    em.or32Imm(RBP, Dsp56362::SR_L);
                    em.patchRel32(jNoOvf, em.len);
                }
                break;
            }

            case Dsp56362::DecKind::Mpyi: {
                wordsConsumed = 2u;
                const uint32_t imm24 = dsp.pMem[(addr + 1u) & (Dsp56362::kMemSize - 1u)] & Dsp56362::kMask24;
                const int64_t s1 = static_cast<int64_t>(static_cast<int32_t>(imm24 << 8) >> 8);
                const int dIdx = (dec.b >> 3) & 1;
                const uint8_t kind = dec.b & 3u;
                emitLoadXySignExt64(RAX, dec.a);
                em.movImm64(RCX, static_cast<uint64_t>(s1));
                em.imul64(RAX, RCX);
                em.shl64Imm(RAX, 1);
                if (dec.b & 4u) em.neg64(RAX);
                if (kind >= 2u) em.add64(RAX, dIdx == 0 ? R14 : R15);
                if (kind == 1u || kind == 3u) emitRoundRax56();
                em.mov64(RSI, RAX);
                em.shl64Imm(RSI, 8);
                em.sar64Imm(RSI, 8);
                if (dIdx == 0) em.mov64(R14, RSI); else em.mov64(R15, RSI);
                if (dec.needCcr & 3u) {
                    em.mov64(RDI, RAX);
                    em.mov64(RAX, RSI);
                    emitFastCcrFromRax(dec.needCcr);
                    em.cmp64(RDI, RSI);
                    const uint32_t jNoOvf = em.jccRel32Placeholder(0x4);
                    em.or32Imm(RBP, Dsp56362::SR_V | (trackSrL ? Dsp56362::SR_L : 0u));
                    em.patchRel32(jNoOvf, em.len);
                } else if (trackSrL) {
                    em.cmp64(RAX, RSI);
                    const uint32_t jNoOvf = em.jccRel32Placeholder(0x4);
                    em.or32Imm(RBP, Dsp56362::SR_L);
                    em.patchRel32(jNoOvf, em.len);
                }
                break;
            }

            case Dsp56362::DecKind::DmacMulti: {
                const uint8_t xy1 = dec.a & 3u;
                const uint8_t xy2 = (dec.a >> 2) & 3u;
                const bool v1U = (dec.b & 1u) != 0;
                const bool v2U = (dec.b & 2u) != 0;
                const bool neg = (dec.b & 4u) != 0;
                const int dIdx = (dec.b >> 3) & 1;
                const uint8_t accMode = (dec.b >> 4) & 3u;

                if (v1U) em.mov32(RAX, xyRegFor(xy1));
                else     emitLoadXySignExt64(RAX, xy1);
                if (v2U) em.mov32(RCX, xyRegFor(xy2));
                else     emitLoadXySignExt64(RCX, xy2);
                em.imul64(RAX, RCX);
                em.shl64Imm(RAX, 1);
                if (neg) em.neg64(RAX);
                if (accMode == 1u) {
                    em.add64(RAX, dIdx == 0 ? R14 : R15);
                } else if (accMode == 2u) {
                    em.mov64(RCX, dIdx == 0 ? R14 : R15);
                    em.sar64Imm(RCX, 24);
                    em.add64(RAX, RCX);
                }
                em.mov64(RSI, RAX);
                em.shl64Imm(RSI, 8);
                em.sar64Imm(RSI, 8);
                if (dIdx == 0) em.mov64(R14, RSI); else em.mov64(R15, RSI);
                if (dec.needCcr & 3u) {
                    em.mov64(RDI, RAX);
                    em.mov64(RAX, RSI);
                    emitFastCcrFromRax(dec.needCcr);
                    em.cmp64(RDI, RSI);
                    const uint32_t jNoOvf = em.jccRel32Placeholder(0x4);
                    em.or32Imm(RBP, Dsp56362::SR_V | (trackSrL ? Dsp56362::SR_L : 0u));
                    em.patchRel32(jNoOvf, em.len);
                } else if (trackSrL) {
                    em.cmp64(RAX, RSI);
                    const uint32_t jNoOvf = em.jccRel32Placeholder(0x4);
                    em.or32Imm(RBP, Dsp56362::SR_L);
                    em.patchRel32(jNoOvf, em.len);
                }
                break;
            }

            case Dsp56362::DecKind::Clb: {
                const uint8_t srcAcc = dec.a ? R15 : R14;
                const uint8_t dstAcc = dec.b ? R15 : R14;
                em.mov64(RAX, srcAcc);
                em.xor32(RCX, RCX);
                em.test64(RAX, RAX);
                const uint32_t jZero = em.jccRel32Placeholder(0x4);
                em.mov64(RDX, RAX);
                em.sar64Imm(RDX, 63);
                em.xor64(RAX, RDX);
                em.movImm32(RCX, static_cast<uint32_t>(-47));
                const uint32_t jAllOnes = em.jccRel32Placeholder(0x4);
                em.bsr64(RCX, RAX);
                em.add32Imm(RCX, -46);
                em.patchRel32(jAllOnes, em.len);
                em.patchRel32(jZero, em.len);
                em.shl64Imm(RCX, 32);
                em.sar64Imm(RCX, 8);
                em.mov64(dstAcc, RCX);
                if (dec.needCcr & 1u) {
                    em.and32Imm(RBP, ~(Dsp56362::SR_N | Dsp56362::SR_Z | Dsp56362::SR_V));
                    em.test64(RCX, RCX);
                    em.setcc(0x4, RAX);
                    em.setcc(0x8, RDX);
                    em.movzxByteTo32(RAX, RAX);
                    em.movzxByteTo32(RDX, RDX);
                    em.shl32Imm(RAX, 2);
                    em.shl32Imm(RDX, 3);
                    em.or32(RBP, RAX);
                    em.or32(RBP, RDX);
                }
                break;
            }

            case Dsp56362::DecKind::Normf: {
                const uint8_t accReg = dec.b ? R15 : R14;
                emitReadReg24(RCX, dec.a);
                em.shl32Imm(RCX, 8);
                em.sar32Imm(RCX, 8); // ECX = signed cnt
                em.mov64(RSI, accReg);
                em.xor32(RDI, RDI);  // EDI: bit0=carry, bit1=ovf
                em.test32(RCX, RCX);
                const uint32_t jNoShift = em.jccRel32Placeholder(0x4); // JZ
                const uint32_t jRight   = em.jccRel32Placeholder(0xF); // JG

                // cnt < 0: left shift by sh = -cnt
                em.neg32(RCX);
                em.cmp32Imm(RCX, 56u);
                const uint32_t jLeftBig = em.jccRel32Placeholder(0x3); // JAE
                em.mov64(RAX, RSI);
                em.add32Imm(RCX, 8);
                em.shl64Cl(RAX);
                em.sar64Imm(RAX, 8);
                em.add32Imm(RCX, -8); // restore ECX = sh (1..55)
                em.movImm32(RDX, 56u);
                em.sub32(RDX, RCX);
                em.mov32(RCX, RDX);   // ECX = 56 - sh
                em.mov64(RDX, RSI);
                em.shr64Cl(RDX);
                em.and32Imm(RDX, 1u);
                em.mov32(RDI, RDX);
                em.add32Imm(RCX, -1); // ECX = 55 - sh
                em.mov64(RDX, RSI);
                em.sar64Cl(RDX);
                em.add64Imm32(RDX, 1);
                em.cmp64Imm8(RDX, 1);
                const uint32_t jLeftDone1 = em.jccRel32Placeholder(0x6); // JBE -> no ovf
                em.or32Imm(RDI, 2u);
                const uint32_t jLeftDone2 = em.jmpRel32Placeholder();

                em.patchRel32(jLeftBig, em.len);
                em.xor32(RAX, RAX);
                em.cmp32Imm(RCX, 56u);
                const uint32_t jNot56 = em.jccRel32Placeholder(0x5);
                em.mov32(RDI, RSI);
                em.and32Imm(RDI, 1u);
                em.patchRel32(jNot56, em.len);
                em.test64(RSI, RSI);
                const uint32_t jLeftBigDone = em.jccRel32Placeholder(0x4);
                em.or32Imm(RDI, 2u);
                const uint32_t jLeftBigExit = em.jmpRel32Placeholder();

                // cnt > 0: arithmetic right shift by sh = cnt
                em.patchRel32(jRight, em.len);
                em.cmp32Imm(RCX, 56u);
                const uint32_t jRightBig = em.jccRel32Placeholder(0x3); // JAE
                em.mov64(RAX, RSI);
                em.sar64Cl(RAX);
                em.setcc(0x2, RDI); // CF = last bit shifted out!
                em.movzxByteTo32(RDI, RDI);
                const uint32_t jRightDone = em.jmpRel32Placeholder();

                em.patchRel32(jRightBig, em.len);
                em.mov64(RAX, RSI);
                em.sar64Imm(RAX, 63);
                em.mov32(RDI, RAX);
                em.and32Imm(RDI, 1u);
                const uint32_t jRightBigDone = em.jmpRel32Placeholder();

                em.patchRel32(jNoShift, em.len);
                em.mov64(RAX, RSI);

                em.patchRel32(jLeftDone1, em.len);
                em.patchRel32(jLeftDone2, em.len);
                em.patchRel32(jLeftBigDone, em.len);
                em.patchRel32(jLeftBigExit, em.len);
                em.patchRel32(jRightDone, em.len);
                em.patchRel32(jRightBigDone, em.len);

                em.mov64(accReg, RAX);
                if (dec.needCcr & 3u) emitFastCcrFromRax(dec.needCcr);
                if (dec.needCcr & 4u) {
                    em.mov32(RCX, RDI);
                    em.and32Imm(RCX, 1u);
                    em.and32Imm(RBP, ~Dsp56362::SR_C);
                    em.or32(RBP, RCX);
                }
                em.test32Imm(RDI, 2u);
                const uint32_t jNoOvf = em.jccRel32Placeholder(0x4);
                em.or32Imm(RBP, Dsp56362::SR_L | ((dec.needCcr & 1u) ? Dsp56362::SR_V : 0u));
                em.patchRel32(jNoOvf, em.len);
                break;
            }

            case Dsp56362::DecKind::Extractu: {
                emitReadReg24(RDI, dec.a);
                em.xor32(RAX, RAX);
                em.mov32(RDX, RDI);
                em.shr32Imm(RDX, 12);
                em.and32Imm(RDX, 0x3Fu); // EDX = width
                const uint32_t jZeroW = em.jccRel32Placeholder(0x4); // JZ
                em.mov32(RCX, RDI);
                em.and32Imm(RCX, 0x3Fu); // ECX = offset
                em.cmp32Imm(RCX, 56u);
                const uint32_t jBigOff = em.jccRel32Placeholder(0x3); // JAE
                em.mov64(RAX, (dec.b & 1u) ? R15 : R14);
                em.shl64Imm(RAX, 8);
                em.shr64Imm(RAX, 8);
                em.shr64Cl(RAX);
                em.cmp32Imm(RDX, 56u);
                const uint32_t jFullW = em.jccRel32Placeholder(0x3); // JAE
                em.mov32(RCX, RDX);
                em.movImm32(RSI, 1u);
                em.shl64Cl(RSI);
                em.add64Imm32(RSI, -1);
                em.and64(RAX, RSI);
                em.patchRel32(jFullW, em.len);
                em.shl64Imm(RAX, 8);
                em.sar64Imm(RAX, 8);
                em.patchRel32(jZeroW, em.len);
                em.patchRel32(jBigOff, em.len);

                em.mov64((dec.b & 2u) ? R15 : R14, RAX);
                if (dec.needCcr & 3u) emitFastCcrFromRax(dec.needCcr);
                if (dec.needCcr & 4u) em.and32Imm(RBP, ~Dsp56362::SR_C);
                break;
            }

            case Dsp56362::DecKind::MovecImm: {
                const uint8_t dst = dec.a;
                const uint32_t imm = dec.b;
                if (dst >= Dsp56362::REG_M0 && dst <= Dsp56362::REG_M7) {
                    const int32_t mIdx = int32_t(dst - Dsp56362::REG_M0);
                    uint32_t cMask = 0u;
                    if (imm != 0u) {
                        uint32_t p2 = 1u;
                        while (p2 <= imm) p2 <<= 1;
                        cMask = ~(p2 - 1u);
                    }
                    em.storeImm32(RBX, offM + mIdx * 4, imm);
                    em.storeImm32(RBX, offMMask + mIdx * 4, cMask);
                    em.storeImm32(RBX, offMMod + mIdx * 4, imm);
                } else {
                    em.movImm32(RAX, imm);
                    emitWriteReg24(dst, RAX);
                }
                break;
            }

            case Dsp56362::DecKind::MovecAa: {
                const bool isRead = (dec.c & 1u) != 0;
                const bool isY    = (dec.c & 2u) != 0;
                if (isRead) {
                    emitReadMemConst(RAX, isY, dec.b);
                    emitWriteReg24(dec.a, RAX);
                } else {
                    emitReadReg24(RAX, dec.a);
                    emitWriteMemConst(isY, dec.b, RAX);
                }
                break;
            }

            case Dsp56362::DecKind::MovepReg: {
                const uint32_t perAddr = 0xFFFF80u + uint32_t(dec.b);
                if (dec.c & 1u) {
                    emitReadReg24(RDX, dec.a);
                    em.movImm32(RCX, perAddr);
                    em.callRel32To(stubWritePeriphX);
                } else {
                    em.movImm32(RCX, perAddr);
                    em.callRel32To(stubReadPeriphX);
                    emitWriteReg24(dec.a, RAX);
                }
                break;
            }

            case Dsp56362::DecKind::FrameSyncBrclr: {
                wordsConsumed = 2u;
                em.movImm32(RCX, 0xFFFFB3u);
                em.callRel32To(stubReadPeriphX);
                em.test32Imm(RAX, 1u << 13);
                const uint32_t jCont = em.jccRel32Placeholder(0x5); // JNZ -> TFS=1, continue
                em.movImm32(RAX, 1u);
                em.store8(RBX, offWaitFr, RAX);
                em.movImm32(RAX, addr);
                em.jmpRel32To(offExit);
                em.patchRel32(jCont, em.len);
                break;
            }

            case Dsp56362::DecKind::MovepImmPp: {
                wordsConsumed = 2u;
                const uint32_t imm24 = dsp.pMem[(addr + 1u) & (Dsp56362::kMemSize - 1u)] & Dsp56362::kMask24;
                em.movImm32(RCX, 0xFFFF80u + uint32_t(dec.a));
                em.movImm32(RDX, imm24);
                em.callRel32To(stubWritePeriphX);
                break;
            }

            case Dsp56362::DecKind::BitOpConstAddr: {
                const uint8_t bit = dec.a & 0x1Fu;
                const uint8_t opKind = (dec.a >> 5) & 3u;
                const uint32_t mask = 1u << bit;
                const uint32_t cAddr = (dec.b >= 0x80u) ? (0xFFFF00u + uint32_t(dec.b)) : uint32_t(dec.b);
                const bool isY = (dec.c & 1u) != 0;
                emitReadMemConst(RAX, isY, cAddr);
                if (dec.needCcr & 4u) {
                    em.mov32(RCX, RAX);
                    em.shr32Imm(RCX, bit);
                    em.and32Imm(RCX, 1u);
                    em.and32Imm(RBP, ~Dsp56362::SR_C);
                    em.or32(RBP, RCX);
                }
                if (opKind != 3u) {
                    if (opKind == 0u) {
                        em.and32Imm(RAX, Dsp56362::kMask24 & ~mask);
                    } else if (opKind == 1u) {
                        em.or32Imm(RAX, mask);
                    } else {
                        em.movImm32(RCX, mask);
                        em.emitRex(false, RCX, RAX); em.emit8(0x31u); em.emit8(0xC8u);
                    }
                    emitWriteMemConst(isY, cAddr, RAX);
                }
                break;
            }

            case Dsp56362::DecKind::BitOpEa: {
                const uint8_t bit = dec.a & 0x1Fu;
                const uint8_t opKind = (dec.a >> 5) & 3u;
                const uint32_t mask = 1u << bit;
                const uint8_t eaMode = dec.b;
                const bool isY = (dec.c & 1u) != 0;
                const bool isExt = (((eaMode >> 3) & 7u) == 6u);
                uint32_t extW = 0;
                if (isExt) {
                    wordsConsumed = 2u;
                    extW = dsp.pMem[(addr + 1u) & (Dsp56362::kMemSize - 1u)] & Dsp56362::kMask24;
                    emitReadMemConst(RAX, isY, extW);
                } else {
                    emitEaNoExt(RSI, eaMode);
                    emitReadMemDyn(RAX, isY, RSI);
                }
                if (dec.needCcr & 4u) {
                    em.mov32(RCX, RAX);
                    em.shr32Imm(RCX, bit);
                    em.and32Imm(RCX, 1u);
                    em.and32Imm(RBP, ~Dsp56362::SR_C);
                    em.or32(RBP, RCX);
                }
                if (opKind != 3u) {
                    if (opKind == 0u) {
                        em.and32Imm(RAX, Dsp56362::kMask24 & ~mask);
                    } else if (opKind == 1u) {
                        em.or32Imm(RAX, mask);
                    } else {
                        em.movImm32(RCX, mask);
                        em.emitRex(false, RCX, RAX); em.emit8(0x31u); em.emit8(0xC8u);
                    }
                    if (isExt) emitWriteMemConst(isY, extW, RAX);
                    else       emitWriteMemDyn(isY, RSI, RAX);
                }
                break;
            }

            case Dsp56362::DecKind::AndiOri: {
                const uint32_t imm = dec.a;
                if (dec.b == 0u) {
                    if (dec.c) { em.or32Imm(RBP, imm << 8); em.and32Imm(RBP, 0xFBEFFFu); }
                    else       { em.and32Imm(RBP, ~0xFF00u | (imm << 8)); }
                } else if (dec.b == 1u) {
                    if (dec.c) { em.or32Imm(RBP, imm); em.and32Imm(RBP, 0xFBEFFFu); }
                    else       { em.and32Imm(RBP, ~0x00FFu | imm); }
                } else {
                    const uint32_t sh = (dec.b == 3u) ? 8u : 0u;
                    em.load32(RAX, RBX, offOmr);
                    if (dec.c) { em.or32Imm(RAX, imm << sh); em.and32Imm(RAX, 0xFFFFDFu); }
                    else       { em.and32Imm(RAX, ~(0xFFu << sh) | (imm << sh)); }
                    em.store32(RBX, offOmr, RAX);
                }
                break;
            }

            case Dsp56362::DecKind::ImmAlu: {
                uint32_t val24 = dec.c;
                if (dec.d) {
                    wordsConsumed = 2u;
                    val24 = dsp.pMem[(addr + 1u) & (Dsp56362::kMemSize - 1u)] & Dsp56362::kMask24;
                }
                const uint8_t opCode3 = dec.a;
                const uint8_t accReg = dec.b ? R15 : R14;
                if (opCode3 == 0u || opCode3 == 4u || opCode3 == 5u) {
                    const bool isSub = (opCode3 != 0u);
                    const bool isCmp = (opCode3 == 5u);
                    const uint8_t effMask = (isCmp && dec.needCcr == 0u) ? 0x1u : dec.needCcr;
                    const int64_t s56Sh8 = static_cast<int64_t>(static_cast<int32_t>(val24 << 8) >> 8) << 32;
                    em.mov64(RAX, accReg);
                    em.shl64Imm(RAX, 8);
                    em.movImm64(RCX, static_cast<uint64_t>(s56Sh8));
                    if (isSub) em.sub64(RAX, RCX);
                    else       em.add64(RAX, RCX);
                    if (effMask == 0u) {
                        const uint32_t jNoOvf = em.jccRel32Placeholder(0x1);
                        em.or32Imm(RBP, Dsp56362::SR_L);
                        em.patchRel32(jNoOvf, em.len);
                        em.sar64Imm(RAX, 8);
                        if (!isCmp) em.mov64(accReg, RAX);
                    } else {
                        em.setcc(0x2, RCX);
                        em.setcc(0x0, RDX);
                        em.setcc(0x4, RSI);
                        em.setcc(0x8, RDI);
                        em.movzxByteTo32(RCX, RCX);
                        em.movzxByteTo32(RDX, RDX);
                        em.movzxByteTo32(RSI, RSI);
                        em.movzxByteTo32(RDI, RDI);
                        em.sar64Imm(RAX, 8);
                        if (!isCmp) em.mov64(accReg, RAX);
                        uint32_t clr = 0u;
                        if (effMask & 1u) clr |= (Dsp56362::SR_N | Dsp56362::SR_Z | Dsp56362::SR_V);
                        if (effMask & 2u) clr |= (Dsp56362::SR_E | Dsp56362::SR_U);
                        if (effMask & 4u) clr |= Dsp56362::SR_C;
                        if (clr != 0u) em.and32Imm(RBP, ~clr);
                        if (effMask & 4u) em.or32(RBP, RCX);
                        if (effMask & 1u) {
                            em.shl32Imm(RSI, 2);
                            em.shl32Imm(RDI, 3);
                            em.or32(RBP, RSI);
                            em.or32(RBP, RDI);
                        }
                        em.test32Imm(RDX, 1u);
                        const uint32_t jNoOvf = em.jccRel32Placeholder(0x4);
                        em.or32Imm(RBP, Dsp56362::SR_L | ((effMask & 1u) ? Dsp56362::SR_V : 0u));
                        em.patchRel32(jNoOvf, em.len);
                        if (effMask & 2u) em.callRel32To(subUpdateEu);
                    }
                } else if (opCode3 == 2u || opCode3 == 3u || opCode3 == 6u) {
                    em.mov64(RAX, accReg);
                    em.shr64Imm(RAX, 24);
                    em.and32Imm(RAX, Dsp56362::kMask24);
                    if (opCode3 == 2u) {
                        em.or32Imm(RAX, val24 & Dsp56362::kMask24);
                    } else if (opCode3 == 6u) {
                        em.and32Imm(RAX, val24 & Dsp56362::kMask24);
                    } else {
                        em.movImm32(RCX, val24 & Dsp56362::kMask24);
                        em.emitRex(false, RCX, RAX); em.emit8(0x31u); em.emit8(0xC8u);
                    }
                    if (dec.needCcr & 1u) {
                        em.and32Imm(RBP, ~(Dsp56362::SR_N | Dsp56362::SR_Z | Dsp56362::SR_V));
                        em.test32(RAX, RAX);
                        em.setcc(0x4, RCX);
                        em.movzxByteTo32(RCX, RCX);
                        em.shl32Imm(RCX, 2);
                        em.or32(RBP, RCX);
                        em.mov32(RCX, RAX);
                        em.shr32Imm(RCX, 20);
                        em.and32Imm(RCX, Dsp56362::SR_N);
                        em.or32(RBP, RCX);
                    }
                    em.shl64Imm(RAX, 24);
                    em.movImm64(RCX, ~0x0000FFFFFF000000ULL);
                    em.and64(accReg, RCX);
                    em.or64(accReg, RAX);
                }
                break;
            }

            case Dsp56362::DecKind::BraLong: {
                wordsConsumed = 2u;
                const uint32_t ext = dsp.pMem[(addr + 1u) & (Dsp56362::kMemSize - 1u)] & Dsp56362::kMask24;
                const int32_t rel = static_cast<int32_t>(ext << 8) >> 8;
                const uint32_t target = static_cast<uint32_t>(int32_t(addr) + rel) & Dsp56362::kMask24;
                emitBudgetCheckIfBackward(addr, target);
                if (target < kJitMaxPc) em.jmpToDspPc(target);
                else { em.movImm32(RAX, target); em.jmpRel32To(offExit); }
                break;
            }

            case Dsp56362::DecKind::BccLong: {
                wordsConsumed = 2u;
                const uint32_t ext = dsp.pMem[(addr + 1u) & (Dsp56362::kMemSize - 1u)] & Dsp56362::kMask24;
                const int32_t rel = static_cast<int32_t>(ext << 8) >> 8;
                const uint32_t target = static_cast<uint32_t>(int32_t(addr) + rel) & Dsp56362::kMask24;
                const uint32_t jSkip = emitSkipIfCondFalse(dec.a);
                emitBudgetCheckIfBackward(addr, target);
                if (target < kJitMaxPc) em.jmpToDspPc(target);
                else { em.movImm32(RAX, target); em.jmpRel32To(offExit); }
                em.patchRel32(jSkip, em.len);
                break;
            }

            case Dsp56362::DecKind::AslAsrImm: {
                const uint8_t sh = dec.a;
                if (sh >= 56u) { emitFallbackHere(); break; } // rare edge sh >= 56 handled by C++
                const bool isRight = (dec.b & 1u) == 0;
                const uint8_t srcAcc = ((dec.b >> 1) & 1u) == 0 ? R14 : R15;
                const uint8_t dstAcc = ((dec.b >> 2) & 1u) == 0 ? R14 : R15;
                if (sh == 0u) {
                    em.mov64(RAX, srcAcc);
                    em.mov64(dstAcc, RAX);
                    if (dec.needCcr & 3u) emitFastCcrFromRax(dec.needCcr);
                    if (dec.needCcr & 4u) em.and32Imm(RBP, ~Dsp56362::SR_C);
                    break;
                }
                if (isRight) {
                    em.mov64(RAX, srcAcc);
                    em.sar64Imm(RAX, sh); // x86 SAR sets CF to the last bit shifted out ((val >> (sh-1)) & 1)!
                    if (dec.needCcr & 4u) {
                        em.setcc(0x2, RDI);
                        em.movzxByteTo32(RDI, RDI);
                    }
                    em.mov64(dstAcc, RAX);
                    if (dec.needCcr & 3u) emitFastCcrFromRax(dec.needCcr);
                    if (dec.needCcr & 4u) {
                        em.and32Imm(RBP, ~Dsp56362::SR_C);
                        em.or32(RBP, RDI);
                    }
                } else {
                    // ASL #sh (1..55)
                    em.mov64(RSI, srcAcc); // save original val in RSI
                    em.mov64(RAX, RSI);
                    em.shl64Imm(RAX, static_cast<uint8_t>(sh + 8u));
                    em.sar64Imm(RAX, 8u);
                    em.mov64(dstAcc, RAX);
                    if (dec.needCcr & 3u) emitFastCcrFromRax(dec.needCcr);
                    if (dec.needCcr & 4u) {
                        em.mov64(RCX, RSI);
                        em.shr64Imm(RCX, static_cast<uint8_t>(56u - sh));
                        em.and32Imm(RCX, 1u);
                        em.and32Imm(RBP, ~Dsp56362::SR_C);
                        em.or32(RBP, RCX);
                    }
                    // Overflow: (val >> (55 - sh)) != 0 && != -1
                    em.mov64(RCX, RSI);
                    em.sar64Imm(RCX, static_cast<uint8_t>(55u - sh));
                    em.add64Imm32(RCX, 1);
                    em.cmp64Imm8(RCX, 1);
                    const uint32_t jNoOvf = em.jccRel32Placeholder(0x6); // JBE
                    em.or32Imm(RBP, Dsp56362::SR_L | ((dec.needCcr & 1u) ? Dsp56362::SR_V : 0u));
                    em.patchRel32(jNoOvf, em.len);
                }
                break;
            }

            case Dsp56362::DecKind::Tcc: {
                const uint32_t jSkip = emitSkipIfCondFalse(dec.a);
                if ((dec.c & 2u) == 0u) {
                    const uint8_t s1 = kTccPairsJit[dec.b][0];
                    const uint8_t d1 = kTccPairsJit[dec.b][1];
                    if (s1 && d1) {
                        if (s1 == Dsp56362::REG_A && d1 == Dsp56362::REG_B) em.mov64(R15, R14);
                        else if (s1 == Dsp56362::REG_B && d1 == Dsp56362::REG_A) em.mov64(R14, R15);
                        else {
                            emitReadReg24(RAX, s1);
                            emitWriteReg24(d1, RAX);
                        }
                    }
                }
                if (dec.c != 0u) {
                    const uint8_t sR = static_cast<uint8_t>((dec.raw >> 8) & 7u);
                    const uint8_t dR = static_cast<uint8_t>(dec.raw & 7u);
                    if (sR != dR) {
                        em.load32(RAX, RBX, offR + int32_t(sR) * 4);
                        em.store32(RBX, offR + int32_t(dR) * 4, RAX);
                    }
                }
                em.patchRel32(jSkip, em.len);
                break;
            }

            case Dsp56362::DecKind::Div: {
                const uint8_t sReg = xyRegFor(dec.a);
                const uint8_t acc  = dec.b ? R15 : R14;
                // prevSame = (((acc >> 55) & 1) == ((s24 >> 23) & 1))
                em.mov64(RAX, acc);
                em.shr64Imm(RAX, 55);
                em.and32Imm(RAX, 1u);
                em.mov32(RCX, sReg);
                em.emitRex(false, 0, RCX); em.emit8(0xC1u); em.emit8(0xE9u); em.emit8(23); // shr ecx, 23
                em.and32Imm(RCX, 1u);
                em.emitRex(false, RCX, RAX); em.emit8(0x31u); em.emit8(0xC8u); // eax = bit55 ^ bit23 (0 iff prevSame!)
                em.mov32(RSI, RAX);

                // shifted = signExt56((acc << 1) | (SR_C ? 1 : 0))
                em.mov32(RCX, RBP);
                em.and32Imm(RCX, 1u);
                em.mov64(RAX, acc);
                em.shl64Imm(RAX, 1);
                em.or64(RAX, RCX);
                em.shl64Imm(RAX, 8);
                em.sar64Imm(RAX, 8);

                // s56 = int64_t(signExt24(s24)) << 24
                em.mov32(RDX, sReg);
                em.shl64Imm(RDX, 40);
                em.sar64Imm(RDX, 16);

                em.test32Imm(RSI, 1u);
                const uint32_t jDiff = em.jccRel32Placeholder(0x5); // JNZ -> add
                em.sub64(RAX, RDX);
                const uint32_t jMerged = em.jmpRel32Placeholder();
                em.patchRel32(jDiff, em.len);
                em.add64(RAX, RDX);
                em.patchRel32(jMerged, em.len);

                em.shl64Imm(RAX, 8);
                em.sar64Imm(RAX, 8);
                em.mov64(acc, RAX);
                em.and32Imm(RBP, ~Dsp56362::SR_C);
                em.test64(RAX, RAX);
                const uint32_t jNeg = em.jccRel32Placeholder(0x8); // JS
                em.or32Imm(RBP, Dsp56362::SR_C);
                em.patchRel32(jNeg, em.len);
                break;
            }

            case Dsp56362::DecKind::DoImm: {
                wordsConsumed = 2u;
                const uint32_t op = dec.raw;
                const uint32_t cnt = (((op & 0xFu) << 8) | ((op >> 8) & 0xFFu));
                const uint32_t endAddr = dsp.pMem[(addr + 1u) & (Dsp56362::kMemSize - 1u)] & (Dsp56362::kMemSize - 1u);
                const uint32_t nextPc  = (addr + 2u) & (Dsp56362::kMemSize - 1u);
                if (cnt == 0u) {
                    const uint32_t skipTo = (endAddr + 1u) & (Dsp56362::kMemSize - 1u);
                    if (skipTo < kJitMaxPc) em.jmpToDspPc(skipTo);
                    else { em.movImm32(RAX, skipTo); em.jmpRel32To(offExit); }
                    break;
                }
                if (endAddr == nextPc && dsp.pMem[nextPc] == 0u) {
                    const uint32_t skipTo = (nextPc + 1u) & (Dsp56362::kMemSize - 1u);
                    if (skipTo < kJitMaxPc) em.jmpToDspPc(skipTo);
                    else { em.movImm32(RAX, skipTo); em.jmpRel32To(offExit); }
                    break;
                }
                // pushStack(la, lc); pushStack(nextPc, rSr)
                em.load32(RSI, RBX, offLa);
                em.load32(RDI, RBX, offLc);
                emitPushStack(RSI, RDI);
                em.movImm32(RSI, nextPc);
                emitPushStack(RSI, RBP);
                em.storeImm32(RBX, offLa, endAddr);
                em.storeImm32(RBX, offLc, cnt);
                em.and32Imm(RBP, ~Dsp56362::SR_FV);
                em.or32Imm(RBP, Dsp56362::SR_LF);
                break;
            }

            case Dsp56362::DecKind::Rts: {
                em.loadZx8(RAX, RBX, offSp);
                em.add32Imm(RAX, -1);
                em.and32Imm(RAX, 15u);
                em.store8(RBX, offSp, RAX);
                em.load32Idx4(RAX, RBX, RAX, offStackH);
                em.subMem32Imm8(RSP, kStkBudget, 8);
                em.jccRel32To(0xE, offExit); // JLE -> budget exhausted (EAX holds retPc)
                const auto& rp = rtsPreds[addr];
                if (rp.count >= 1u && rp.count <= 2u) {
                    em.cmp32Imm(RAX, rp.ret[0]);
                    em.jccToDspPc(0x4, rp.ret[0]);
                    if (rp.count == 2u) {
                        em.cmp32Imm(RAX, rp.ret[1]);
                        em.jccToDspPc(0x4, rp.ret[1]);
                    }
                }
                em.cmp32Imm(RAX, kJitMaxPc);
                em.jccRel32To(0x3, offExit); // JAE
                em.mov32(RCX, RAX);
                em.load64(RAX, RSP, kStkPcEntries);
                em.load64Idx8(RAX, RAX, RCX);
                em.jmpReg64(RAX);
                break;
            }

            case Dsp56362::DecKind::Jmp12: {
                const uint32_t target = dec.raw & 0xFFFu;
                emitBudgetCheckIfBackward(addr, target);
                em.jmpToDspPc(target);
                break;
            }

            case Dsp56362::DecKind::Jsr12: {
                const uint32_t target = dec.raw & 0xFFFu;
                const uint32_t retPc  = (addr + dec.stepPc) & Dsp56362::kMask24;
                em.movImm32(RSI, retPc);
                emitPushStack(RSI, RBP);
                emitBudgetCheckIfBackward(addr, target);
                em.jmpToDspPc(target);
                break;
            }

            case Dsp56362::DecKind::Jcc12: {
                const uint32_t target = dec.raw & 0xFFFu;
                const uint32_t jSkip = emitSkipIfCondFalse(dec.a);
                emitBudgetCheckIfBackward(addr, target);
                em.jmpToDspPc(target);
                em.patchRel32(jSkip, em.len);
                break;
            }

            case Dsp56362::DecKind::BraShort: {
                int32_t rel = static_cast<int32_t>(((dec.raw >> 1) & 0x1E0u) | (dec.raw & 0x1Fu));
                if (rel & 0x100) rel |= ~0x1FF;
                const uint32_t target = static_cast<uint32_t>(int32_t(addr) + rel) & (Dsp56362::kMemSize - 1u);
                emitBudgetCheckIfBackward(addr, target);
                if (target < kJitMaxPc) em.jmpToDspPc(target);
                else { em.movImm32(RAX, target); em.jmpRel32To(offExit); }
                break;
            }

            case Dsp56362::DecKind::BccShort: {
                int32_t rel = static_cast<int32_t>(((dec.raw >> 1) & 0x1E0u) | (dec.raw & 0x1Fu));
                if (rel & 0x100) rel |= ~0x1FF;
                const uint32_t target = static_cast<uint32_t>(int32_t(addr) + rel) & (Dsp56362::kMemSize - 1u);
                const uint32_t jSkip = emitSkipIfCondFalse(dec.a);
                emitBudgetCheckIfBackward(addr, target);
                if (target < kJitMaxPc) em.jmpToDspPc(target);
                else { em.movImm32(RAX, target); em.jmpRel32To(offExit); }
                em.patchRel32(jSkip, em.len);
                break;
            }

            case Dsp56362::DecKind::JsrEa: {
                const uint8_t eaMode = dec.a;
                if (((eaMode >> 3) & 7u) == 6u) {
                    wordsConsumed = 2u;
                    const uint32_t target = dsp.pMem[(addr + 1u) & (Dsp56362::kMemSize - 1u)] & (Dsp56362::kMemSize - 1u);
                    const uint32_t retPc  = (addr + 2u) & Dsp56362::kMask24;
                    em.movImm32(RSI, retPc);
                    emitPushStack(RSI, RBP);
                    emitBudgetCheckIfBackward(addr, target);
                    if (target < kJitMaxPc) em.jmpToDspPc(target);
                    else { em.movImm32(RAX, target); em.jmpRel32To(offExit); }
                } else {
                    emitEaNoExt(RDI, eaMode);
                    em.and32Imm(RDI, Dsp56362::kMemSize - 1u);
                    em.movImm32(RSI, (addr + dec.stepPc) & Dsp56362::kMask24);
                    emitPushStack(RSI, RBP);
                    em.mov32(RAX, RDI);
                    em.subMem32Imm8(RSP, kStkBudget, 8);
                    em.jccRel32To(0xE, offExit);
                    em.cmp32Imm(RAX, kJitMaxPc);
                    em.jccRel32To(0x3, offExit);
                    em.mov32(RCX, RAX);
                    em.load64(RAX, RSP, kStkPcEntries);
                    em.load64Idx8(RAX, RAX, RCX);
                    em.jmpReg64(RAX);
                }
                break;
            }

            default:
                // Normf, Extractu, ParGeneric, NonParFallback, Uncompiled
                emitFallbackHere();
                break;
        }

        if (wordsConsumed == 2u && (addr + 1u) < kJitMaxPc) {
            if (!isTarget[addr + 1u]) {
                pcCodeOff[addr + 1u] = em.len;
                addr += 2u;
                continue;
            }
            if ((addr + 2u) < kJitMaxPc) em.jmpToDspPc(addr + 2u);
        }
        ++addr;
    }

    // Safe exit guard if execution falls off kJitMaxPc - 1
    em.movImm32(RAX, kJitMaxPc);
    em.jmpRel32To(offExit);

    if (em.overflow || coldEm.overflow)
        return false;

    for (const auto& p : em.pcRelPatches) {
        em.patchRel32(p.patchPos, pcCodeOff[p.targetPc]);
    }
#if defined(_WIN32)
    DWORD oldProt = 0;
    if (!VirtualProtect(codeBuf_, codeCap_, PAGE_EXECUTE_READ, &oldProt))
        return false;
    FlushInstructionCache(GetCurrentProcess(), codeBuf_, codeCap_);
#else
    if (mprotect(codeBuf_, codeCap_, PROT_READ | PROT_EXEC) != 0)
        return false;
#if defined(__GNUC__) || defined(__clang__)
    __builtin___clear_cache(reinterpret_cast<char*>(codeBuf_), reinterpret_cast<char*>(codeBuf_ + codeCap_));
#endif
#endif
    for (uint32_t a = 0; a < kJitMaxPc; ++a) {
        newProg->pcEntries[a] = codeBuf_ + pcCodeOff[a];
    }
    newProg->entryFn = codeBuf_ + offEntry;
    newProg->codeLen = em.len;
    {
        std::lock_guard<std::mutex> lk(jitCacheMutex());
        auto& cache = jitProgramCache();
        if (cache.size() >= 8u) cache.erase(cache.begin());
        cache.push_back(newProg);
    }
    prog_     = std::move(newProg);
    compiled_ = true;
    return true;
}

int Dsp56362JitX64::run(Dsp56362& dsp, int maxInsns) noexcept {
    if (!compiled_ || !prog_ || prog_->entryFn == nullptr) return 0;
    bool needRecompile = false;
    if (prog_->constNoScaling &&
        (dsp.sr & (Dsp56362::SR_S0 | Dsp56362::SR_S1 | Dsp56362::SR_RM)) != 0u) {
        allowConstNoScaling_ = false;
        needRecompile = true;
    }
    const uint8_t mFlags = prog_->constMFlags;
    if (mFlags != 0u) {
        for (uint8_t i = 0; i < 8; ++i) {
            if ((mFlags & (1u << i)) && ((dsp.m[i] ^ prog_->compiledM[i]) & 0xFFFFu) != 0u) {
                allowedConstM_ &= static_cast<uint8_t>(~(1u << i));
                needRecompile = true;
            }
        }
    }
    if (needRecompile) {
        const auto prevProg = prog_;
        if (!compile(dsp, prevProg->loopChkSnap.data(), prevProg->loopHintSnap.data()))
            return 0;
    }
    using EntryFn = int (*)(Dsp56362*, int, uint32_t*, uint32_t*);
    return reinterpret_cast<EntryFn>(const_cast<void*>(prog_->entryFn))(
        &dsp, maxInsns, dsp.xMem.data(), dsp.yMem.data());
}

#else // !NL3_JIT_X64

struct Dsp56362JitProgram {};
Dsp56362JitX64::~Dsp56362JitX64() noexcept = default;
bool Dsp56362JitX64::compile(Dsp56362&, const uint8_t*, const uint16_t*) noexcept { return false; }
int  Dsp56362JitX64::run(Dsp56362&, int) noexcept { return 0; }

#endif // NL3_JIT_X64

} // namespace nl3
