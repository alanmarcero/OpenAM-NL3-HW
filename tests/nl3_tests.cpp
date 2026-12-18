#include "hw/Nl3Board.h"
#include "hw/Nl3RomLoader.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

using namespace nl3;

#ifndef OPENNL3_PRESETS_DIR
#define OPENNL3_PRESETS_DIR "presets"
#endif

static int gFailures = 0;

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        std::cerr << "[FAIL] " << msg << " (" << __FILE__ << ":" << __LINE__ << ")\n"; \
        ++gFailures; \
    } else { \
        std::cout << "[PASS] " << msg << "\n"; \
    } \
} while (0)

struct TestBus : Bus68k {
    std::vector<uint8_t> mem;
    explicit TestBus(size_t sz = 65536) : mem(sz, 0) {}
    uint8_t read8(uint32_t a) override { return a < mem.size() ? mem[a] : 0; }
    uint16_t read16(uint32_t a) override {
        return static_cast<uint16_t>((read8(a) << 8) | read8(a + 1));
    }
    uint32_t read32(uint32_t a) override {
        return (static_cast<uint32_t>(read16(a)) << 16) | read16(a + 2);
    }
    void write8(uint32_t a, uint8_t v) override { if (a < mem.size()) mem[a] = v; }
    void write16(uint32_t a, uint16_t v) override { write8(a, v >> 8); write8(a + 1, v & 0xFF); }
    void write32(uint32_t a, uint32_t v) override { write16(a, v >> 16); write16(a + 2, v & 0xFFFF); }
};

static void testCpu68331() {
    std::cout << "\n=== MC68331 CPU32 Unit Tests ===\n";
    TestBus bus;
    Cpu68331 cpu;
    bus.write16(0x1000, 0x7007); // MOVEQ #7, D0
    bus.write16(0x1002, 0x72FD); // MOVEQ #-3, D1
    bus.write16(0x1004, 0x4C01); // MULS.L D1, D0
    bus.write16(0x1006, 0x0800);
    bus.write16(0x1008, 0x4E71); // NOP
    cpu.reset(0x1000, 0x8000);
    cpu.step(bus);
    cpu.step(bus);
    cpu.step(bus);
    CHECK(static_cast<int32_t>(cpu.d[0]) == -21, "CPU32 MULS.L 7 * -3 == -21");
    CHECK(cpu.illegalCount == 0, "CPU32 zero illegal ops");
}

