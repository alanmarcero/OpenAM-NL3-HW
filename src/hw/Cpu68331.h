#pragma once

#include <array>
#include <cstdint>
#include <functional>

namespace nl3 {

struct Bus68k {
    virtual ~Bus68k() = default;
    virtual uint8_t  read8(uint32_t addr) = 0;
    virtual uint16_t read16(uint32_t addr) = 0;
    virtual uint32_t read32(uint32_t addr) = 0;
    virtual void write8(uint32_t addr, uint8_t val) = 0;
    virtual void write16(uint32_t addr, uint16_t val) = 0;
    virtual void write32(uint32_t addr, uint32_t val) = 0;
};

// Clean-room Motorola MC68331 (CPU32 / 68020 subset) processor core.
class Cpu68331 {
public:
    static constexpr uint16_t SR_C = 0x0001;
    static constexpr uint16_t SR_V = 0x0002;
    static constexpr uint16_t SR_Z = 0x0004;
    static constexpr uint16_t SR_N = 0x0008;
    static constexpr uint16_t SR_X = 0x0010;
    static constexpr uint16_t SR_I_MASK = 0x0700;
    static constexpr uint16_t SR_S = 0x2000;

    std::array<uint32_t, 8> d{};
    std::array<uint32_t, 8> a{};
    uint32_t usp = 0;
    uint32_t ssp = 0;
    uint32_t pc  = 0;
    uint32_t vbr = 0;
    uint16_t sr  = 0x2700;

    bool stopped = false;
    bool halted  = false;
    uint64_t totalCycles = 0;
    uint64_t totalInsns  = 0;
    uint32_t illegalCount = 0;
    uint32_t lastIllegalPc = 0;
    uint16_t lastIllegalOp = 0;

    void reset(uint32_t entryPc, uint32_t initialSp);
    void setFastMemory(uint8_t* sram256k, const uint8_t* flash1m, const uint8_t* flashMode) noexcept {
        fastSram_ = sram256k;
        fastFlash_ = flash1m;
        fastFlashMode_ = flashMode;
    }

    // Execute one instruction, returning approximate CPU32 cycles consumed.
    int step(Bus68k& bus);
    int stepBatch(Bus68k& bus, int maxCycles);

    // Trigger a vectored interrupt if level > current IPL mask (or level == 7 NMI).
    // Returns true if taken.
    bool triggerInterrupt(Bus68k& bus, int level, uint8_t vectorNumber);

    uint8_t currentIpl() const { return static_cast<uint8_t>((sr >> 8) & 7); }

private:
    enum class Size : uint8_t { Byte = 1, Word = 2, Long = 4 };

    struct EA {
        uint8_t mode = 0;
        uint8_t reg  = 0;
        uint32_t addr = 0;
        uint32_t imm  = 0;
    };

    uint8_t* fastSram_ = nullptr;
    const uint8_t* fastFlash_ = nullptr;
    const uint8_t* fastFlashMode_ = nullptr;

    static inline uint16_t loadBe16(const uint8_t* p) noexcept {
#if defined(_MSC_VER) && !defined(__clang__)
        uint16_t raw = 0;
        __builtin_memcpy(&raw, p, 2);
        return _byteswap_ushort(raw);
#elif defined(__clang__) || defined(__GNUC__)
        uint16_t raw = 0;
        __builtin_memcpy(&raw, p, 2);
        return __builtin_bswap16(raw);
#else
        return static_cast<uint16_t>((uint16_t(p[0]) << 8) | p[1]);
#endif
    }
    static inline uint32_t loadBe32(const uint8_t* p) noexcept {
#if defined(_MSC_VER) && !defined(__clang__)
        uint32_t raw = 0;
        __builtin_memcpy(&raw, p, 4);
        return _byteswap_ulong(raw);
#elif defined(__clang__) || defined(__GNUC__)
        uint32_t raw = 0;
        __builtin_memcpy(&raw, p, 4);
        return __builtin_bswap32(raw);
#else
        return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
#endif
    }
    static inline void storeBe16(uint8_t* p, uint16_t v) noexcept {
#if defined(__clang__) || defined(__GNUC__)
        const uint16_t be = __builtin_bswap16(v);
        __builtin_memcpy(p, &be, 2);
#else
        p[0] = static_cast<uint8_t>(v >> 8);
        p[1] = static_cast<uint8_t>(v & 0xFFu);
#endif
    }
    static inline void storeBe32(uint8_t* p, uint32_t v) noexcept {
#if defined(__clang__) || defined(__GNUC__)
        const uint32_t be = __builtin_bswap32(v);
        __builtin_memcpy(p, &be, 4);
#else
        p[0] = static_cast<uint8_t>((v >> 24) & 0xFFu);
        p[1] = static_cast<uint8_t>((v >> 16) & 0xFFu);
        p[2] = static_cast<uint8_t>((v >> 8) & 0xFFu);
        p[3] = static_cast<uint8_t>(v & 0xFFu);
#endif
    }

