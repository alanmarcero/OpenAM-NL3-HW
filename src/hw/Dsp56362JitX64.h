#pragma once

#include <cstdint>
#include <memory>

namespace nl3 {

class Dsp56362;
struct Dsp56362JitProgram;

// Self-contained x86_64 whole-program native JIT compiler for Dsp56362 P-RAM ($0000..$1FFF).
// Compiles pre-analyzed DecodedOp slots into straight-line x86_64 machine code with pinned
// accumulators (A, B), status register (SR), 24-bit data registers (X0, X1, Y0, Y1), and X/Y
// memory pointers, preserving 100% bit-exact Motorola DSP56362 fixed-point semantics.
// Identical DSP firmware images share a single refcounted executable buffer across cores.
class Dsp56362JitX64 {
public:
    static constexpr uint32_t kJitMaxPc = 0x2000u;

    Dsp56362JitX64() noexcept = default;
    ~Dsp56362JitX64() noexcept;

    Dsp56362JitX64(const Dsp56362JitX64&) = delete;
    Dsp56362JitX64& operator=(const Dsp56362JitX64&) = delete;

    void invalidate() noexcept {
        compiled_ = false;
        allowedConstM_ = 0xFFu;
        allowConstNoScaling_ = true;
    }
    bool isCompiled() const noexcept { return compiled_; }

    bool compile(Dsp56362& dsp, const uint8_t* isLoopCheckPc, const uint16_t* loopStartHint) noexcept;
    int  run(Dsp56362& dsp, int maxInsns) noexcept;

private:
    std::shared_ptr<Dsp56362JitProgram> prog_;
    uint8_t allowedConstM_ = 0xFFu;
    bool allowConstNoScaling_ = true;
    bool compiled_ = false;
};

} // namespace nl3