static void testDsp56362() {
    std::cout << "\n=== DSP56362 Unit Tests ===\n";
    Dsp56362 dsp;
    dsp.reset(0);
    dsp.hi08.booting = false;
    dsp.x0 = 0x400000u;
    dsp.y0 = 0x400000u;
    dsp.writeP(0x100, 0x2000D0u); // MPY +Y0,X0,A
    dsp.pc = 0x100;
    dsp.step();
    uint32_t a1 = static_cast<uint32_t>((dsp.a >> 24) & 0xFFFFFFu);
    CHECK(a1 == 0x200000u, "DSP56362 MPY 0.5 * 0.5 == 0.25 (0x200000)");
    CHECK(dsp.unknownOpCount == 0, "DSP56362 zero unknown ops");

    // Regression (NL3-001): wakeFromHost clears silentPairs and canIdleSkip respects HI08 + active voices
    {
        dsp.silentPairs = Dsp56362::kIdleThresholdPairs;
        dsp.runningMainLoop = true;
        dsp.wakeFromHost();
        CHECK(dsp.silentPairs == 0u, "DSP56362 wakeFromHost resets silentPairs to 0");

        // Unrecognized firmware signature refuses to idle-skip
        dsp.silentPairs = Dsp56362::kIdleThresholdPairs;
        CHECK(!dsp.canIdleSkip(), "DSP56362 refuses idle-skip on unrecognized firmware layout");

        // Install OS v1.20 DSP1..4 signature with idle voice state
        dsp.writeP(0x01A2, 0x61F400u);
        dsp.writeP(0x01A3, 0x000200u);
        dsp.writeP(0x01A4, 0x64F400u);
        dsp.writeP(0x01A5, 0x000180u);
        dsp.writeP(0x01A6, 0x0D0300u);
        for (uint32_t v = 0; v < 4; ++v) {
            dsp.yMem[0x0208u + v * 0x51u] = 0xFFFFFEu;
            dsp.xMem[0x019Cu + v * 0x20u] = 0u;
            dsp.xMem[0x019Du + v * 0x20u] = 0u;
        }
        CHECK(dsp.canIdleSkip(), "DSP56362 allows idle-skip when all 4 voices are idle");

        dsp.hi08.hrxFull = true;
        CHECK(!dsp.canIdleSkip(), "DSP56362 refuses idle-skip while HI08 hrxFull is set");
        dsp.hi08.hrxFull = false;
        dsp.hi08.htxFull = true;
        CHECK(!dsp.canIdleSkip(), "DSP56362 refuses idle-skip while HI08 htxFull is set");
        dsp.hi08.htxFull = false;

        dsp.yMem[0x0208u + 2 * 0x51u] = 0x000006u;
        CHECK(!dsp.canIdleSkip(), "DSP56362 refuses idle-skip when voice 2 gate is active");
        dsp.yMem[0x0208u + 2 * 0x51u] = 0xFFFFFEu;
        dsp.xMem[0x019Du + 3 * 0x20u] = 0x000100u;
        CHECK(!dsp.canIdleSkip(), "DSP56362 refuses idle-skip during voice 3 amp release tail");
        dsp.xMem[0x019Du + 3 * 0x20u] = 0u;
        dsp.runningMainLoop = false;
        CHECK(!dsp.canIdleSkip(), "DSP56362 refuses idle-skip before DO FOREVER main loop");
    }

    // Regression: REG_A2 sign-extension on 24-bit bus read (MOVE A2, X0 = 0x214400)
    dsp.a = -1LL; // A2 = 0xFF
    dsp.x0 = 0u;
    dsp.writeP(0x101, 0x214400u);
    dsp.pc = 0x101;
    dsp.step();
    CHECK(dsp.x0 == 0xFFFFFFu, "DSP56362 REG_A2 sign-extended on 24-bit read");

    // Regression: RND and MACR 56-bit overflow set V|L; SR_S1 saturates without sign flip;
    // L:ea -> A10 preserves A2; NN/NR condition codes are exact complements of normalized.
    {
        dsp.sr = 0x0300u;
        dsp.a = 0x007FFFFFFFFFFFFELL;
        dsp.writeP(0x110, 0x200011u); // RND A
        dsp.pc = 0x110;
        dsp.step();
        CHECK(dsp.a == -0x0080000000000000LL &&
              (dsp.sr & (Dsp56362::SR_V | Dsp56362::SR_L)) == (Dsp56362::SR_V | Dsp56362::SR_L),
              "DSP56362 RND sets V|L on 56-bit overflow");

        dsp.sr = 0x0300u;
        dsp.a = 0x007FFFFFFFFFFFFELL;
        dsp.x0 = 0x7FFFFFu;
        dsp.writeP(0x111, 0x200083u); // MACR +X0,X0,A
        dsp.pc = 0x111;
        dsp.step();
        CHECK((dsp.sr & (Dsp56362::SR_V | Dsp56362::SR_L)) == (Dsp56362::SR_V | Dsp56362::SR_L),
              "DSP56362 MACR sets V|L on 56-bit overflow");

        dsp.sr = 0x0300u | Dsp56362::SR_S1;
        dsp.a = 0x0040000000000000LL;
        dsp.x0 = 0u;
        dsp.writeP(0x112, 0x21C400u); // MOVE A, X0
        dsp.pc = 0x112;
        dsp.step();
        CHECK(dsp.x0 == 0x7FFFFFu && (dsp.sr & Dsp56362::SR_L) != 0,
              "DSP56362 SR_S1 saturates +0x40000000000000 to +0x7FFFFF");

        dsp.sr = 0x0300u;
        dsp.a = (0x55LL << 48);
        dsp.xMem[0x10] = 0x123456u;
        dsp.yMem[0x10] = 0x789ABCu;
        dsp.writeP(0x113, 0x409000u); // MOVE L:$10, A10
        dsp.pc = 0x113;
        dsp.step();
        CHECK(((dsp.a >> 48) & 0xFFLL) == 0x55LL &&
              ((dsp.a >> 24) & 0xFFFFFFLL) == 0x123456LL &&
              (dsp.a & 0xFFFFFFLL) == 0x789ABCLL,
              "DSP56362 MOVE L:$10, A10 preserves A2");

        // NN (0x4) = !(Z || (!U && !E)), NR (0xC) = Z || (!U && !E)
        bool nnNrOk = true;
        for (uint32_t m = 0; m < 8; ++m) {
            dsp.sr = 0x0300u |
                     ((m & 1u) ? Dsp56362::SR_Z : 0u) |
                     ((m & 2u) ? Dsp56362::SR_U : 0u) |
                     ((m & 4u) ? Dsp56362::SR_E : 0u);
            bool nrExp = (m & 1u) || (!(m & 2u) && !(m & 4u));
            dsp.writeP(0x114, 0x0E4200u); // JNN $200
            dsp.pc = 0x114; dsp.step();
            if ((dsp.pc == 0x200u) != !nrExp) nnNrOk = false;
            dsp.writeP(0x115, 0x0EC200u); // JNR $200
            dsp.pc = 0x115; dsp.step();
            if ((dsp.pc == 0x200u) != nrExp) nnNrOk = false;
        }
        CHECK(nnNrOk, "DSP56362 NN/NR condition codes match DSP56300FM across all Z/U/E states");

        // Wave 2C regressions: CMPM -2^55 V|L, ADC/SBC src=-1 C=1, DIV negative divisor, S0/S1 RND
        dsp.writeP(0x130, 0x200007u); // CMPM B, A
        dsp.a = -0x0080000000000000LL; dsp.b = 0; dsp.sr = 0x0300u; dsp.pc = 0x130; dsp.step();
        CHECK((dsp.sr & (Dsp56362::SR_V | Dsp56362::SR_L)) == (Dsp56362::SR_V | Dsp56362::SR_L),
              "DSP56362 CMPM B, A sets V|L for A=-2^55, B=0");
        dsp.writeP(0x131, 0x200021u); // ADC X, A
        dsp.a = 0x1000000LL; dsp.x1 = 0xFFFFFFu; dsp.x0 = 0xFFFFFFu; dsp.sr = 0x0301u; dsp.pc = 0x131; dsp.step();
        CHECK((dsp.sr & Dsp56362::SR_C) != 0u, "DSP56362 ADC sets carry when X=-1 and C=1");
        dsp.writeP(0x132, 0x018040u); // DIV X0, A
        dsp.a = 0x00100000000000LL; dsp.x0 = 0xA00000u; dsp.sr = 0x0300u; dsp.pc = 0x132; dsp.step();
        CHECK((dsp.sr & Dsp56362::SR_C) == 0u, "DSP56362 DIV clears C when result bit 55 is set");
        dsp.writeP(0x133, 0x200011u); // RND A
        dsp.a = 0x00000001000000LL; dsp.sr = 0x0300u | Dsp56362::SR_S0; dsp.pc = 0x133; dsp.step();
        CHECK(dsp.a == 0, "DSP56362 RND respects SR_S0");
        dsp.a = 0x00000000500000LL; dsp.sr = 0x0300u | Dsp56362::SR_S1; dsp.pc = 0x133; dsp.step();
        CHECK(dsp.a == 0x00000000800000LL, "DSP56362 RND respects SR_S1");

        // Wave 2F regression: ASL #56 and NORMF -56 latch old bit 0 into Carry
        dsp.writeP(0x134, 0x0C1D71u); // ASL #56, A, B
        dsp.writeP(0x135, 0x0C1E28u); // NORMF X0, A
        dsp.a = 0x00000000000001LL; dsp.b = -1LL; dsp.sr = 0x0300u; dsp.pc = 0x134; dsp.step();
        CHECK(dsp.b == 0 && (dsp.sr & Dsp56362::SR_C) != 0u && (dsp.sr & Dsp56362::SR_V) != 0u,
              "DSP56362 ASL #56 sets C from bit 0 and V");
        dsp.a = 0x00000000000001LL; dsp.x0 = uint32_t(-56) & 0xFFFFFFu; dsp.sr = 0x0300u; dsp.pc = 0x135; dsp.step();
        CHECK(dsp.a == 0 && (dsp.sr & Dsp56362::SR_C) != 0u && (dsp.sr & Dsp56362::SR_V) != 0u,
              "DSP56362 NORMF -56 sets C from bit 0 and V");

        // Wave 3A regression: sticky SR_L is preserved when !needCcr (next op overwrites CCR)
        {
            struct LCase { uint32_t op; int64_t a; int64_t b; uint32_t x0; };
            const LCase cases[] = {
                { 0x200010u, 0x007FFFFFFFFFFF00LL, 0x00000000000200LL, 0u },          // ADD B, A (AddSubAcc)
                { 0x200040u, 0x007FFFFFFFFFFF00LL, 0LL, 0x7FFFFFu },                   // ADD X0, A (AddSubXy)
                { 0x200032u, 0x0040000000000000LL, 0LL, 0u },                          // ASL A (Shift1)
                { 0x0C1D02u, 0x0040000000000000LL, 0LL, 0u },                          // ASL #1, A, A (AslAsrImm)
                { 0x0C1E28u, 0x0040000000000000LL, 0LL, uint32_t(-1) & 0xFFFFFFu },    // NORMF X0, A (left 1)
            };
            bool stickyLOk = true;
            dsp.hi08.icr = 0x08u;
            for (const auto& c : cases) {
                dsp.writeP(0x140, c.op);
                dsp.writeP(0x141, 0x200048u); // ADD X0, B (kills N/Z/E/U/V/C without overflow -> forces needCcr=0 on 0x140)
                dsp.writeP(0x142, 0x0C0142u); // JMP $142 (stop at budget check without executing earlier test ops)
                dsp.a = c.a; dsp.b = c.b; dsp.x0 = c.x0; dsp.sr = 0x0300u; dsp.pc = 0x140;
                dsp.runOneAudioPair(16);
                if ((dsp.sr & Dsp56362::SR_L) == 0u || (dsp.sr & Dsp56362::SR_V) != 0u) {
                    std::cerr << "  stickyL fail op=0x" << std::hex << c.op << " sr=0x" << dsp.sr << std::dec << "\n";
                    stickyLOk = false;
                }
            }
            CHECK(stickyLOk, "DSP56362 runOneAudioPair preserves sticky SR_L when !needCcr");

            // MOVE #xx, D shifts <<16 only for X0..Y1 and A/B; A0..B2 load LSBs (both step and runOneAudioPair)
            dsp.writeP(0x150, 0x283400u); // MOVE #$34, A0
            dsp.writeP(0x151, 0x2C5600u); // MOVE #$56, A1
            dsp.writeP(0x152, 0x2A7800u); // MOVE #$78, A2
            dsp.writeP(0x153, 0x241200u); // MOVE #$12, X0
            dsp.writeP(0x154, 0x0C0154u); // JMP $154
            dsp.a = 0; dsp.x0 = 0; dsp.pc = 0x150;
            for (int i = 0; i < 4; ++i) dsp.step();
            const bool immStepOk = (dsp.a & 0xFFFFFFLL) == 0x34LL && ((dsp.a >> 24) & 0xFFFFFFLL) == 0x56LL &&
                                   ((dsp.a >> 48) & 0xFFLL) == 0x78LL && dsp.x0 == 0x120000u;
            dsp.a = 0; dsp.x0 = 0; dsp.pc = 0x150;
            dsp.runOneAudioPair(16);
            const bool immRunOk = (dsp.a & 0xFFFFFFLL) == 0x34LL && ((dsp.a >> 24) & 0xFFFFFFLL) == 0x56LL &&
                                  ((dsp.a >> 48) & 0xFFLL) == 0x78LL && dsp.x0 == 0x120000u;
            CHECK(immStepOk && immRunOk, "DSP56362 MOVE #xx, D loads LSBs for A0..B2 and MSBs for X0..Y1");

            // Wave 3B regressions: DO #0 skips body; MOVE A, L:$10 saturates 48-bit; E/U respects S0/S1
            dsp.writeP(0x156, 0x060080u); dsp.writeP(0x157, 0x000158u);
            dsp.writeP(0x158, 0x200040u); dsp.writeP(0x159, 0x0C0159u);
            dsp.a = 0; dsp.x0 = 1; dsp.sr = 0x0300u; dsp.pc = 0x156; dsp.step();
            const bool do0Step = (dsp.pc == 0x159u && dsp.a == 0);
            dsp.a = 0; dsp.x0 = 1; dsp.sr = 0x0300u; dsp.pc = 0x156; dsp.runOneAudioPair(16);
            CHECK(do0Step && dsp.a == 0, "DSP56362 DO #0 skips loop body in step() and runOneAudioPair()");
            dsp.writeP(0x15A, 0x481000u); // MOVE A, L:$10
            dsp.writeP(0x15B, 0x0C015Bu);
            dsp.a = 0x0123456789ABCDELL; dsp.sr = 0x0300u; dsp.pc = 0x15A; dsp.runOneAudioPair(16);
            const bool lPos = (dsp.readX(0x10) == 0x7FFFFFu && dsp.readY(0x10) == 0xFFFFFFu && (dsp.sr & Dsp56362::SR_L) != 0u);
            dsp.a = -0x0123456789ABCDELL; dsp.sr = 0x0300u; dsp.pc = 0x15A; dsp.step();
            const bool lNeg = (dsp.readX(0x10) == 0x800000u && dsp.readY(0x10) == 0x000000u && (dsp.sr & Dsp56362::SR_L) != 0u);
            CHECK(lPos && lNeg, "DSP56362 MOVE A, L:$10 performs 48-bit saturation on overflow");
            dsp.writeP(0x15C, 0x200003u); // TST A
            dsp.writeP(0x15D, 0x0C015Du);
            dsp.a = 1LL << 46; dsp.sr = 0x0300u | Dsp56362::SR_S0; dsp.pc = 0x15C; dsp.runOneAudioPair(16);
            const bool euS0 = (dsp.sr & (Dsp56362::SR_E | Dsp56362::SR_U)) == Dsp56362::SR_U;
            dsp.a = 1LL << 46; dsp.sr = 0x0300u | Dsp56362::SR_S1; dsp.pc = 0x15C; dsp.step();
            const bool euS1 = (dsp.sr & (Dsp56362::SR_E | Dsp56362::SR_U)) == Dsp56362::SR_E;
            CHECK(euS0 && euS1, "DSP56362 E/U flags shift with SR_S0/SR_S1 scaling modes");

            // Wave 4A regression: ADDL/SUBL intermediate left-shift overflow sets V|L
            dsp.writeP(0x15E, 0x200012u); dsp.writeP(0x15F, 0x0C015Fu); // ADDL B, A
            dsp.writeP(0x160, 0x200016u); dsp.writeP(0x161, 0x0C0161u); // SUBL B, A
            dsp.a = 0x0040000000000000LL; dsp.b = 0; dsp.sr = 0x0300u; dsp.pc = 0x15E; dsp.step();
            const bool addlStep = (dsp.a == -0x0080000000000000LL) &&
                ((dsp.sr & (Dsp56362::SR_V | Dsp56362::SR_L)) == (Dsp56362::SR_V | Dsp56362::SR_L));
            dsp.a = 0x0040000000000000LL; dsp.b = 0; dsp.sr = 0x0300u; dsp.pc = 0x15E; dsp.runOneAudioPair(16);
            const bool addlRun = (dsp.a == -0x0080000000000000LL) &&
                ((dsp.sr & (Dsp56362::SR_V | Dsp56362::SR_L)) == (Dsp56362::SR_V | Dsp56362::SR_L));
            dsp.a = -0x0040000000000001LL; dsp.b = 0; dsp.sr = 0x0300u; dsp.pc = 0x160; dsp.runOneAudioPair(16);
            const bool sublRun = ((dsp.sr & (Dsp56362::SR_V | Dsp56362::SR_L)) == (Dsp56362::SR_V | Dsp56362::SR_L));
            CHECK(addlStep && addlRun && sublRun, "DSP56362 ADDL/SUBL set V|L on intermediate left-shift overflow");

            // Wave 5B/5C regression: DSP563xx branch/bit-branch opcodes
            const auto unkBefore = dsp.unknownOpCount;
            dsp.sr = 0x0300u; dsp.sp = 0; dsp.r[2] = 0x000010u;
            dsp.writeP(0x170, 0x0D100Au); dsp.writeP(0x171, 0x000008u); // BScc xxxx (CC=EQ=0xA, Z=0 -> not taken)
            dsp.writeP(0x172, 0x0D100Au); dsp.writeP(0x173, 0x000008u); // BScc xxxx (Z=1 -> taken to 0x17A, push 0x174)
            dsp.pc = 0x170; dsp.step();
            const bool bsccNt = (dsp.pc == 0x172u && (dsp.sp & 0xFu) == 0u);
            dsp.sr = 0x0304u; dsp.step(); // Z=1
            const bool bsccTk = (dsp.pc == 0x17Au && (dsp.sp & 0xFu) == 1u && dsp.stackH[(dsp.sp - 1u) & 15u] == 0x174u);
            dsp.sp = 0; dsp.sr = 0x0300u; dsp.r[2] = 0x000006u;
            dsp.writeP(0x174, 0x0D1AC0u); // BRA R2 -> 0x174 + 6 = 0x17A
            dsp.pc = 0x174; dsp.step();
            const bool braRn = (dsp.pc == 0x17Au && (dsp.sp & 0xFu) == 0u);
            dsp.writeP(0x175, 0x0D1A80u); // BSR R2 -> 0x175 + 6 = 0x17B, push 0x176
            dsp.pc = 0x175; dsp.step();
            const bool bsrRn = (dsp.pc == 0x17Bu && (dsp.sp & 0xFu) == 1u && dsp.stackH[(dsp.sp - 1u) & 15u] == 0x176u);
            dsp.sp = 0; dsp.sr = 0x0304u; // Z=1
            dsp.writeP(0x176, 0x0D1A4Au); // BEQ R2 -> 0x176 + 6 = 0x17C
            dsp.pc = 0x176; dsp.step();
            const bool bccRn = (dsp.pc == 0x17Cu);
            dsp.writeP(0x177, 0x0D1A0Au); // BSEQ R2 -> 0x177 + 6 = 0x17D, push 0x178
            dsp.pc = 0x177; dsp.step();
            const bool bsccRn = (dsp.pc == 0x17Du && (dsp.sp & 0xFu) == 1u && dsp.stackH[(dsp.sp - 1u) & 15u] == 0x178u);
            dsp.sp = 0; dsp.x0 = 0x000008u; // bit 3 set
            dsp.writeP(0x178, 0x0CC4A3u); dsp.writeP(0x179, 0x000010u); // BRSET #3, X0(4), +16 -> 0x188
            dsp.pc = 0x178; dsp.step();
            const bool brsetReg = (dsp.pc == 0x188u);
            dsp.writeX(0x12, 0x000004u); // bit 2 set
            dsp.writeP(0x17A, 0x0C92A2u); dsp.writeP(0x17B, 0x00000Cu); // BRSET #2, X:$12 (aa), +12 -> 0x186
            dsp.pc = 0x17A; dsp.step();
            const bool brsetAa = (dsp.pc == 0x186u);
            dsp.r[1] = 0x12u;
            dsp.writeP(0x17C, 0x0CA122u); dsp.writeP(0x17D, 0x00000Au); // BRSET #2, X:(R1), +10 -> 0x186
            dsp.pc = 0x17C; dsp.step();
            const bool brsetEa = (dsp.pc == 0x186u);
            dsp.sp = 0; dsp.writeX(0xFFFFB0u, 0x000002u); // ESAI reg (qq = 0x30), bit 1 set
            dsp.writeP(0x17E, 0x01F0A1u); dsp.writeP(0x17F, 0x000190u); // JSSET #1, X:$FFFFB0, $190
            dsp.pc = 0x17E; dsp.step();
            const bool jssetQq = (dsp.pc == 0x190u && (dsp.sp & 0xFu) == 1u && dsp.stackH[(dsp.sp - 1u) & 15u] == 0x180u);
            dsp.sp = 0; dsp.waitingForFrame = false;
            dsp.writeP(0x180, 0x04B0A1u); dsp.writeP(0x181, 0x00000Eu); // BSSET #1, X:$FFFFB0, +14 -> 0x18E
            dsp.pc = 0x180; dsp.step();
            const bool bssetQq = (dsp.pc == 0x18Eu && (dsp.sp & 0xFu) == 1u && dsp.stackH[(dsp.sp - 1u) & 15u] == 0x182u && !dsp.waitingForFrame);
            dsp.sp = 0; dsp.waitingForFrame = false; dsp.audio.tfsPulse = false; dsp.writeX(0xFFFFB3u, 0u);
            dsp.writeP(0x182, 0x04B38Du); dsp.writeP(0x183, 0x000000u); // BSCLR #13, X:$FFFFB3, +0 (subroutine must NOT set waitingForFrame)
            dsp.pc = 0x182; dsp.step();
            const bool bsclrNoWait = (dsp.pc == 0x182u && (dsp.sp & 0xFu) == 1u && !dsp.waitingForFrame);
            dsp.sp = 0;
            dsp.writeP(0x184, 0x0DC4A3u); dsp.writeP(0x185, 0x000008u); // BSSET #3, X0(4), +8 -> 0x18C
            dsp.pc = 0x184; dsp.step();
            const bool bssetReg = (dsp.pc == 0x18Cu && (dsp.sp & 0xFu) == 1u && dsp.stackH[(dsp.sp - 1u) & 15u] == 0x186u);
            dsp.sp = 0;
            dsp.writeP(0x186, 0x0D92A2u); dsp.writeP(0x187, 0x000008u); // BSSET #2, X:$12 (aa), +8 -> 0x18E
            dsp.pc = 0x186; dsp.step();
            const bool bssetAa = (dsp.pc == 0x18Eu && (dsp.sp & 0xFu) == 1u && dsp.stackH[(dsp.sp - 1u) & 15u] == 0x188u);
            CHECK(bsccNt && bsccTk && braRn && bsrRn && bccRn && bsccRn &&
                  brsetReg && brsetAa && brsetEa && jssetQq && bssetQq && bsclrNoWait && bssetReg && bssetAa &&
                  dsp.unknownOpCount == unkBefore,
                  "DSP56362 BScc/BRA/BSR/Bcc/BScc Rn and BRCLR/BRSET/BSCLR/BSSET/JSSET bit-branch opcodes");

            // Wave 5D regressions: LRA, DOR (#xxx/S/X:aa), MOVEM P:aa, JCLR/JSET/JSCLR/JSSET reg/ea/aa
            const uint32_t unk5d = dsp.unknownOpCount;
            dsp.writeP(0x1A0, 0x044050u); dsp.writeP(0x1A1, 0x000010u); // LRA +16, R0 -> 0x1B0
            dsp.r[1] = 0xFFFFFCu; // -4
            dsp.writeP(0x1A2, 0x04C152u); // LRA R1, R2 -> 0x19E
            dsp.writeP(0x005, 0x13579Bu);
            dsp.writeP(0x1A3, 0x078590u); // MOVEM P:$05, R0
            dsp.writeP(0x1A4, 0x070692u); // MOVEM R2, P:$06
            dsp.pc = 0x1A0; dsp.step(); const bool lraImm = (dsp.r[0] == 0x1B0u);
            dsp.step(); const bool lraRn = (dsp.r[2] == 0x19Eu);
            dsp.step(); const bool movemRd = (dsp.r[0] == 0x13579Bu);
            dsp.step(); const bool movemWr = (dsp.readP(0x006) == 0x19Eu);
            // DOR #2, +3 (LA = 0x1B0 + 3 = 0x1B3, body 0x1B2..0x1B3)
            dsp.sp = 0; dsp.sr = 0x0300u; dsp.x0 = 0;
            dsp.writeP(0x1B0, 0x060290u); dsp.writeP(0x1B1, 0x000002u); // DOR #2, +2 -> LA=0x1B2
            dsp.writeP(0x1B2, 0x000000u); // NOP
            dsp.writeP(0x1B3, 0x060090u); dsp.writeP(0x1B4, 0x000005u); // DOR #0, +5 -> skip to 0x1B9
            dsp.pc = 0x1B0; dsp.step();
            const bool dorSet = (dsp.la == 0x1B2u && dsp.lc == 2u && (dsp.sr & Dsp56362::SR_LF) != 0u);
            dsp.step(); dsp.step(); // 2 iterations of NOP at 0x1B2 -> pc=0x1B3
            const bool dorEnd = (dsp.pc == 0x1B3u && (dsp.sr & Dsp56362::SR_LF) == 0u);
            dsp.step(); // DOR #0 -> skip to 0x1B3+5+1 = 0x1B9
            const bool dorZero = (dsp.pc == 0x1B9u);
            // DO X:$10, 0x1C2 (cnt=3)
            dsp.writeX(0x10, 3u);
            dsp.writeP(0x1C0, 0x061000u); dsp.writeP(0x1C1, 0x0001C2u); dsp.writeP(0x1C2, 0x000000u);
            dsp.pc = 0x1C0; dsp.step();
            const bool doAa = (dsp.la == 0x1C2u && dsp.lc == 3u);
            // JSET #1, X0, 0x1D0 (reg) & JSSET #1, X:$10, 0x1D4 (aa) & JCLR #0, X:(R0), 0x1D8 (ea)
            dsp.sp = 0; dsp.x0 = 2u; dsp.r[0] = 0x10u; dsp.writeX(0x10, 2u);
            dsp.writeP(0x1C8, 0x0AC421u); dsp.writeP(0x1C9, 0x0001D0u); // JSET #1, X0, 0x1D0
            dsp.writeP(0x1D0, 0x0B10A1u); dsp.writeP(0x1D1, 0x0001D4u); // JSSET #1, X:$10, 0x1D4
            dsp.writeP(0x1D4, 0x0A6080u); dsp.writeP(0x1D5, 0x0001D8u); // JCLR #0, X:(R0), 0x1D8
            dsp.pc = 0x1C8; dsp.step(); const bool jsetReg = (dsp.pc == 0x1D0u);
            dsp.step(); const bool jssetAa = (dsp.pc == 0x1D4u && (dsp.sp & 0xFu) == 1u && dsp.stackH[(dsp.sp - 1u) & 15u] == 0x1D2u);
            dsp.step(); const bool jclrEa = (dsp.pc == 0x1D8u);
            CHECK(lraImm && lraRn && movemRd && movemWr && dorSet && dorEnd && dorZero && doAa &&
                  jsetReg && jssetAa && jclrEa && dsp.unknownOpCount == unk5d,
                  "DSP56362 LRA, DOR, DO mem, MOVEM P:aa, and JCLR/JSET/JSSET reg/aa/ea");

            // Regression: FastPm4WrX / FastPm4WrY evaluate EA before reading source Rn, matching step()
            bool fastWrOk = true;
            for (uint32_t op : { 0x605800u, 0x607800u, 0x684000u }) { // MOVE R0,X:(R0)+ / X:-(R0) / Y:(R0)-N0
                auto s = std::make_unique<Dsp56362>();
                auto f = std::make_unique<Dsp56362>();
                s->reset(0); f->reset(0);
                s->hi08.booting = f->hi08.booting = false;
                s->hi08.icr = f->hi08.icr = 0x08u;
                s->writeP(0x100, op); s->writeP(0x101, 0x0C0050u);
                f->writeP(0x100, op); f->writeP(0x101, 0x0C0050u);
                s->r[0] = f->r[0] = 0x100u; s->n[0] = f->n[0] = 5u; s->m[0] = f->m[0] = 0xFFFFFFu;
                s->pc = f->pc = 0x100u;
                s->step(); s->step();
                f->runOneAudioPair(1);
                const uint32_t addr = (op == 0x607800u) ? 0x0FFu : 0x100u;
                const bool isY = (op & 0x080000u) != 0u;
                const uint32_t sv = isY ? s->yMem[addr] : s->xMem[addr];
                const uint32_t fv = isY ? f->yMem[addr] : f->xMem[addr];
                if (sv != fv || s->r[0] != f->r[0]) fastWrOk = false;
            }
            CHECK(fastWrOk, "DSP56362 FastPm4WrX/Y matches step() on auto-update MOVE R0, X/Y:ea");
        }
    }

    // Regression: Nl3Board null/non-positive processAudio4 guards
    {
        Nl3Board emptyBoard;
        float s = 2.0f;
        emptyBoard.processAudio4(&s, &s, nullptr, nullptr, -8);
        emptyBoard.processAudio4(&s, &s, nullptr, nullptr, 0);
        emptyBoard.processAudio4(nullptr, nullptr, nullptr, nullptr, 16);
        CHECK(s == 2.0f, "Nl3Board::processAudio4 preserves buffer on non-positive count");
    }
}