    inline uint8_t busRead8(Bus68k& bus, uint32_t addr) {
        const uint32_t a24 = addr & 0x00FFFFFFu;
        const uint32_t sOff = a24 - 0x00100000u;
        if (fastSram_ != nullptr && sOff < 0x00040000u)
            return fastSram_[sOff];
        const uint32_t fOff = a24 - 0x00300000u;
        if (fastFlash_ != nullptr && fOff < 0x00100000u && *fastFlashMode_ == 0u)
            return fastFlash_[fOff];
        return bus.read8(addr);
    }
    inline uint16_t busRead16(Bus68k& bus, uint32_t addr) {
        const uint32_t a24 = addr & 0x00FFFFFFu;
        const uint32_t sOff = a24 - 0x00100000u;
        if (fastSram_ != nullptr && sOff < 0x0003FFFFu)
            return loadBe16(fastSram_ + sOff);
        const uint32_t fOff = a24 - 0x00300000u;
        if (fastFlash_ != nullptr && fOff < 0x000FFFFFu && *fastFlashMode_ == 0u)
            return loadBe16(fastFlash_ + fOff);
        return bus.read16(addr);
    }
    inline uint32_t busRead32(Bus68k& bus, uint32_t addr) {
        const uint32_t a24 = addr & 0x00FFFFFFu;
        const uint32_t sOff = a24 - 0x00100000u;
        if (fastSram_ != nullptr && sOff < 0x0003FFFDu)
            return loadBe32(fastSram_ + sOff);
        const uint32_t fOff = a24 - 0x00300000u;
        if (fastFlash_ != nullptr && fOff < 0x000FFFFDu && *fastFlashMode_ == 0u)
            return loadBe32(fastFlash_ + fOff);
        return bus.read32(addr);
    }
    inline void busWrite8(Bus68k& bus, uint32_t addr, uint8_t val) {
        const uint32_t a24 = addr & 0x00FFFFFFu;
        const uint32_t sOff = a24 - 0x00100000u;
        if (fastSram_ != nullptr && sOff < 0x00040000u) {
            fastSram_[sOff] = val;
            return;
        }
        bus.write8(addr, val);
    }
    inline void busWrite16(Bus68k& bus, uint32_t addr, uint16_t val) {
        const uint32_t a24 = addr & 0x00FFFFFFu;
        const uint32_t sOff = a24 - 0x00100000u;
        if (fastSram_ != nullptr && sOff < 0x0003FFFFu) {
            storeBe16(fastSram_ + sOff, val);
            return;
        }
        bus.write16(addr, val);
    }
    inline void busWrite32(Bus68k& bus, uint32_t addr, uint32_t val) {
        const uint32_t a24 = addr & 0x00FFFFFFu;
        const uint32_t sOff = a24 - 0x00100000u;
        if (fastSram_ != nullptr && sOff < 0x0003FFFDu) {
            storeBe32(fastSram_ + sOff, val);
            return;
        }
        bus.write32(addr, val);
    }

    inline uint16_t fetch16(Bus68k& bus) {
        uint16_t v = busRead16(bus, pc);
        pc += 2;
        return v;
    }
    inline uint32_t fetch32(Bus68k& bus) {
        uint32_t v = busRead32(bus, pc);
        pc += 4;
        return v;
    }

    void setSR(uint16_t newSr);
    bool testCond(uint8_t cc) const;
    uint32_t decodeIndexExt(Bus68k& bus, uint32_t baseAddr, bool isPc);
    EA resolveEA(Bus68k& bus, uint8_t mode, uint8_t reg, Size sz, bool holdPredec = false);
    uint32_t readEA(Bus68k& bus, const EA& ea, Size sz);
    void writeEA(Bus68k& bus, const EA& ea, Size sz, uint32_t val);

    void push16(Bus68k& bus, uint16_t v);
    void push32(Bus68k& bus, uint32_t v);
    uint16_t pop16(Bus68k& bus);
    uint32_t pop32(Bus68k& bus);

    void setNZ(uint32_t val, Size sz);
    uint32_t doAdd(uint32_t dst, uint32_t src, Size sz, bool withX, bool setX);
    uint32_t doSub(uint32_t dst, uint32_t src, Size sz, bool withX, bool setX);
    void doCmp(uint32_t dst, uint32_t src, Size sz);

    void raiseException(Bus68k& bus, uint8_t vectorNumber, int newIpl = -1);

    int execLine0(Bus68k& bus, uint16_t op);
    int execMove(Bus68k& bus, uint16_t op, Size sz);
    int execLine4(Bus68k& bus, uint16_t op);
    int execLine5(Bus68k& bus, uint16_t op);
    int execLine6(Bus68k& bus, uint16_t op);
    int execLine8(Bus68k& bus, uint16_t op);
    int execLine9D(Bus68k& bus, uint16_t op, bool isAdd);
    int execLineB(Bus68k& bus, uint16_t op);
    int execLineC(Bus68k& bus, uint16_t op);
    int execLineE(Bus68k& bus, uint16_t op);
};

} // namespace nl3