static double estimateDominantFreqHz(const std::vector<float>& mono, double sr) {
    size_t start = mono.size() / 4;
    size_t end   = (mono.size() * 3) / 4;
    if (end <= start + 64) return 0.0;

    double mean = 0.0;
    for (size_t i = start; i < end; ++i) mean += mono[i];
    mean /= static_cast<double>(end - start);

    size_t minLag = static_cast<size_t>(sr / 2000.0);
    size_t maxLag = static_cast<size_t>(sr / 60.0);
    size_t N = end - start;
    if (maxLag + 64 >= N) maxLag = N / 2;

    std::vector<double> corr(maxLag + 2, 0.0);
    double globalMax = -1e30;
    for (size_t lag = minLag; lag <= maxLag; ++lag) {
        double sum = 0.0;
        for (size_t i = 0; i < N - maxLag; ++i) {
            sum += (mono[start + i] - mean) * (mono[start + i + lag] - mean);
        }
        corr[lag] = sum;
        if (sum > globalMax) globalMax = sum;
    }

    size_t bestLag = 0;
    double bestCorr = -1e30;
    for (size_t lag = minLag + 1; lag < maxLag; ++lag) {
        if (corr[lag] > globalMax * 0.85 &&
            corr[lag] >= corr[lag - 1] && corr[lag] >= corr[lag + 1]) {
            bestLag = lag;
            bestCorr = corr[lag];
            break;
        }
    }
    if (bestLag == 0 || bestCorr <= 0.0) return 0.0;

    double y0 = corr[bestLag - 1], y1 = corr[bestLag], y2 = corr[bestLag + 1];
    double denom = (y0 - 2.0 * y1 + y2);
    double delta = (std::fabs(denom) > 1e-12) ? 0.5 * (y0 - y2) / denom : 0.0;
    return sr / (static_cast<double>(bestLag) + delta);
}

static void renderMs(Nl3Board& board, int ms, int sr, std::vector<float>& outL, std::vector<float>& outR) {
    int totalFrames = (sr * ms) / 1000;
    outL.assign(totalFrames, 0.0f);
    outR.assign(totalFrames, 0.0f);
    for (int off = 0; off < totalFrames; off += 256) {
        int n = std::min(256, totalFrames - off);
        board.processAudio(outL.data() + off, outR.data() + off, n);
    }
}

static void testRealRomBootAudioAndPanel(const std::string& romPath) {
    std::cout << "\n=== Nord Lead 3 OS v1.20 Real-ROM Boot, Audio, Panel & Benchmark ===\n";
    Nl3RomImage img;
    bool loaded = Nl3RomLoader::loadFromFile(romPath, img);
    std::cout << "ROM Loader: " << img.statusMessage << "\n";
    CHECK(loaded && img.valid, "Loaded & verified Nord Lead 3 OS ROM");
    CHECK(img.code.size() == 0x317A8, "MC68331 code section == 0x317A8 bytes");
    CHECK(img.dsp.size() == 0x7F94, "DSP56362 firmware section == 0x7F94 bytes");

    Nl3Board board;
    CHECK(board.loadRom(img), "Board accepted ROM");

    auto t0 = std::chrono::steady_clock::now();
    bool bootOk = board.boot(8000);
    auto t1 = std::chrono::steady_clock::now();
    double bootWallMs = std::chrono::duration<double, std::milli>(t1 - t0).count();

    auto snap = board.captureSnapshot();
    std::cout << "Boot wall time: " << bootWallMs << " ms | LCD: ["
              << snap.lcdRow0 << "] / [" << snap.lcdRow1 << "] | 7-Seg: ["
              << snap.sevenSegChars[0] << snap.sevenSegChars[1] << snap.sevenSegChars[2] << "]\n";

    CHECK(bootOk, "Real OS v1.20 booted cleanly");
    CHECK(snap.cpuIllegal == 0, "Zero illegal MC68331 instructions during boot");
    CHECK(snap.dspUnknown == 0, "Zero unknown DSP56362 instructions during boot");
    CHECK(snap.allDspsRunning, "All 6 DSP56362s booted and running DO FOREVER");
    CHECK(snap.isLedOn(hw::LED_SLOT_A), "Slot A LED (0x299) illuminated on boot");

    // 0. Verify edit-buffer SysEx (0x20 0x04 0x00) is accepted right after boot via drainMidiIn()
    {
        std::ifstream syxIn(std::string(OPENNL3_PRESETS_DIR) + "/Alan_M_NL3_rev3.syx", std::ios::binary);
        uint8_t frame[261]{};
        if (syxIn.read(reinterpret_cast<char*>(frame), sizeof(frame))) {
            frame[4] = 0x20u;
            frame[5] = 0x04u;
            frame[6] = 0x00u;
            board.setTurboMidi(false);
            board.pushMidiMessage(frame, sizeof(frame));
            auto d0 = std::chrono::steady_clock::now();
            const bool drained = board.drainMidiIn(100, 160);
            auto d1 = std::chrono::steady_clock::now();
            const double drainWallMs = std::chrono::duration<double, std::milli>(d1 - d0).count();
            const auto snapSyx = board.captureSnapshot();
            const auto uf = board.getUserFlash();
            const bool flashUntouched = std::all_of(uf.begin(), uf.end(), [](uint8_t b) { return b == 0xFFu; });
            std::cout << "After boot edit-buffer SysEx drain (" << drainWallMs << " ms): drained=" << drained
                      << " | LCD=[" << snapSyx.lcdRow0 << "] / [" << snapSyx.lcdRow1 << "] | flashEmpty="
                      << flashUntouched << "\n";
            CHECK(drained, "drainMidiIn() drained 261-byte edit-buffer SysEx right after boot");
            CHECK(snapSyx.lcdRow1.find("BA Andy Moor") != std::string::npos ||
                  snapSyx.lcdRow0.find("BA Andy Moor") != std::string::npos,
                  "OS v1.20 LCD reflects 'BA Andy Moor' right after boot SysEx");
            CHECK(flashUntouched, "Edit-buffer SysEx leaves user Flash erased (0xFF)");
            board.setTurboMidi(true);
        }
    }

    // 1. Trigger genuine hardware Shift + Sound (BTN 36) -> Init Sound!
    board.triggerInitSound(false);
    auto snapInit = board.captureSnapshot();
    std::cout << "After Shift+Sound (Init Sound): LCD=[" << snapInit.lcdRow0 << "] / ["
              << snapInit.lcdRow1 << "] | Flt1Ring=0x" << std::hex << snapInit.ringMask(0x070)
              << " GainRing=0x" << snapInit.ringMask(0x220) << std::dec << "\n";
    CHECK(snapInit.lcdRow1.find("Init sound") != std::string::npos ||
          snapInit.ringMask(0x220) != 0, "Hardware Shift+Sound initialized audible patch & LED rings");

    // 2. Front-panel encoder test: turn Filter 1 Freq encoder down and verify LCD + LED ring!
    uint16_t fltRingBefore = snapInit.ringMask(0x070);
    board.turnEncoder(hw::ENC_FLT1_FREQ, -40);
    std::vector<float> tmpL, tmpR;
    const int sr = 48000;
    board.setHostSampleRate(sr);
    renderMs(board, 150, sr, tmpL, tmpR);
    auto snapFlt = board.captureSnapshot();
    uint16_t fltRingAfter = snapFlt.ringMask(0x070);
    std::cout << "After Flt1 Freq encoder turn: LCD=[" << snapFlt.lcdRow0 << "] / ["
              << snapFlt.lcdRow1 << "] | Flt1Ring 0x" << std::hex << fltRingBefore
              << " -> 0x" << fltRingAfter << std::dec << "\n";
    CHECK(snapFlt.lcdRow0.find("Flt1 Freq") != std::string::npos, "Turning Flt1 Freq encoder updates real OS LCD");
    CHECK(fltRingAfter != fltRingBefore, "Turning Flt1 Freq encoder updates real 15-LED ring ($070)");

    // Re-open Filter 1 Freq for clean sawtooth pitch check
    board.turnEncoder(hw::ENC_FLT1_FREQ, +40);
    renderMs(board, 60, sr, tmpL, tmpR);

    // 3. Front-panel button & LED matrix verification (all verified OS v1.20 hardware switches)
    auto tapBtn = [&](int btnId) {
        board.setButton(btnId, true);
        renderMs(board, 35, sr, tmpL, tmpR);
        board.setButton(btnId, false);
        renderMs(board, 35, sr, tmpL, tmpR);
    };

    bool uniBefore = board.isLedOn(hw::LED_UNISON);
    tapBtn(hw::BTN_UNISON);
    bool uniAfter = board.isLedOn(hw::LED_UNISON);
    std::cout << "Unison button LED: " << uniBefore << " -> " << uniAfter << "\n";
    CHECK(uniAfter != uniBefore, "Pressing Unison button toggles real OS Unison LED (0x29B)");
    tapBtn(hw::BTN_UNISON); // Back off for clean single-osc pitch check

    tapBtn(hw::BTN_VIBRATO);
    CHECK(board.isLedOn(hw::LED_VIB_WHEEL), "Vibrato button (60) lights Wheel LED (0x279)");
    tapBtn(hw::BTN_VIBRATO);
    CHECK(board.isLedOn(hw::LED_VIB_AT), "Vibrato 2nd press lights A.Touch LED (0x281)");
    tapBtn(hw::BTN_VIBRATO); // Off

    tapBtn(hw::BTN_GLIDE);
    CHECK(board.isLedOn(hw::LED_GLIDE_ON), "Glide button (53) lights On LED (0x292)");
    tapBtn(hw::BTN_GLIDE);
    CHECK(board.isLedOn(hw::LED_GLIDE_AUTO), "Glide 2nd press lights Auto LED (0x28A)");
    tapBtn(hw::BTN_GLIDE); // Off

    tapBtn(hw::BTN_ARP_RUN);
    CHECK(board.isLedOn(hw::LED_ARP_RUN), "Arp Run button (75) lights Run LED (0x27B)");
    tapBtn(hw::BTN_ARP_RUN); // Off

    tapBtn(hw::BTN_OCT_UP);
    CHECK(board.isLedOn(hw::LED_OCT_P1) && !board.isLedOn(hw::LED_OCT_0), "Octave Up (34) shifts LED 0x290 -> 0x298");
    tapBtn(hw::BTN_OCT_DOWN);
    CHECK(board.isLedOn(hw::LED_OCT_0), "Octave Down (58) restores center LED (0x290)");

    tapBtn(hw::BTN_FLT_VEL);
    CHECK(board.isLedOn(hw::LED_FLT_VEL), "Filter Velocity button (11) lights LED (0x235)");
    tapBtn(hw::BTN_FLT_VEL);

    tapBtn(hw::BTN_FLT_KB_TRK);
    CHECK(board.isLedOn(hw::LED_FLT_KB_TRK), "Filter KBT button (19) lights LED (0x267)");
    tapBtn(hw::BTN_FLT_KB_TRK);

    CHECK(board.isLedOn(hw::LED_FLT_SLOPE_24), "Init Sound defaults to 24dB slope LED (0x234)");
    tapBtn(hw::BTN_FLT_SLOPE);
    CHECK(board.isLedOn(hw::LED_FLT_SLOPE_6), "Filter Slope button (3) cycles to 6dB LED (0x204)");
    tapBtn(hw::BTN_FLT_SLOPE);
    CHECK(board.isLedOn(hw::LED_FLT_SLOPE_12), "Filter Slope 2nd press cycles to 12dB LED (0x205)");
    tapBtn(hw::BTN_FLT_SLOPE);
    CHECK(board.isLedOn(hw::LED_FLT_SLOPE_24), "Filter Slope 3rd press returns to 24dB LED (0x234)");

    tapBtn(hw::BTN_FLT_MULTI);
    CHECK(board.captureSnapshot().ledGroup6Index(hw::GRP_FLT_MULTI) == 0, "Multi Filter (43) lights 2x3 group (0x1A0)");
    tapBtn(hw::BTN_FLT_TYPE); // Return to Single Filter LP for pitch accuracy test

    tapBtn(hw::BTN_LEGATO);
    CHECK(board.isLedOn(hw::LED_LEGATO), "Legato button (54) lights LED (0x27D)");
    tapBtn(hw::BTN_LEGATO);

    tapBtn(hw::BTN_CHORD_MEM);
    CHECK(board.isLedOn(hw::LED_CHORD_MEM), "Chord Memory button (52) lights LED (0x282)");
    tapBtn(hw::BTN_CHORD_MEM);

    tapBtn(hw::BTN_KB_HOLD);
    CHECK(board.isLedOn(hw::LED_KB_HOLD), "KB Hold button (38) lights LED (0x289)");
    tapBtn(hw::BTN_KB_HOLD);

    tapBtn(hw::BTN_OSC2_PARTIAL);
    CHECK(board.isLedOn(hw::LED_OSC2_PARTIAL), "Osc2 Partial button (18) lights LED (0x0B7)");
    tapBtn(hw::BTN_OSC2_PARTIAL);

    // 4. Single-note MIDI A4 (note 69) WITHOUT any CC 7 -> verify immediate audible 440.0 Hz + realtime speed!
    renderMs(board, 100, sr, tmpL, tmpR);
    uint8_t noteOnA4[3] = { 0x90, 69, 100 };
    board.pushMidiMessage(noteOnA4, 3);

    std::vector<float> bufL, bufR;
    auto a0 = std::chrono::steady_clock::now();
    renderMs(board, 500, sr, bufL, bufR);
    auto a1 = std::chrono::steady_clock::now();
    double singleWallMs = std::chrono::duration<double, std::milli>(a1 - a0).count();
    double singleRt = 500.0 / std::max(0.01, singleWallMs);

    float peakL = 0.0f, peakR = 0.0f;
    std::vector<float> mono(bufL.size());
    for (size_t i = 0; i < bufL.size(); ++i) {
        peakL = std::max(peakL, std::fabs(bufL[i]));
        peakR = std::max(peakR, std::fabs(bufR[i]));
        mono[i] = 0.5f * (bufL[i] + bufR[i]);
    }
    double estHz = estimateDominantFreqHz(mono, sr);
    std::cout << "Single-note A4 (0.5s): wall=" << singleWallMs << " ms (" << singleRt
              << "x realtime) | peakL=" << peakL << " peakR=" << peakR
              << " estFreq=" << estHz << " Hz\n";

    CHECK(peakL > 0.05f && peakR > 0.05f, "Init Sound produces full-scale stereo audio with ZERO CC 7");
    CHECK(std::fabs(estHz - 440.0) < 2.5, "MIDI A4 (note 69) tuned to 440.0 Hz (+/- 2.5 Hz)");

    // Release A4
    uint8_t noteOffA4[3] = { 0x80, 69, 0 };
    board.pushMidiMessage(noteOffA4, 3);
    renderMs(board, 50, sr, tmpL, tmpR);

    // 5. 6-note polyphonic chord across multiple DSP56362 chips!
    const uint8_t chordNotes[6] = { 48, 52, 55, 59, 62, 67 };
    for (uint8_t n : chordNotes) {
        uint8_t m[3] = { 0x90, n, 100 };
        board.pushMidiMessage(m, 3);
    }
    auto c0 = std::chrono::steady_clock::now();
    renderMs(board, 500, sr, bufL, bufR);
    auto c1 = std::chrono::steady_clock::now();
    double chordWallMs = std::chrono::duration<double, std::milli>(c1 - c0).count();
    double chordRt = 500.0 / std::max(0.01, chordWallMs);

    auto snapChord = board.captureSnapshot();
    int activeDsps = 0;
    std::cout << "6-Note Chord (0.5s): wall=" << chordWallMs << " ms (" << chordRt << "x realtime) | DSP activity:";
    for (int i = 0; i < 6; ++i) {
        std::cout << " D" << i << "=" << snapChord.dspActivity[size_t(i)];
        if (snapChord.dspActivity[size_t(i)] > 0.001f) ++activeDsps;
    }
    std::cout << "\n";

    CHECK(activeDsps >= 2, "6-note polyphony distributes voices across multiple DSP56362 chips");
    CHECK(snapChord.cpuIllegal == 0, "Zero illegal MC68331 instructions across entire run");
    CHECK(snapChord.dspUnknown == 0, "Zero unknown DSP56362 instructions across entire run");

    // 6. Verify hardware Shift + Synth (BTN 35) -> Init FM Sound!
    board.triggerInitSound(true);
    auto snapFm = board.captureSnapshot();
    CHECK(snapFm.isLedOn(hw::LED_OSC1_SYNC) && snapFm.isLedOn(hw::LED_OSC2_PARTIAL) &&
          snapFm.ledGroup6Index(hw::GRP_OSC1_WAVE) == 5 && snapFm.ledGroup6Index(hw::GRP_OSC_MOD) == 4,
          "Hardware Shift+Synth (35) initializes FM Sound (Dual Sine + DFM + Partial)");

    // 7. Regression: multicore DspWorkerPool vs single-core bit-exact agreement (6-note chord)
    {
        auto b1 = std::make_unique<Nl3Board>();
        auto b2 = std::make_unique<Nl3Board>();
        b1->loadRom(img); b1->boot(8000); b1->triggerInitSound(false); b1->setHostSampleRate(44100.0); b1->setMulticoreEnabled(false);
        b2->loadRom(img); b2->boot(8000); b2->triggerInitSound(false); b2->setHostSampleRate(44100.0); b2->setMulticoreEnabled(true);
        const uint8_t cn[6] = { 48, 52, 55, 59, 62, 67 };
        for (uint8_t n : cn) { uint8_t m[3] = { 0x90, n, 100 }; b1->pushMidiMessage(m, 3); b2->pushMidiMessage(m, 3); }
        std::vector<float> l1(8192), r1(8192), l2(8192), r2(8192);
        const int blocks[] = { 16, 64, 128, 32, 256, 512, 7, 193, 64, 128 };
        int off = 0, bi = 0;
        auto m0 = std::chrono::steady_clock::now();
        while (off < 8192) {
            int n = std::min(blocks[bi++ % 10], 8192 - off);
            b2->processAudio(l2.data() + off, r2.data() + off, n);
            off += n;
        }
        auto m1 = std::chrono::steady_clock::now();
        off = 0; bi = 0;
        while (off < 8192) {
            int n = std::min(blocks[bi++ % 10], 8192 - off);
            b1->processAudio(l1.data() + off, r1.data() + off, n);
            off += n;
        }
        float maxDiff = 0.0f;
        for (int i = 0; i < 8192; ++i) {
            maxDiff = std::max(maxDiff, std::fabs(l1[size_t(i)] - l2[size_t(i)]));
            maxDiff = std::max(maxDiff, std::fabs(r1[size_t(i)] - r2[size_t(i)]));
        }
        double mcMs = std::chrono::duration<double, std::milli>(m1 - m0).count();
        std::cout << "Multicore 6-note (8192 @44.1k): wall=" << mcMs << " ms ("
                  << (8192.0 / 44.1 / std::max(0.01, mcMs)) << "x RT) | maxDiff vs 1-core=" << maxDiff << "\n";
        CHECK(maxDiff == 0.0f, "Multicore DspWorkerPool matches single-core bit-exactly");
    }

    // 8. Regression (NL3-001): slow-attack / closed-filter / gated-silent voices and HI08 flags never freeze slave DSP1..5
    {
        auto makeSlowBoard = [&]() {
            auto b = std::make_unique<Nl3Board>();
            b->loadRom(img);
            b->boot(8000);
            b->setHostSampleRate(44100.0);
            b->setMulticoreEnabled(false);
            b->triggerInitSound(false);
            b->turnEncoder(hw::ENC_FLT1_FREQ, -120);
            b->turnEncoder(hw::ENC_FLT_ENV_AMT, +100);
            b->turnEncoder(hw::ENC_FLT_ATK, +90);
            b->turnEncoder(hw::ENC_AMP_ATK, +80);
            std::vector<float> wl(4000), wr(4000);
            b->processAudio(wl.data(), wr.data(), 4000);
            return b;
        };

        auto bNormal = makeSlowBoard();
        auto bNoSkip = makeSlowBoard();
        for (int k = 0; k < 21; ++k) {
            uint8_t m[3] = { 0x90, static_cast<uint8_t>(36 + k * 2), 10 };
            bNormal->pushMidiMessage(m, 3);
            bNoSkip->pushMidiMessage(m, 3);
            std::vector<float> sl(80), sr(80);
            bNormal->processAudio(sl.data(), sr.data(), 80);
            for (int p = 0; p < 40; ++p) {
                for (int i = 1; i < 6; ++i) bNoSkip->dsps[size_t(i)].silentPairs = 0;
                bNoSkip->processAudio(sl.data() + p * 2, sr.data() + p * 2, 2);
            }
        }
        constexpr int kRenderPairs = 3000;
        std::vector<float> l1(kRenderPairs * 2), r1(kRenderPairs * 2);
        std::vector<float> l2(kRenderPairs * 2), r2(kRenderPairs * 2);
        bNormal->processAudio(l1.data(), r1.data(), kRenderPairs * 2);
        for (int p = 0; p < kRenderPairs; ++p) {
            for (int i = 1; i < 6; ++i) bNoSkip->dsps[size_t(i)].silentPairs = 0;
            bNoSkip->processAudio(l2.data() + p * 2, r2.data() + p * 2, 2);
        }
        float maxDiff = 0.0f;
        int awakeSlaves = 0;
        for (size_t i = 0; i < l1.size(); ++i) {
            maxDiff = std::max(maxDiff, std::fabs(l1[i] - l2[i]));
            maxDiff = std::max(maxDiff, std::fabs(r1[i] - r2[i]));
        }
        for (int i = 1; i < 6; ++i) {
            if (!bNormal->dsps[size_t(i)].canIdleSkip()) ++awakeSlaves;
        }
        CHECK(maxDiff == 0.0f && awakeSlaves == 5,
              "Slow-attack closed-filter 21-note chord matches no-idle-skip bit-exactly with DSP1..5 awake");

        // Verify silent gated voices (gain = 0) never enter idle-skip, then return to idle-skip after release
        auto bZero = std::make_unique<Nl3Board>();
        bZero->loadRom(img);
        bZero->boot(8000);
        bZero->setHostSampleRate(44100.0);
        bZero->setMulticoreEnabled(false);
        bZero->triggerInitSound(false);
        bZero->turnEncoder(hw::ENC_GAIN, -120);
        std::vector<float> zl(2000), zr(2000);
        bZero->processAudio(zl.data(), zr.data(), 2000);
        for (int k = 0; k < 6; ++k) {
            uint8_t m[3] = { 0x90, static_cast<uint8_t>(48 + k * 2), 100 };
            bZero->pushMidiMessage(m, 3);
        }
        bZero->processAudio(zl.data(), zr.data(), 2000);
        bZero->processAudio(zl.data(), zr.data(), 2000); // >45 ms (>512 pairs) silent trough while gated
        CHECK(bZero->dsps[1].hasActiveSynthVoice() && !bZero->dsps[1].canIdleSkip(),
              "Slave DSP1 stays awake across >90 ms silent gated window");

        for (int k = 0; k < 6; ++k) {
            uint8_t m[3] = { 0x80, static_cast<uint8_t>(48 + k * 2), 0 };
            bZero->pushMidiMessage(m, 3);
        }
        std::vector<float> rl(4000), rr(4000);
        bZero->processAudio(rl.data(), rr.data(), 4000);
        bZero->processAudio(rl.data(), rr.data(), 4000);
        CHECK(!bZero->dsps[1].hasActiveSynthVoice() && bZero->dsps[5].canIdleSkip(),
              "Slave DSP1 voice state clears after release while untouched DSP5 stays idle-skipped");

        // Verify HI08 hrxFull/htxFull immediately wakes idle slave DSPs and clears silentPairs
        CHECK(bZero->dsps[2].canIdleSkip() && bZero->dsps[3].canIdleSkip(),
              "DSP2 and DSP3 are idle-skipped before HI08 flags assert");
        bZero->dsps[2].hi08.hrxFull = true;
        bZero->dsps[3].hi08.htxFull = true;
        bZero->processAudio(rl.data(), rr.data(), 4);
        CHECK(bZero->dsps[2].silentPairs < Dsp56362::kIdleThresholdPairs &&
              bZero->dsps[3].silentPairs < Dsp56362::kIdleThresholdPairs,
              "HI08 hrxFull/htxFull wakes idle slave DSPs and clears silentPairs");
        bZero->dsps[2].hi08.hrxFull = false;
        bZero->dsps[3].hi08.htxFull = false;
    }
}

static void testBundledPresetBank(const char* filename) {
    constexpr size_t kFrameSize = 261;
    constexpr size_t kPrograms = 128;
    constexpr size_t kExpectedSize = kPrograms * kFrameSize;
    const std::string path = std::string(OPENNL3_PRESETS_DIR) + "/" + filename;
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    const std::streamoff rawSize = in ? static_cast<std::streamoff>(in.tellg()) : std::streamoff{ -1 };
    std::vector<uint8_t> data(rawSize > 0 ? static_cast<size_t>(rawSize) : 0);
    if (rawSize > 0) {
        in.seekg(0);
        in.read(reinterpret_cast<char*>(data.data()), rawSize);
    }
    const std::string label(filename);
    const bool readOk = static_cast<bool>(in) && data.size() == kExpectedSize;
    CHECK(readOk, label + " is 33,408 bytes (128 x 261)");
    if (!readOk) return;

    bool framingOk = true;
    bool interiorOk = true;
    for (size_t i = 0; i < kPrograms; ++i) {
        const uint8_t* frame = data.data() + i * kFrameSize;
        framingOk = framingOk && frame[0] == 0xF0u && frame[kFrameSize - 1] == 0xF7u;
        interiorOk = interiorOk && std::none_of(frame + 1, frame + kFrameSize - 1,
                                                [](uint8_t b) { return b >= 0x80u; });
    }
    CHECK(framingOk, label + " has valid F0..F7 framing on all 128 frames");
    CHECK(interiorOk, label + " has zero interior bytes >= 0x80");
}

static void testBundledPresetBanks() {
    std::cout << "\n=== Bundled Preset Bank SysEx Validation ===\n";
    testBundledPresetBank("Alan_M_NL3_rev3.syx");
    testBundledPresetBank("Alan_M_NL2_for_NL3.syx");
}

int main(int argc, char** argv) {
    testCpu68331();
    testDsp56362();
    testBundledPresetBanks();

    std::string romPath = (argc > 1) ? argv[1] : Nl3RomLoader::findDefaultRomPath();
    if (!romPath.empty()) {
        testRealRomBootAudioAndPanel(romPath);
    } else {
        std::cout << "\n[SKIP] Nord Lead 3 OS ROM not found in default paths.\n";
    }

    std::cout << "\n=== Summary: " << (gFailures == 0 ? "ALL PASSED" : "FAILED")
              << " (" << gFailures << " failure(s)) ===\n";
    return gFailures == 0 ? 0 : 1;
}
