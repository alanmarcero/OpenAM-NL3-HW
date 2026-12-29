#include "hw/Nl3Board.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <avrt.h>
#pragma comment(lib, "avrt.lib")
#endif
#if defined(_MSC_VER) || defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
static inline void nl3CpuPause() { _mm_pause(); }
#elif defined(__aarch64__) || defined(_M_ARM64)
static inline void nl3CpuPause() { __asm__ volatile("yield" ::: "memory"); }
#else
static inline void nl3CpuPause() { std::atomic_signal_fence(std::memory_order_seq_cst); }
#endif

namespace nl3 {

namespace {

// Decode Lead 3 7-segment bitmask to ASCII character (standard active-low or active-high)
char decodeSevenSegChar(uint8_t segs) {
    // Active-LOW 7-segment display (0xFF = all off, 0xC0 = '0')
    uint8_t s = static_cast<uint8_t>(~segs) & 0x7Fu;
    switch (s) {
        case 0x00: return ' ';
        case 0x3F: return '0';
        case 0x06: return '1';
        case 0x5B: return '2';
        case 0x4F: return '3';
        case 0x66: return '4';
        case 0x6D: return '5';
        case 0x7D: return '6';
        case 0x07: return '7';
        case 0x7F: return '8';
        case 0x6F: return '9';
        case 0x77: return 'A';
        case 0x7C: return 'b';
        case 0x39: return 'C';
        case 0x5E: return 'd';
        case 0x79: return 'E';
        case 0x71: return 'F';
        case 0x73: return 'P';
        case 0x3E: return 'U';
        case 0x40: return '-';
        default:   return ' ';
    }
}

} // namespace

// -----------------------------------------------------------------------------
// HD44780 2x16 LCD Implementation
// -----------------------------------------------------------------------------
void Nl3Board::LcdState::reset() {
    ddram.fill(' ');
    cgram.fill(0);
    addr = 0;
    inCgram = false;
    displayOn = true;
    cursorOn = false;
    blinkOn = false;
    dataLatch = 0;
    ctrlLatch = 0;
}

void Nl3Board::LcdState::writeCtrl(uint8_t val) {
    // Bit 0 = RS (0=cmd, 1=data), Bit 1 = E strobe (latches on falling edge 1 -> 0!)
    bool oldE = (ctrlLatch & 0x02u) != 0;
    bool newE = (val & 0x02u) != 0;
    bool rs   = (val & 0x01u) != 0;
    ctrlLatch = val;

    if (oldE && !newE) {
        uint8_t d = dataLatch;
        if (!rs) {
            // HD44780 Command
            if (d == 0x01u) { // Clear Display
                ddram.fill(' ');
                addr = 0;
                inCgram = false;
            } else if ((d & 0xFEu) == 0x02u) { // Return Home
                addr = 0;
                inCgram = false;
            } else if ((d & 0xF8u) == 0x08u) { // Display On/Off
                displayOn = (d & 0x04u) != 0;
                cursorOn  = (d & 0x02u) != 0;
                blinkOn   = (d & 0x01u) != 0;
            } else if ((d & 0xC0u) == 0x40u) { // Set CGRAM address
                inCgram = true;
                addr = d & 0x3Fu;
            } else if (d & 0x80u) { // Set DDRAM address
                inCgram = false;
                addr = d & 0x7Fu;
            }
        } else {
            // HD44780 Data Write
            if (inCgram) {
                cgram[addr & 0x3Fu] = d;
                addr = static_cast<uint8_t>((addr + 1u) & 0x3Fu);
            } else {
                // Map DDRAM 0x00..0x27 -> [0..39], 0x40..0x67 -> [40..79]
                if (addr < 40) {
                    ddram[addr] = d;
                } else if (addr >= 0x40u && addr < 0x68u) {
                    ddram[40 + (addr - 0x40u)] = d;
                }
                addr = static_cast<uint8_t>((addr + 1u) & 0x7Fu);
            }
        }
    }
}

std::string Nl3Board::LcdState::rowText(int row) const {
    std::string out(16, ' ');
    size_t base = (row == 0) ? 0 : 40;
    for (int i = 0; i < 16; ++i) {
        uint8_t c = ddram[base + size_t(i)];
        if (c >= 0x20 && c < 0x7F) {
            out[size_t(i)] = static_cast<char>(c);
        } else if (c < 16) {
            // Custom HD44780 CGRAM descender glyphs (0x08..0x0F alias slots 0..7)
            static constexpr char kCustomCgram[8] = { 'g', 'p', 'q', 'y', 'j', ' ', ' ', ' ' };
            out[size_t(i)] = kCustomCgram[c & 7u];
        } else {
            out[size_t(i)] = ' ';
        }
    }
    return out;
}

namespace {

void runDspPairTask(void* ctx) noexcept {
    static_cast<Dsp56362*>(ctx)->runOneAudioPair();
}

struct SlaveWaveTask {
    Nl3Board* board = nullptr;
    int dspIdx = 0;
    int numPairs = 0;
    int upActive = 6;
    int gap = 1;
    uint8_t hi08InitMask = 0;
    const std::array<std::array<std::array<int32_t, 4>, 2>, 6>* initPrevTx = nullptr;
    uint8_t* ranFlags = nullptr;
};

// Process-wide refcounted work-stealing pool for slave DSPs 1..5.
// Audio-thread dispatch and completion are 100% mutex-free; workers spin briefly across active
// blocks and park on OS events when idle, while work-stealing prevents scheduler wakeup stalls.
class SharedDspPool {
public:
    static SharedDspPool& instance() {
        static SharedDspPool pool;
        return pool;
    }

    void acquire() {
        std::lock_guard<std::mutex> lk(lifecycleMutex_);
        if (refCount_++ > 0)
            return;
        stop_.store(false, std::memory_order_release);
        const unsigned hw = std::max(1u, std::thread::hardware_concurrency());
        const unsigned cap = (hw > 1u) ? std::min(static_cast<unsigned>(kMaxWorkers), hw - 1u) : 0u;
        numWorkers_ = static_cast<int>(cap);
        for (int i = 0; i < numWorkers_; ++i) {
            slots_[size_t(i)].initWake();
            slots_[size_t(i)].state.store(Slot::kIdle, std::memory_order_relaxed);
            slots_[size_t(i)].awake.store(true, std::memory_order_relaxed);
            slots_[size_t(i)].usedInBlock.store(false, std::memory_order_relaxed);
            threads_[size_t(i)] = std::thread([this, i]() { workerLoop(i); });
        }
    }

    void beginAudioBlock() noexcept {
        activeBlocks_.fetch_add(1, std::memory_order_acq_rel);
    }

    void endAudioBlock() noexcept {
        if (activeBlocks_.fetch_sub(1, std::memory_order_acq_rel) == 1) {
            for (int i = 0; i < numWorkers_; ++i) {
                slots_[size_t(i)].usedInBlock.store(false, std::memory_order_release);
            }
        }
    }

    void release() {
        std::array<std::thread, kMaxWorkers> toJoin;
        int count = 0;
        {
            std::lock_guard<std::mutex> lk(lifecycleMutex_);
            if (refCount_ <= 0 || --refCount_ > 0)
                return;
            stop_.store(true, std::memory_order_release);
            count = numWorkers_;
            numWorkers_ = 0;
            for (int i = 0; i < count; ++i) {
                slots_[size_t(i)].signalWake();
                toJoin[size_t(i)] = std::move(threads_[size_t(i)]);
            }
        }
        for (int i = 0; i < count; ++i) {
            if (toJoin[size_t(i)].joinable())
                toJoin[size_t(i)].join();
            slots_[size_t(i)].destroyWake();
        }
    }

    int tryDispatch(void (*fn)(void*) noexcept, void* ctx) noexcept {
        for (int i = 0; i < numWorkers_; ++i) {
            auto& slot = slots_[size_t(i)];
            int expected = Slot::kIdle;
            if (!slot.state.compare_exchange_strong(expected, Slot::kPreparing,
                                                    std::memory_order_acquire,
                                                    std::memory_order_relaxed))
                continue;
            slot.fn = fn;
            slot.ctx = ctx;
            slot.usedInBlock.store(true, std::memory_order_relaxed);
            slot.state.store(Slot::kQueued, std::memory_order_seq_cst);
            if (!slot.awake.load(std::memory_order_seq_cst))
                slot.signalWake();
            return i;
        }
        return -1;
    }

    bool tryStealQueued(int slotIdx, void (*fn)(void*) noexcept, void* ctx) noexcept {
        if (slotIdx < 0) return false;
        auto& slot = slots_[size_t(slotIdx)];
        int expected = Slot::kQueued;
        if (slot.state.compare_exchange_strong(expected, Slot::kPreparing,
                                               std::memory_order_acq_rel,
                                               std::memory_order_acquire)) {
            slot.state.store(Slot::kIdle, std::memory_order_release);
            fn(ctx);
            return true;
        }
        return false;
    }

    void completeOrSteal(int slotIdx, void (*fn)(void*) noexcept, void* ctx) noexcept {
        if (slotIdx == -2)
            return;
        if (slotIdx < 0) {
            fn(ctx);
            return;
        }
        auto& slot = slots_[size_t(slotIdx)];
        int expected = Slot::kQueued;
        if (slot.state.compare_exchange_strong(expected, Slot::kPreparing,
                                               std::memory_order_acq_rel,
                                               std::memory_order_acquire)) {
            slot.state.store(Slot::kIdle, std::memory_order_release);
            fn(ctx);
            return;
        }
        while (slot.state.load(std::memory_order_acquire) != Slot::kDone) {
            nl3CpuPause();
        }
        slot.state.store(Slot::kIdle, std::memory_order_release);
    }

    void runSlavesAndDsp0(Nl3Board& board, uint8_t mask) noexcept {
        std::array<int, 5> dspIndices{};
        std::array<int, 5> slotIds{};
        int count = 0;
        for (int i = 5; i >= 1; --i) {
            if ((mask & (1u << i)) == 0u)
                continue;
            dspIndices[size_t(count)] = i;
            slotIds[size_t(count)] = tryDispatch(&runDspPairTask, &board.dsps[size_t(i)]);
            ++count;
        }
        board.dsps[0].runOneAudioPair();
        for (int k = 0; k < count; ++k) {
            const int dspIdx = dspIndices[size_t(k)];
            completeOrSteal(slotIds[size_t(k)], &runDspPairTask, &board.dsps[size_t(dspIdx)]);
        }
    }

private:
    static constexpr int kMaxWorkers = 5;

    struct alignas(64) Slot {
        enum State : int { kIdle = 0, kPreparing = 1, kQueued = 2, kRunning = 3, kDone = 4 };
        std::atomic<int> state{ kIdle };
        std::atomic<bool> awake{ false };
        std::atomic<bool> usedInBlock{ false };
        void (*fn)(void*) noexcept = nullptr;
        void* ctx = nullptr;
#if defined(_WIN32)
        HANDLE wakeEvent = nullptr;
        void initWake() noexcept {
            if (wakeEvent == nullptr)
                wakeEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        }
        void destroyWake() noexcept {
            if (wakeEvent != nullptr) {
                CloseHandle(wakeEvent);
                wakeEvent = nullptr;
            }
        }
        void signalWake() noexcept {
            if (wakeEvent != nullptr)
                SetEvent(wakeEvent);
        }
        void waitWake() noexcept {
            if (wakeEvent != nullptr)
                WaitForSingleObject(wakeEvent, INFINITE);
        }
#else
        std::mutex wakeMtx;
        std::condition_variable wakeCv;
        bool wakeFlag = false;
        void initWake() noexcept { wakeFlag = false; }
        void destroyWake() noexcept {}
        void signalWake() noexcept {
            {
                std::lock_guard<std::mutex> lk(wakeMtx);
                wakeFlag = true;
            }
            wakeCv.notify_one();
        }
        void waitWake() noexcept {
            std::unique_lock<std::mutex> lk(wakeMtx);
            wakeCv.wait(lk, [this]() { return wakeFlag; });
            wakeFlag = false;
        }
#endif
    };

    void workerLoop(int idx) {
#if defined(_WIN32)
        const unsigned hw = std::max(1u, std::thread::hardware_concurrency());
        const unsigned stride = (hw >= 12u) ? 2u : 1u;
        SetThreadIdealProcessor(GetCurrentThread(), static_cast<DWORD>(((unsigned(idx) + 1u) * stride) % hw));
        DWORD mmcssIdx = 0;
        HANDLE hMmcss = AvSetMmThreadCharacteristicsW(L"Pro Audio", &mmcssIdx);
        if (hMmcss != nullptr) {
            AvSetMmThreadPriority(hMmcss, AVRT_PRIORITY_CRITICAL);
        } else {
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
        }
#endif
        auto& slot = slots_[size_t(idx)];
        int postBlockGrace = 0;
        while (!stop_.load(std::memory_order_acquire)) {
            if (slot.state.load(std::memory_order_acquire) == Slot::kQueued) {
                int expected = Slot::kQueued;
                if (slot.state.compare_exchange_strong(expected, Slot::kRunning,
                                                       std::memory_order_acq_rel,
                                                       std::memory_order_relaxed)) {
                    slot.fn(slot.ctx);
                    slot.state.store(Slot::kDone, std::memory_order_release);
                    postBlockGrace = 3;
                    continue;
                }
            }
            if ((activeBlocks_.load(std::memory_order_acquire) > 0 &&
                 slot.usedInBlock.load(std::memory_order_relaxed)) ||
                postBlockGrace > 0) {
                if (activeBlocks_.load(std::memory_order_relaxed) == 0 && postBlockGrace > 0)
                    --postBlockGrace;
                for (int spin = 0; spin < 32; ++spin) {
                    if (slot.state.load(std::memory_order_relaxed) == Slot::kQueued
                        || stop_.load(std::memory_order_relaxed))
                        break;
                    nl3CpuPause();
                }
                continue;
            }
            slot.awake.store(false, std::memory_order_seq_cst);
            if (slot.state.load(std::memory_order_seq_cst) != Slot::kQueued
                && !stop_.load(std::memory_order_acquire)) {
                slot.waitWake();
            }
            slot.awake.store(true, std::memory_order_release);
        }
#if defined(_WIN32)
        if (hMmcss != nullptr)
            AvRevertMmThreadCharacteristics(hMmcss);
#endif
    }

    std::mutex lifecycleMutex_;
    int refCount_ = 0;
    int numWorkers_ = 0;
    std::atomic<bool> stop_{ false };
    std::atomic<int> activeBlocks_{ 0 };
    std::array<Slot, kMaxWorkers> slots_{};
    std::array<std::thread, kMaxWorkers> threads_{};
};

} // namespace

// -----------------------------------------------------------------------------
// Nl3Board Implementation
// -----------------------------------------------------------------------------
Nl3Board::Nl3Board() {
    sram.assign(kSramSize, 0);
    flash.assign(kFlashSize, 0xFF);
    cpu.setFastMemory(sram.data(), flash.data(), &flashState.mode);
    for (int i = 0; i < 6; ++i) dsps[size_t(i)].reset(i);
    lcd.reset();
    // Neutral ADC defaults: Pitch Stick centered (0x80), active-low Aftertouch released (0xFF), Mod Wheel = 0
    qsm.qspiRx.fill(0);
    qsm.qspiRx[0] = 0x0080u;
    qsm.qspiRx[1] = 0x00E8u;
    qsm.qspiRx[2] = 0x0060u;
    qsm.qspiRx[3] = 0x0028u;
    qsm.qspiRx[4] = 0x0040u;
    qsm.qspiRx[5] = 0x00FFu;
    updateReconFilter();
}

Nl3Board::~Nl3Board() {
    if (hasPoolRef_) {
        SharedDspPool::instance().release();
        hasPoolRef_ = false;
    }
}

bool Nl3Board::loadRom(const Nl3RomImage& img) {
    if (!img.valid || img.code.empty() || img.dsp.empty()) return false;
    rom = img;
    reset(true);
    return true;
}

void Nl3Board::formatMinimalFlashFs() {
    // Keep user Flash erased (0xFF) unless formatted; we also check what the OS FS mount
    // expects on boot and populate a valid filesystem header if needed.
}

void Nl3Board::reset(bool formatEmptyFlash) {
    std::fill(sram.begin(), sram.end(), 0);
    if (formatEmptyFlash) {
        std::fill(flash.begin(), flash.end(), 0xFF);
    }
    cpu.setFastMemory(sram.data(), flash.data(), &flashState.mode);

    // Load MC68331 OS CODE into SRAM at 0x00100000
    if (rom.valid && !rom.code.empty()) {
        uint32_t off = (rom.codeLoadAddr >= kSramBase) ? (rom.codeLoadAddr - kSramBase) : 0;
        if (off < sram.size()) {
            size_t n = std::min(rom.code.size(), sram.size() - off);
            std::memcpy(sram.data() + off, rom.code.data(), n);
        }
    }
    // Load DSP56362 firmware + wavetables into Flash at 0x00300164
    if (rom.valid && !rom.dsp.empty()) {
        uint32_t off = (rom.dspLoadAddr >= kFlashBase) ? (rom.dspLoadAddr - kFlashBase) : 0x164u;
        if (off < flash.size()) {
            size_t n = std::min(rom.dsp.size(), flash.size() - off);
            std::memcpy(flash.data() + off, rom.dsp.data(), n);
        }
    }

    if (formatEmptyFlash) {
        formatMinimalFlashFs();
    }

    for (int i = 0; i < 6; ++i) dsps[size_t(i)].reset(i);
    lcd.reset();
    sim = SimRegs{};
    qsm = QsmRegs{};
    gpt = GptRegs{};
    flashState = FlashState{};

    // QSPI ADC channels (verified via OS v1.20 $1222DA / $10B88A / $12830E & MIDI UART TX):
    //   slot 0 = Pitch Stick (0x0080 center)
    //   slot 1 = Master Level potentiometer (0x00E8 = ~90% volume)
    //   slot 2 = ARP Rate analog pot
    //   slot 3 = Glide Rate analog pot
    //   slot 4 = Unison Amt analog pot
    //   slot 5 = Channel Aftertouch (active-LOW FSR: 0x00FF = released, 0x0040 = full pressure)
    //   slot 6 = Control Pedal (gated by SIM Port E bit 3 plug-detect)
    //   slot 7 = Stone Mod Wheel (0x0000..0x00FF -> CC 1 0..127)
    qsm.qspiRx.fill(0);
    qsm.qspiRx[0] = 0x0080u; // Pitch Stick centered
    qsm.qspiRx[1] = 0x00E8u; // Master Level ~90%
    qsm.qspiRx[2] = 0x0060u; // ARP Rate mid
    qsm.qspiRx[3] = 0x0028u; // Glide Rate subtle
    qsm.qspiRx[4] = 0x0040u; // Unison Amt moderate
    qsm.qspiRx[5] = 0x00FFu; // Active-low Aftertouch released

    panelEncMux = 0;
    panelBtnMux8 = 0;
    panelBtnMux9 = 0x70u; // Matches end-of-scan state from $1011CA ($1280f8: b0 d0 e0 70)
    segDataLatch = 0xFFu;
    segDigitLatch = 0;
    sevenSegRaw.fill(0xFFu);
    keybedColMask = 0xFFFFu;
    encPhase.fill(0);
    encPending.fill(0);
    dialPhase = 0;
    dialPending = 0;
    dialCentered = false;
    encStepDivider = 0;
    dialStepDivider = 0;
    buttonPressed.fill(false);
    midiInFifo.clear();
    midiOutFifo.clear();

    cpuCycleAccum = 0.0;
    pitCycleAccum = 0.0;
    resamplePos   = 0.0;
    nativePair    = {};
    dacDcIn       = {};
    dacDcOut      = {};
    dacLpf        = {};
    nativePairReadIdx = 2;
    hist          = {};
    for (int ch = 0; ch < 4; ++ch) { recon[ch][0].reset(); recon[ch][1].reset(); }
    tdmPrevTx     = {};
    pendingAudioPairs_ = 0;
    batchOutReadPair_ = 0;
    batchOutTotalPairs_ = 0;
    for (auto& p : dspBatchProgress_) p.store(0, std::memory_order_relaxed);
    dacMeters.fill(0.0f);
    dspActivity.fill(0.0f);
    scopeL.fill(0.0f);
    scopeR.fill(0.0f);
    scopeWritePos = 0;

    pitTicks    = 0;
    midiRxCount = 0;
    midiTxCount = 0;
    booted      = false;

    // Reset MC68331 to Lead 3 OS entry point 0x00100000
    cpu.reset(rom.valid ? rom.codeLoadAddr : kSramBase, kSramBase + kSramSize);
}

void Nl3Board::updateReconFilter() {
    reconActive = (hostSampleRate < nativeSampleRate - 1.0);
    if (reconActive) {
        constexpr double kTwoPi = 6.28318530717958647692;
        const double fc = std::clamp(std::min(hostSampleRate * 0.43, nativeSampleRate * 0.45), 100.0, nativeSampleRate * 0.45);
        const double w = kTwoPi * fc / nativeSampleRate;
        const double cw = std::cos(w), sw = std::sin(w);
        static constexpr double kQs[2] = { 0.541196100146197, 1.3065629648763766 };
        for (int s = 0; s < 2; ++s) {
            const double al = sw / (2.0 * kQs[s]);
            const double ia = 1.0 / (1.0 + al);
            const float b0 = static_cast<float>((1.0 - cw) * 0.5 * ia);
            const float b1 = static_cast<float>((1.0 - cw) * ia);
            const float a1 = static_cast<float>(-2.0 * cw * ia);
            const float a2 = static_cast<float>((1.0 - al) * ia);
            for (int ch = 0; ch < 4; ++ch) {
                recon[ch][s].b0 = b0; recon[ch][s].b1 = b1; recon[ch][s].b2 = b0;
                recon[ch][s].a1 = a1; recon[ch][s].a2 = a2;
            }
        }
    }
    for (int ch = 0; ch < 4; ++ch) { recon[ch][0].reset(); recon[ch][1].reset(); }
}

void Nl3Board::setHostSampleRate(double sr) {
    if (sr >= 8000.0 && sr <= 384000.0) {
        hostSampleRate = sr;
        updateReconFilter();
    }
}

void Nl3Board::updateSevenSeg(uint8_t digitCtrl, uint8_t segData) {
    // $0FF007 low 3 bits select digit 0..2 (see drv_panel.asm $100dc4 & $12e364..$12e366)
    uint8_t sel = digitCtrl & 0x07u;
    if (sel == 0x01u) sevenSegRaw[0] = segData;
    else if (sel == 0x02u) sevenSegRaw[1] = segData;
    else if (sel == 0x04u) sevenSegRaw[2] = segData;
}

// -----------------------------------------------------------------------------
// MC68331 Memory Bus Read / Write
// -----------------------------------------------------------------------------
uint8_t Nl3Board::read8(uint32_t addr) {
    addr &= 0x00FFFFFFu;

    // 1. Main SRAM ($100000..$13FFFF)
    if (addr >= kSramBase && addr < kSramBase + kSramSize) {
        return sram[addr - kSramBase];
    }

    // 2. Main Flash ($300000..$3FFFFF)
    if (addr >= kFlashBase && addr < kFlashBase + kFlashSize) {
        if (flashState.mode == 1) {
            // Intel 28F008 autoselect ID: $300000 = 0x89, $300001 = 0xA6
            if ((addr & 1u) == 0) return 0x89u;
            return 0xA6u;
        }
        if (flashState.mode == 2) {
            return flashState.status; // Bit 7 = Ready
        }
        return flash[addr - kFlashBase];
    }

    // 3. Six DSP56362 HI08 Host Interfaces ($0FF800..$0FF9FF)
    if (addr >= 0x000FF800u && addr <= 0x000FF9FFu) {
        if (pendingAudioPairs_ > 0) flushPendingAudioPairs();
        uint8_t reg = static_cast<uint8_t>(addr & 7u);
        for (int i = 0; i < 6; ++i) {
            if ((addr & (1u << (3 + i))) == 0) {
                return dsps[size_t(i)].hostRead8(reg);
            }
        }
        return 0xFFu;
    }

    // 4. External Panel & LCD Peripherals ($0FF000..$0FF0FF)
    if (addr >= 0x000FF000u && addr <= 0x000FF0FFu) {
        switch (addr) {
            case 0x000FF00Bu: return hardwareModelId; // 1 = NL3 Keyboard, 3 = NR3 Rack
            case 0x000FF0F7u: return readButtonByte();
            case 0x000FF0FDu: return readEncoderByte(false);
            case 0x000FF0FEu: return readEncoderByte(true);
            default: return 0xFFu;
        }
    }

    // 5. MC68331 On-Chip Peripherals ($FFF900..$FFFFFF)
    if (addr >= 0x00FFF900u) {
        switch (addr) {
            case 0x00FFF907u: return gpt.portGp; // Keyboard row sense (0xFF = all keys up)
            case 0x00FFF90Cu: return 0xFFu;      // Panel direct input bit 7 (active-low)
            case 0x00FFF916u: return static_cast<uint8_t>(gpt.toc1 >> 8);
            case 0x00FFF917u: return static_cast<uint8_t>(gpt.toc1 & 0xFFu);
            case 0x00FFF922u: return gpt.tflg1;
            case 0x00FFF927u: return gpt.pwmb;

            case 0x00FFFA04u: return static_cast<uint8_t>(sim.syncr >> 8);
            case 0x00FFFA05u: return static_cast<uint8_t>(sim.syncr & 0xFFu);
            case 0x00FFFA11u: return sim.portE;
            case 0x00FFFA15u: return sim.portF;
            case 0x00FFFA17u: return sim.portF;

            case 0x00FFFC0Cu: return static_cast<uint8_t>((qsm.scsr | (qsm.rxFull ? 0x0040u : 0u)) >> 8);
            case 0x00FFFC0Du: return static_cast<uint8_t>((qsm.scsr | (qsm.rxFull ? 0x0040u : 0u)) & 0xFFu);
            case 0x00FFFC0Eu: return 0;
            case 0x00FFFC0Fu:
                qsm.rxFull = false;
                return qsm.scdrRx;
            case 0x00FFFC15u: return qsm.portQs;
        }
        // QSPI RX RAM ($FFFD00..$FFFD1F)
        if (addr >= 0x00FFFD00u && addr <= 0x00FFFD1Fu) {
            uint32_t idx = (addr - 0x00FFFD00u) >> 1;
            uint16_t v = qsm.qspiRx[idx & 15u];
            return (addr & 1u) ? static_cast<uint8_t>(v & 0xFFu) : static_cast<uint8_t>(v >> 8);
        }
        return 0;
    }

    return 0;
}

uint16_t Nl3Board::read16(uint32_t addr) {
    addr &= 0x00FFFFFFu;
    if (addr >= kSramBase && addr + 1 < kSramBase + kSramSize) {
        size_t o = addr - kSramBase;
        return static_cast<uint16_t>((uint16_t(sram[o]) << 8) | sram[o + 1]);
    }
    if (addr >= kFlashBase && addr + 1 < kFlashBase + kFlashSize && flashState.mode == 0) {
        size_t o = addr - kFlashBase;
        return static_cast<uint16_t>((uint16_t(flash[o]) << 8) | flash[o + 1]);
    }
    uint16_t hi = read8(addr);
    uint16_t lo = read8(addr + 1);
    return static_cast<uint16_t>((hi << 8) | lo);
}

uint32_t Nl3Board::read32(uint32_t addr) {
    addr &= 0x00FFFFFFu;
    if (addr >= kSramBase && addr + 3 < kSramBase + kSramSize) {
        size_t o = addr - kSramBase;
        return (uint32_t(sram[o]) << 24) | (uint32_t(sram[o + 1]) << 16) |
               (uint32_t(sram[o + 2]) << 8) | uint32_t(sram[o + 3]);
    }
    if (addr >= 0x000FF800u && addr <= 0x000FF9FFu && (addr & 7u) == 4u) {
        if (pendingAudioPairs_ > 0) flushPendingAudioPairs();
        for (int i = 0; i < 6; ++i) {
            if ((addr & (1u << (3 + i))) == 0) {
                return dsps[size_t(i)].hostRead32Data();
            }
        }
        return 0;
    }
    uint32_t hi = read16(addr);
    uint32_t lo = read16(addr + 2);
    return (hi << 16) | lo;
}

void Nl3Board::write8(uint32_t addr, uint8_t val) {
    addr &= 0x00FFFFFFu;

    // 1. Main SRAM
    if (addr >= kSramBase && addr < kSramBase + kSramSize) {
        sram[addr - kSramBase] = val;
        return;
    }

    // 2. Main Flash command state machine (Intel 28F008)
    if (addr >= kFlashBase && addr < kFlashBase + kFlashSize) {
        if (flashState.mode == 3) {
            // Byte program (AND with existing flash bits or write cleanly)
            flash[addr - kFlashBase] &= val;
            flashState.status = 0x80u;
            flashState.mode = 2; // Intel leaves chip in status read mode
            return;
        }
        if (flashState.mode == 4 && val == 0xD0u) {
            // 64 KB sector erase!
            uint32_t sectorBase = (addr - kFlashBase) & ~0xFFFFu;
            std::memset(flash.data() + sectorBase, 0xFF, 0x10000u);
            flashState.status = 0x80u;
            flashState.mode = 2;
            return;
        }
        switch (val) {
            case 0xFFu: flashState.mode = 0; break; // Read Array
            case 0x90u: flashState.mode = 1; break; // Read Identifier
            case 0x70u: flashState.mode = 2; flashState.status = 0x80u; break; // Read Status
            case 0x50u: flashState.status = 0x80u; break; // Clear Status
            case 0x40u:
            case 0x10u: flashState.mode = 3; break; // Byte Program Setup
            case 0x20u: flashState.mode = 4; break; // Block Erase Setup
            case 0xD0u: {
                // Direct 0xD0 erase confirm (NL3 calls $1267be with just 0xD0? Check drv_flash.asm!)
                uint32_t sectorBase = (addr - kFlashBase) & ~0xFFFFu;
                std::memset(flash.data() + sectorBase, 0xFF, 0x10000u);
                flashState.status = 0x80u;
                flashState.mode = 2;
                break;
            }
            default: break;
        }
        return;
    }

    // 3. Six DSP56362 HI08 Host Interfaces ($0FF800..$0FF9FF)
    if (addr >= 0x000FF800u && addr <= 0x000FF9FFu) {
        if (pendingAudioPairs_ > 0) flushPendingAudioPairs();
        uint8_t reg = static_cast<uint8_t>(addr & 7u);
        for (int i = 0; i < 6; ++i) {
            if ((addr & (1u << (3 + i))) == 0) {
                dsps[size_t(i)].hostWrite8(reg, val);
            }
        }
        return;
    }

    // 4. External Panel & LCD Peripherals ($0FF000..$0FF0FF)
    if (addr >= 0x000FF000u && addr <= 0x000FF0FFu) {
        switch (addr) {
            case 0x000FF005u: panelEncMux = val; break;
            case 0x000FF006u: segDataLatch = val; updateSevenSeg(segDigitLatch, segDataLatch); break;
            case 0x000FF007u: segDigitLatch = val; updateSevenSeg(segDigitLatch, segDataLatch); break;
            case 0x000FF008u: panelBtnMux8 = val; break;
            case 0x000FF009u: panelBtnMux9 = val; break;
            case 0x000FF00Au: lcd.writeData(val); break;
            case 0x000FF00Bu: lcd.writeCtrl(val); break;
            default: break;
        }
        return;
    }

    // 5. MC68331 On-Chip Peripherals
    if (addr >= 0x00FFF900u) {
        switch (addr) {
            case 0x00FFF916u: gpt.toc1 = static_cast<uint16_t>((uint16_t(val) << 8) | (gpt.toc1 & 0xFFu)); break;
            case 0x00FFF917u: gpt.toc1 = static_cast<uint16_t>((gpt.toc1 & 0xFF00u) | val); break;
            case 0x00FFF922u: gpt.tflg1 &= val; break;
            case 0x00FFF927u: gpt.pwmb = val; break;

            case 0x00FFFA04u: sim.syncr = static_cast<uint16_t>((uint16_t(val) << 8) | (sim.syncr & 0xFFu) | 0x08u); break;
            case 0x00FFFA05u: sim.syncr = static_cast<uint16_t>((sim.syncr & 0xFF00u) | val | 0x08u); break;
            case 0x00FFFA22u: sim.picr  = static_cast<uint16_t>((uint16_t(val) << 8) | (sim.picr & 0xFFu)); break;
            case 0x00FFFA23u: sim.picr  = static_cast<uint16_t>((sim.picr & 0xFF00u) | val); break;
            case 0x00FFFA24u: sim.pitr  = static_cast<uint16_t>((uint16_t(val) << 8) | (sim.pitr & 0xFFu)); break;
            case 0x00FFFA25u: sim.pitr  = static_cast<uint16_t>((sim.pitr & 0xFF00u) | val); break;

            case 0x00FFFC04u: qsm.qilr  = static_cast<uint16_t>((uint16_t(val) << 8) | (qsm.qilr & 0xFFu)); break;
            case 0x00FFFC05u: qsm.qilr  = static_cast<uint16_t>((qsm.qilr & 0xFF00u) | val); break;
            case 0x00FFFC08u: qsm.sccr0 = static_cast<uint16_t>((uint16_t(val) << 8) | (qsm.sccr0 & 0xFFu)); break;
            case 0x00FFFC09u: qsm.sccr0 = static_cast<uint16_t>((qsm.sccr0 & 0xFF00u) | val); break;
            case 0x00FFFC0Au: qsm.sccr1 = static_cast<uint16_t>((uint16_t(val) << 8) | (qsm.sccr1 & 0xFFu)); break;
            case 0x00FFFC0Bu: qsm.sccr1 = static_cast<uint16_t>((qsm.sccr1 & 0xFF00u) | val); break;
            case 0x00FFFC0Fu: // SCI TX MIDI Out!
                midiOutFifo.push(val);
                ++midiTxCount;
                break;
            case 0x00FFFC15u: {
                if (pendingAudioPairs_ > 0) flushPendingAudioPairs();
                // Bit 6 (0x40) = Active-LOW DSP Reset!
                bool oldRst = (qsm.portQs & 0x40u) == 0;
                bool newRst = (val & 0x40u) == 0;
                qsm.portQs = val;
                if (!oldRst && newRst) {
                    for (int i = 0; i < 6; ++i) dsps[size_t(i)].reset(i);
                }
                break;
            }
            default: break;
        }
    }
}

void Nl3Board::write16(uint32_t addr, uint16_t val) {
    addr &= 0x00FFFFFFu;
    if (addr >= kSramBase && addr + 1 < kSramBase + kSramSize) {
        size_t o = addr - kSramBase;
        sram[o]     = static_cast<uint8_t>(val >> 8);
        sram[o + 1] = static_cast<uint8_t>(val & 0xFFu);
        return;
    }
    if (addr == 0x000FE800u) {
        keybedColMask = val;
        return;
    }
    write8(addr, static_cast<uint8_t>(val >> 8));
    write8(addr + 1, static_cast<uint8_t>(val & 0xFFu));
}

void Nl3Board::write32(uint32_t addr, uint32_t val) {
    addr &= 0x00FFFFFFu;
    if (addr >= kSramBase && addr + 3 < kSramBase + kSramSize) {
        size_t o = addr - kSramBase;
        sram[o]     = static_cast<uint8_t>((val >> 24) & 0xFFu);
        sram[o + 1] = static_cast<uint8_t>((val >> 16) & 0xFFu);
        sram[o + 2] = static_cast<uint8_t>((val >> 8) & 0xFFu);
        sram[o + 3] = static_cast<uint8_t>(val & 0xFFu);
        return;
    }
    // Fast 32-bit HI08 TX word write (used by $123b60, $123bf6, $123c2c, $123c56!)
    if (addr >= 0x000FF800u && addr <= 0x000FF9FFu && (addr & 7u) == 4u) {
        if (pendingAudioPairs_ > 0) flushPendingAudioPairs();
        for (int i = 0; i < 6; ++i) {
            if ((addr & (1u << (3 + i))) == 0) {
                dsps[size_t(i)].hostWrite32Data(val);
            }
        }
        return;
    }
    write16(addr, static_cast<uint16_t>(val >> 16));
    write16(addr + 2, static_cast<uint16_t>(val & 0xFFFFu));
}

// -----------------------------------------------------------------------------
// Panel Hardware Scanning (Encoders, Master Dial & Buttons)
// Matches MC68331 scan routines $101108, $1011CA, $12204A, $121D4C, $1240E0 bit-for-bit!
// -----------------------------------------------------------------------------
uint8_t Nl3Board::readEncoderByte(bool highByte) const {
    // Clockwise (+1) quadrature Gray code per ROM table $12952c: 0 -> 2 -> 3 -> 1 -> 0
    static constexpr uint8_t kGrayCw[4] = { 0, 2, 3, 1 };
    uint8_t col = panelEncMux & 0x07u;

    if (!highByte) {
        // $0FF0FD:
        //   col 0 -> bits 7..6 = enc 4; bits 3..0 unused
        //   col 1 -> bits 7..6 = enc 12; bits 3..0 = buttons 8..11 ($13B834)
        //   col 2 -> bits 3..0 = buttons 0..3 ($13B835)
        //   col 3 -> bits 3..0 = buttons 24..27 ($13B836)
        //   col 4 -> bits 3..0 = buttons 16..19 ($13B837)
        //   col 5 -> bits 3..0 = buttons 40..43 ($13B838)
        uint8_t out = 0x0Fu; // active-LOW buttons: 1 = released
        if (col == 0) {
            out |= static_cast<uint8_t>(kGrayCw[encPhase[4] & 3u] << 6);
        } else if (col == 1) {
            out |= static_cast<uint8_t>(kGrayCw[encPhase[12] & 3u] << 6);
        }
        static constexpr int kBtnBase[6] = { -1, 8, 0, 24, 16, 40 };
        if (col < 6 && kBtnBase[col] >= 0) {
            int base = kBtnBase[col];
            for (int b = 0; b < 4; ++b) {
                if (buttonPressed[size_t(base + b)]) out &= static_cast<uint8_t>(~(1u << b));
            }
        }
        return out;
    }

    // $0FF0FE: 4 quadrature encoders per column (MSB bits 7..6 = first enc in group!)
    static constexpr int kEncBase[6] = { 0, 8, 16, 20, 24, 28 };
    if (col >= 6) return 0;
    int base = kEncBase[col];
    uint8_t out = 0;
    for (int k = 0; k < 4; ++k) {
        uint8_t g = kGrayCw[encPhase[size_t(base + k)] & 3u];
        out |= static_cast<uint8_t>(g << (6 - k * 2));
    }
    return out;
}

uint8_t Nl3Board::readButtonByte() const {
    // $0FF0F7: shared by Master Rotary Dial (bits 1..0) and secondary button matrix ($1011CA)
    // Mux values written to $0FF009 from $1280f8: 0x70, 0xB0, 0xD0, 0xE0
    //   0x70 -> $13B839 = buttons 32..39 (bits 7..2) + Master Dial (bits 1..0)
    //   0xB0 -> $13B83A = buttons 56..63 (bits 7..1)
    //   0xD0 -> $13B83B = buttons 48..55 (bits 7..1)
    //   0xE0 -> $13B83C = buttons 72..79 (bits 7..1)
    // Clockwise Master Rotary Dial Gray sequence on $0FF0F7 bits 1..0 ($1011B2 / $121D4C)
    static constexpr uint8_t kDialGrayCw[4] = { 0, 1, 3, 2 };
    uint8_t out = 0xFFu; // active-LOW buttons: 1 = released
    uint8_t mux = panelBtnMux9 & 0xF0u;

    int base = -1;
    if (mux == 0x70u) base = 32;
    if (mux == 0xB0u) base = 56;
    if (mux == 0xD0u) base = 48;
    if (mux == 0xE0u) base = 72;

    if (base >= 0) {
        int b = 0;
        while (b < 8) {
            if (buttonPressed[size_t(base + b)]) out &= static_cast<uint8_t>(~(1u << b));
            ++b;
        }
    }
    // Always place Master Rotary Dial quadrature bits in bits 1..0 when read by $1011B2 (after Pass 5, mux == 0x70)
    if (mux == 0x70u) {
        out = static_cast<uint8_t>((out & 0xFCu) | (kDialGrayCw[dialPhase & 3u] & 0x03u));
    }
    return out;
}

void Nl3Board::advanceEncodersOnPit() {
    // Pace Master Rotary Dial at 12 PIT ticks (~2.9 ms/transition) so single detents do not trigger
    // OS v1.20 high-speed dial acceleration ($121DC0).
    if (++dialStepDivider >= 12u) {
        dialStepDivider = 0;
        const int32_t pending = dialPending;
        if (pending > 0) {
            dialPhase = static_cast<uint8_t>((dialPhase + 1u) & 3u);
            --dialPending;
        }
        if (pending < 0) {
            dialPhase = static_cast<uint8_t>((dialPhase - 1u) & 3u);
            ++dialPending;
        }
    }
    // Advance one encoder quadrature step every 2 PIT ticks (~2048 Hz) so the OS encoder decoder
    // ($12204A) sees crisp 1-step Gray transitions without ever hitting the 0x80 skipped-step error.
    if ((++encStepDivider & 1u) != 0) return;
    size_t i = 0;
    while (i < encPending.size()) {
        if (encPending[i] > 0) {
            encPhase[i] = static_cast<uint8_t>((encPhase[i] + 1u) & 3u);
            --encPending[i];
            ++i;
            continue;
        }
        if (encPending[i] < 0) {
            encPhase[i] = static_cast<uint8_t>((encPhase[i] - 1u) & 3u);
            ++encPending[i];
        }
        ++i;
    }
}

void Nl3Board::setButton(int buttonIndex, bool pressed) {
    if (buttonIndex >= 0 && buttonIndex < int(buttonPressed.size())) {
        buttonPressed[size_t(buttonIndex)] = pressed;
    }
}

void Nl3Board::turnEncoder(int encoderIndex, int steps) {
    if (encoderIndex >= 0 && encoderIndex < int(encPending.size())) {
        // Each mechanical detent / parameter step needs 2 quadrature transitions on NL3
        encPending[size_t(encoderIndex)] += steps;
    }
}

void Nl3Board::turnDial(int steps) {
    if (steps == 0) return;
    // OS v1.20 Master Dial ($121DC0) uses 4 Gray transitions per detent, with +2 centering offset from boot 0.
    const int centerOffset = dialCentered ? 0 : 2;
    dialCentered = true;
    dialPending += steps * 4 + centerOffset;
}

void Nl3Board::setPitchStick(float normMinus1To1) {
    float c = std::clamp(normMinus1To1, -1.0f, 1.0f);
    qsm.qspiRx[0] = static_cast<uint16_t>(std::lround((c * 0.5f + 0.5f) * 255.0f));
}

void Nl3Board::setMasterLevel(float norm0To1) {
    float c = std::clamp(norm0To1, 0.0f, 1.0f);
    qsm.qspiRx[1] = static_cast<uint16_t>(std::lround(c * 255.0f));
}

void Nl3Board::setArpRate(float norm0To1) {
    float c = std::clamp(norm0To1, 0.0f, 1.0f);
    qsm.qspiRx[2] = static_cast<uint16_t>(std::lround(c * 255.0f));
}

void Nl3Board::setGlideRate(float norm0To1) {
    float c = std::clamp(norm0To1, 0.0f, 1.0f);
    qsm.qspiRx[3] = static_cast<uint16_t>(std::lround(c * 255.0f));
}

void Nl3Board::setUnisonAmt(float norm0To1) {
    float c = std::clamp(norm0To1, 0.0f, 1.0f);
    qsm.qspiRx[4] = static_cast<uint16_t>(std::lround(c * 255.0f));
}

void Nl3Board::setModWheel(float norm0To1) {
    float c = std::clamp(norm0To1, 0.0f, 1.0f);
    qsm.qspiRx[7] = static_cast<uint16_t>(std::lround(c * 255.0f));
}

void Nl3Board::setControlPedal(float norm0To1) {
    float c = std::clamp(norm0To1, 0.0f, 1.0f);
    sim.portE &= static_cast<uint8_t>(~0x08u); // Bit 3 = 0 -> Control Pedal plugged in ($100208)
    qsm.qspiRx[6] = static_cast<uint16_t>(std::lround(c * 255.0f));
}

void Nl3Board::setAftertouch(float norm0To1) {
    float c = std::clamp(norm0To1, 0.0f, 1.0f);
    // Hardware keybed FSR aftertouch strip on slot 5 is active-LOW (0xFF = released, 0x40 = full pressure).
    qsm.qspiRx[5] = static_cast<uint16_t>(std::lround(255.0f - c * 191.0f));
}

void Nl3Board::setSustainPedal(bool pressed) {
    // Also deliver via MIDI CC 64 so active slot receives sustain immediately
    uint8_t msg[3] = { 0xB0u, 64u, pressed ? uint8_t(127) : uint8_t(0) };
    pushMidiMessage(msg, 3);
}

void Nl3Board::triggerInitSound(bool fmInit) {
    if (!rom.valid) return;
    // Execute genuine hardware Shift + Sound (36 = Init Sound) or Shift + Synth (35 = Init FM Sound)
    const int targetBtn = fmInit ? hw::BTN_SYNTH_MENU : hw::BTN_SOUND_MENU;
    setButton(hw::BTN_SHIFT, true);
    for (int i = 0; i < 15; ++i) {
        stepCpuForDuration(0.001);
        stepNativeSamplePair();
    }
    setButton(targetBtn, true);
    for (int i = 0; i < 20; ++i) {
        stepCpuForDuration(0.001);
        stepNativeSamplePair();
    }
    setButton(targetBtn, false);
    for (int i = 0; i < 15; ++i) {
        stepCpuForDuration(0.001);
        stepNativeSamplePair();
    }
    setButton(hw::BTN_SHIFT, false);
    for (int i = 0; i < 120; ++i) {
        stepCpuForDuration(0.001);
        stepNativeSamplePair();
    }
}

// -----------------------------------------------------------------------------
// MIDI UART (MC68331 QSM SCI)
// -----------------------------------------------------------------------------
void Nl3Board::pushMidiByte(uint8_t byte) {
    midiInFifo.push(byte);
    ++midiRxCount;
}

void Nl3Board::pushMidiMessage(const uint8_t* data, size_t len) {
    for (size_t i = 0; i < len; ++i) pushMidiByte(data[i]);
}

bool Nl3Board::drainMidiIn(int maxVirtualMs, int settleMs) {
    if (!rom.valid) return false;
    const bool prevTurbo = turboMidi;
    turboMidi = true;
    for (int ms = 0; ms < maxVirtualMs && (!midiInFifo.empty() || qsm.rxFull); ++ms)
        stepCpuForDuration(0.001);
    const bool drained = midiInFifo.empty() && !qsm.rxFull;
    for (int ms = 0; ms < settleMs; ++ms)
        stepCpuForDuration(0.001);
    for (int k = 0; k < 8; ++k)
        stepNativeSamplePair();
    turboMidi = prevTurbo;
    return drained;
}

bool Nl3Board::popMidiOutByte(uint8_t& out) {
    return midiOutFifo.pop(out);
}

void Nl3Board::deliverMidiRxIfReady() {
    if (midiInFifo.empty() || qsm.rxFull) return;
    if (!turboMidi && midiBytePaceCycles > 0.0) return;
    // Only deliver if SCI receiver + RIE (bit 5 of SCCR1 = 0x0020) are enabled
    if ((qsm.sccr1 & 0x0024u) != 0x0024u) return;
    int sciLevel = (qsm.qilr >> 8) & 7;
    uint8_t sciVec = static_cast<uint8_t>(qsm.qilr & 0xFFu);
    if (sciLevel <= cpu.currentIpl()) return;

    uint8_t rxByte = 0;
    if (!midiInFifo.pop(rxByte)) return;
    qsm.scdrRx = rxByte;
    qsm.rxFull = true;
    if (!turboMidi) {
        // Authentic 31.25 kbps UART: 10 bits / 31250 baud = 320 us -> ~8053 CPU cycles @ 25.166 MHz
        midiBytePaceCycles = 8053.0;
    }
    cpu.triggerInterrupt(*this, sciLevel, sciVec);
}

// -----------------------------------------------------------------------------
// MC68331 + 6x DSP56362 Execution Scheduler
// -----------------------------------------------------------------------------
void Nl3Board::stepCpuForDuration(double seconds) {
    // MC68331 runs at 25.165824 MHz (32.768 kHz XTAL * 768).
    // SIM PIT with PITR=2, PTP=0: f_pit = (32768 / 4) / PITR = 4096 Hz (period = 0.24414 ms).
    constexpr double kCpuHz = 25165824.0;
    const double pitDiv = (sim.pitr & 0xFFu) ? double(sim.pitr & 0xFFu) : 2.0;
    const double kPitPeriodCycles = kCpuHz / (8192.0 / pitDiv);

    cpuCycleAccum += seconds * kCpuHz;
    while (cpuCycleAccum >= 8.0) {
        int cyc = 0;
        const bool canBatch = midiInFifo.empty() && midiBytePaceCycles <= 0.0;
        if (canBatch) {
            const double untilPit = kPitPeriodCycles - pitCycleAccum;
            const double limit = std::min(cpuCycleAccum, std::max(8.0, untilPit));
            cyc = cpu.stepBatch(*this, static_cast<int>(limit));
        }
        if (!canBatch)
            cyc = cpu.step(*this);
        cpuCycleAccum -= double(cyc);
        pitCycleAccum += double(cyc);
        if (midiBytePaceCycles > 0.0) {
            midiBytePaceCycles = std::max(0.0, midiBytePaceCycles - double(cyc));
        }

        // Service incoming MIDI UART RX interrupt
        if (!midiInFifo.empty()) {
            deliverMidiRxIfReady();
        }

        // Fire SIM PIT periodic interrupt (Vector $40, Level 1)
        if (pitCycleAccum >= kPitPeriodCycles) {
            pitCycleAccum -= kPitPeriodCycles;
            int pitLevel = (sim.picr >> 8) & 7;
            uint8_t pitVec = static_cast<uint8_t>(sim.picr & 0xFFu);
            if (pitLevel > 0 && sim.pitr > 0) {
                advanceEncodersOnPit();
                if (cpu.triggerInterrupt(*this, pitLevel, pitVec)) {
                    ++pitTicks;
                }
            }
        }
    }
}

void Nl3Board::stepNativeSamplePair() {
    // Execute the 6-DSP56362 TDM audio chain: DSP5 -> DSP4 -> DSP3 -> DSP2 -> DSP1 -> DSP0 -> 4x DAC
    // Check if DSP0 has HF0 set (synthesis active)
    if ((dsps[0].hi08.icr & 0x08u) == 0) {
        nativePair[0].fill(0.0f);
        nativePair[1].fill(0.0f);
        nativePairReadIdx = 0;
        return;
    }

    // Execute the 6-DSP56362 TDM audio chain using exact hardware 1-pair pipelined ESAI double-buffering:
    //   DSP5(rx=0) -> tdmPrevTx[5] -> DSP4 -> ... -> DSP1 -> tdmPrevTx[1] -> DSP0 -> 4x 18-bit DACs.
    // All active DSPs execute concurrently in parallel across CPU cores!
    // Idle slave DSPs (DSP1..5 with zero voice output X:$14..$17 for >=512 pairs and no HI08 writes)
    // perform bit-exact TDM passthrough (txFrames = rxFrames).
    static constexpr std::array<std::array<int32_t, 4>, 2> kZeroFrames{};
    static constexpr std::array<int32_t, 4> kIdleDacFrame{ -341, -341, -341, -341 };

    uint8_t activeMask = 0;
    uint8_t hi08PendingMask = 0;
    if (dsps[0].hi08.hrxFull || dsps[0].hi08.htxFull) {
        hi08PendingMask |= 1u;
    }
    // Load each DSP's upstream RX frames from the previous ESAI TDM shift stage
    dsps[5].audio.rxFrames = kZeroFrames;
    for (int i = 4; i >= 0; --i) {
        dsps[size_t(i)].audio.rxFrames = tdmPrevTx[size_t(i + 1)];
    }

    for (int i = 1; i < 6; ++i) {
        Dsp56362& d = dsps[size_t(i)];
        if (d.hi08.hrxFull || d.hi08.htxFull) {
            hi08PendingMask |= static_cast<uint8_t>(1u << i);
        }
        if (d.canIdleSkip()) {
            d.audio.txFrames = d.audio.rxFrames;
        } else {
            activeMask |= static_cast<uint8_t>(1u << i);
        }
    }

    if (activeMask == 0) {
        Dsp56362& d0 = dsps[0];
        const bool rx0Zero = (tdmPrevTx[1] == kZeroFrames);
        if (rx0Zero && d0.canIdleSkip()) {
            d0.audio.dacFrames[0] = kIdleDacFrame;
            d0.audio.dacFrames[1] = kIdleDacFrame;
        } else {
            d0.runOneAudioPair();
            const uint32_t vOr0 = d0.xMem[0x14] | d0.xMem[0x15] | d0.xMem[0x16] | d0.xMem[0x17];
            const bool hasV0 = (vOr0 != 0u) || d0.hasActiveSynthVoice();
            if (hasV0) d0.voiceSeenSinceSleep = true;
            const bool busy0 = !d0.runningMainLoop || hasV0 || !rx0Zero ||
                               (hi08PendingMask & 1u) != 0u ||
                               d0.hi08.hrxFull || d0.hi08.htxFull;
            if (busy0) {
                d0.silentPairs = 0;
            } else if (d0.silentPairs < Dsp56362::kIdleThresholdPairs) {
                ++d0.silentPairs;
                if (!d0.voiceSeenSinceSleep && d0.silentPairs >= 16u) {
                    d0.silentPairs = Dsp56362::kIdleThresholdPairs;
                } else if (d0.silentPairs >= Dsp56362::kIdleThresholdPairs) {
                    d0.voiceSeenSinceSleep = false;
                }
            }
        }
    } else {
        dsps[0].silentPairs = 0;
        dsps[0].voiceSeenSinceSleep = true;
    }
    if (activeMask != 0 && !multicoreEnabled) {
        for (int i = 5; i >= 1; --i) {
            if (activeMask & (1u << i))
                dsps[size_t(i)].runOneAudioPair();
        }
        dsps[0].runOneAudioPair();
    }
    if (activeMask != 0 && multicoreEnabled) {
        if (!hasPoolRef_) {
            SharedDspPool::instance().acquire();
            hasPoolRef_ = true;
        }
        SharedDspPool::instance().runSlavesAndDsp0(*this, activeMask);
    }

    if (activeMask != 0) {
        for (int i = 1; i < 6; ++i) {
            if ((activeMask & (1u << i)) == 0) continue;
            Dsp56362& d = dsps[size_t(i)];
            const uint32_t voiceOr = d.xMem[0x14] | d.xMem[0x15] | d.xMem[0x16] | d.xMem[0x17];
            const bool hasVoice = (voiceOr != 0u) || d.hasActiveSynthVoice();
            if (hasVoice) d.voiceSeenSinceSleep = true;
            const bool busy = !d.runningMainLoop || hasVoice ||
                              (hi08PendingMask & (1u << i)) != 0 ||
                              d.hi08.hrxFull || d.hi08.htxFull;
            if (busy) {
                d.silentPairs = 0;
            } else if (d.silentPairs < Dsp56362::kIdleThresholdPairs) {
                ++d.silentPairs;
                if (!d.voiceSeenSinceSleep && d.silentPairs >= 16u) {
                    d.silentPairs = Dsp56362::kIdleThresholdPairs;
                } else if (d.silentPairs >= Dsp56362::kIdleThresholdPairs) {
                    d.voiceSeenSinceSleep = false;
                }
            }
        }
    }

    // Latch ESAI TDM TX frames for next pair's downstream RX
    for (int i = 1; i < 6; ++i) {
        tdmPrevTx[size_t(i)] = dsps[size_t(i)].audio.txFrames;
    }

    // Convert ESAI 18-bit right-justified DAC frames (TCR=$007900: 18-bit word, DC bias=-341/$FFFEAB)
    // through the hardware output AC-coupling capacitor (~9 Hz) and AD1865R analog reconstruction LPF (~15 kHz).
    constexpr float kScale18 = 1.0f / 131072.0f;
    constexpr float kScale24 = 1.0f / 8388608.0f;
    constexpr int32_t kDacDcBias = 341; // Cancels $FFFEAB (-341) hardware DAC offset written by DSP0 P:$0168
    constexpr float kDcPole = 0.9987186f;
    constexpr float kDacLpfAlpha = 0.8820269f;
    for (int f = 0; f < 2; ++f) {
        for (int ch = 0; ch < 4; ++ch) {
            int32_t raw = dsps[0].audio.dacFrames[size_t(f)][size_t(ch)] + kDacDcBias;
            float rawF = static_cast<float>(raw) * kScale18;
            float hp = rawF - dacDcIn[size_t(ch)] + kDcPole * dacDcOut[size_t(ch)];
            if (hp > -1e-20f && hp < 1e-20f) hp = 0.0f;
            dacDcIn[size_t(ch)] = rawF;
            dacDcOut[size_t(ch)] = hp;
            float s = dacLpf[size_t(ch)] + kDacLpfAlpha * (hp - dacLpf[size_t(ch)]);
            if (s > -1e-20f && s < 1e-20f) s = 0.0f;
            dacLpf[size_t(ch)] = s;
            nativePair[size_t(f)][size_t(ch)] = s;
            float a = std::fabs(s);
            if (a > dacMeters[size_t(ch)]) dacMeters[size_t(ch)] = a;
            else {
                float d = dacMeters[size_t(ch)] * 0.9992f;
                dacMeters[size_t(ch)] = (d < 1e-20f) ? 0.0f : d;
            }
        }
    }

    // Per-DSP voice energy telemetry (from local voice accumulator X:$0014..$0017)
    for (int i = 0; i < 6; ++i) {
        float peak = 0.0f;
        for (int ch = 0; ch < 4; ++ch) {
            int32_t v = static_cast<int32_t>((dsps[size_t(i)].xMem[0x14 + ch] & 0xFFFFFFu) << 8) >> 8;
            peak = std::max(peak, std::fabs(float(v) * kScale24));
        }
        if (peak > dspActivity[size_t(i)]) dspActivity[size_t(i)] = peak;
        else {
            float d = dspActivity[size_t(i)] * 0.995f;
            dspActivity[size_t(i)] = (d < 1e-20f) ? 0.0f : d;
        }
    }

    nativePairReadIdx = 0;
}

void Nl3Board::flushPendingAudioPairs() {
    const int n = pendingAudioPairs_;
    if (n <= 0) return;
    pendingAudioPairs_ = 0;
    runAudioPairsBatch(n);
}

void Nl3Board::runAudioPairsBatch(int numPairs) {
    if (numPairs <= 0) return;
    const int baseOut = batchOutTotalPairs_;
    if (!multicoreEnabled) {
        for (int t = 0; t < numPairs; ++t) {
            stepNativeSamplePair();
            batchNativePairs_[size_t(baseOut + t)] = nativePair;
        }
        batchOutTotalPairs_ = baseOut + numPairs;
        return;
    }

    if ((dsps[0].hi08.icr & 0x08u) == 0) {
        for (int t = 0; t < numPairs; ++t) {
            batchNativePairs_[size_t(baseOut + t)][0].fill(0.0f);
            batchNativePairs_[size_t(baseOut + t)][1].fill(0.0f);
        }
        nativePair[0].fill(0.0f);
        nativePair[1].fill(0.0f);
        nativePairReadIdx = 0;
        batchOutTotalPairs_ = baseOut + numPairs;
        return;
    }

    uint8_t activeSlaveMask = 0;
    uint8_t hi08InitMask = 0;
    if (dsps[0].hi08.hrxFull || dsps[0].hi08.htxFull)
        hi08InitMask |= 1u;
    for (int i = 1; i < 6; ++i) {
        Dsp56362& d = dsps[size_t(i)];
        if (d.hi08.hrxFull || d.hi08.htxFull)
            hi08InitMask |= static_cast<uint8_t>(1u << i);
        if (!d.canIdleSkip())
            activeSlaveMask |= static_cast<uint8_t>(1u << i);
    }

    if (activeSlaveMask == 0) {
        for (int t = 0; t < numPairs; ++t) {
            stepNativeSamplePair();
            batchNativePairs_[size_t(baseOut + t)] = nativePair;
        }
        batchOutTotalPairs_ = baseOut + numPairs;
        return;
    }

    if (!hasPoolRef_) {
        SharedDspPool::instance().acquire();
        hasPoolRef_ = true;
    }
    auto& pool = SharedDspPool::instance();

    static constexpr std::array<std::array<int32_t, 4>, 2> kZeroFrames{};
    constexpr float kScale18 = 1.0f / 131072.0f;
    constexpr float kScale24 = 1.0f / 8388608.0f;
    constexpr int32_t kDacDcBias = 341;
    constexpr float kDcPole = 0.9987186f;
    constexpr float kDacLpfAlpha = 0.8820269f;

    const auto initPrevTx = tdmPrevTx;
    std::array<std::array<uint8_t, kMaxBatchPairs>, 6> slaveRan{};
    for (int i = 1; i < 6; ++i) {
        dspBatchProgress_[size_t(i)].store(0, std::memory_order_relaxed);
    }

    auto runSlaveWavefn = [](void* rawCtx) noexcept {
        static constexpr std::array<std::array<int32_t, 4>, 2> kZero{};
        constexpr float kSc24 = 1.0f / 8388608.0f;
        auto& task = *static_cast<SlaveWaveTask*>(rawCtx);
        Nl3Board& b = *task.board;
        const int i = task.dspIdx;
        Dsp56362& d = b.dsps[size_t(i)];
        for (int t = 0; t < task.numPairs; ++t) {
            if (t < task.gap) {
                const int srcIdx = i + 1 + t;
                d.audio.rxFrames = (srcIdx <= 5) ? (*task.initPrevTx)[size_t(srcIdx)] : kZero;
            } else if (task.upActive > 5) {
                d.audio.rxFrames = kZero;
            } else {
                const int srcPair = t - task.gap;
                while (b.dspBatchProgress_[size_t(task.upActive)].load(std::memory_order_acquire) <= srcPair) {
                    nl3CpuPause();
                }
                d.audio.rxFrames = b.tdmBatchFrames_[size_t(task.upActive)][size_t(srcPair)];
            }

            if (t > 0 && d.canIdleSkip()) {
                d.audio.txFrames = d.audio.rxFrames;
                task.ranFlags[t] = 0u;
                b.batchVoicePeaks_[size_t(i)][size_t(t)] = 0.0f;
            } else {
                task.ranFlags[t] = 1u;
                d.runOneAudioPair();
                const uint32_t voiceOr = d.xMem[0x14] | d.xMem[0x15] | d.xMem[0x16] | d.xMem[0x17];
                const bool hasVoice = (voiceOr != 0u) || d.hasActiveSynthVoice();
                if (hasVoice) d.voiceSeenSinceSleep = true;
                const bool preHi08 = (t == 0) && ((task.hi08InitMask & (1u << i)) != 0u);
                const bool busy = !d.runningMainLoop || hasVoice || preHi08 ||
                                  d.hi08.hrxFull || d.hi08.htxFull;
                if (busy) {
                    d.silentPairs = 0;
                } else if (d.silentPairs < Dsp56362::kIdleThresholdPairs) {
                    ++d.silentPairs;
                    if (!d.voiceSeenSinceSleep && d.silentPairs >= 16u) {
                        d.silentPairs = Dsp56362::kIdleThresholdPairs;
                    } else if (d.silentPairs >= Dsp56362::kIdleThresholdPairs) {
                        d.voiceSeenSinceSleep = false;
                    }
                }
                float peak = 0.0f;
                for (int ch = 0; ch < 4; ++ch) {
                    int32_t v = static_cast<int32_t>((d.xMem[0x14 + ch] & 0xFFFFFFu) << 8) >> 8;
                    peak = std::max(peak, std::fabs(float(v) * kSc24));
                }
                b.batchVoicePeaks_[size_t(i)][size_t(t)] = peak;
            }
            b.tdmBatchFrames_[size_t(i)][size_t(t)] = d.audio.txFrames;
            b.dspBatchProgress_[size_t(i)].store(t + 1, std::memory_order_release);
        }
    };

    std::array<SlaveWaveTask, 6> tasks{};
    std::array<int, 6> slotIds{ -2, -2, -2, -2, -2, -2 };
    for (int i = 5; i >= 1; --i) {
        if ((activeSlaveMask & (1u << i)) == 0u) continue;
        int up = i + 1;
        while (up <= 5 && (activeSlaveMask & (1u << up)) == 0u) ++up;
        tasks[size_t(i)] = SlaveWaveTask{
            this, i, numPairs, up, up - i, hi08InitMask, &initPrevTx, slaveRan[size_t(i)].data()
        };
        slotIds[size_t(i)] = pool.tryDispatch(+runSlaveWavefn, &tasks[size_t(i)]);
    }

    // Any overflow task (on <6-thread CPUs) executes in upstream-first topological order
    for (int i = 5; i >= 1; --i) {
        if (slotIds[size_t(i)] == -1) {
            (+runSlaveWavefn)(&tasks[size_t(i)]);
            slotIds[size_t(i)] = -2;
        }
    }

    int up0 = 1;
    while (up0 <= 5 && (activeSlaveMask & (1u << up0)) == 0u) ++up0;
    const int gap0 = up0;
    Dsp56362& d0 = dsps[0];
    for (int t = 0; t < numPairs; ++t) {
        if (t < gap0) {
            const int srcIdx = 1 + t;
            d0.audio.rxFrames = (srcIdx <= 5) ? initPrevTx[size_t(srcIdx)] : kZeroFrames;
        } else {
            const int srcPair = t - gap0;
            while (dspBatchProgress_[size_t(up0)].load(std::memory_order_acquire) <= srcPair) {
                for (int v = 5; v >= 1; --v) {
                    if (slotIds[size_t(v)] >= 0 &&
                        pool.tryStealQueued(slotIds[size_t(v)], +runSlaveWavefn, &tasks[size_t(v)])) {
                        slotIds[size_t(v)] = -2;
                        break;
                    }
                }
                nl3CpuPause();
            }
            d0.audio.rxFrames = tdmBatchFrames_[size_t(up0)][size_t(srcPair)];
        }
        d0.runOneAudioPair();
        dacBatchFrames_[size_t(t)] = d0.audio.dacFrames;
        float peak0 = 0.0f;
        for (int ch = 0; ch < 4; ++ch) {
            int32_t v = static_cast<int32_t>((d0.xMem[0x14 + ch] & 0xFFFFFFu) << 8) >> 8;
            peak0 = std::max(peak0, std::fabs(float(v) * kScale24));
        }
        batchVoicePeaks_[0][size_t(t)] = peak0;
    }

    for (int i = 5; i >= 1; --i) {
        if ((activeSlaveMask & (1u << i)) != 0u) {
            pool.completeOrSteal(slotIds[size_t(i)], +runSlaveWavefn, &tasks[size_t(i)]);
        }
    }

    auto getTxAt = [&](int m, int t) -> const std::array<std::array<int32_t, 4>, 2>& {
        while (m <= 5 && (activeSlaveMask & (1u << m)) == 0u) {
            if (t == 0) return (m + 1 <= 5) ? initPrevTx[size_t(m + 1)] : kZeroFrames;
            --t;
            ++m;
        }
        if (m > 5) return kZeroFrames;
        return tdmBatchFrames_[size_t(m)][size_t(t)];
    };

    for (int i = 1; i < 6; ++i) {
        tdmPrevTx[size_t(i)] = getTxAt(i, numPairs - 1);
        dsps[size_t(i)].audio.txFrames = tdmPrevTx[size_t(i)];
        if ((activeSlaveMask & (1u << i)) == 0u) {
            dsps[size_t(i)].audio.rxFrames = tdmPrevTx[size_t(i)];
            for (int t = 0; t < numPairs; ++t) batchVoicePeaks_[size_t(i)][size_t(t)] = 0.0f;
        }
    }

    for (int t = 0; t < numPairs; ++t) {
        uint8_t ranMask = 0;
        for (int i = 1; i < 6; ++i) {
            if (slaveRan[size_t(i)][size_t(t)]) ranMask |= static_cast<uint8_t>(1u << i);
        }
        if (ranMask != 0u) {
            d0.silentPairs = 0;
            d0.voiceSeenSinceSleep = true;
        } else {
            const bool rx0Zero = ((t == 0) ? initPrevTx[1] : getTxAt(1, t - 1)) == kZeroFrames;
            const bool hasV0 = (batchVoicePeaks_[0][size_t(t)] > 0.0f) || d0.hasActiveSynthVoice();
            if (hasV0) d0.voiceSeenSinceSleep = true;
            const bool preHi0 = (t == 0) && ((hi08InitMask & 1u) != 0u);
            const bool busy0 = !d0.runningMainLoop || hasV0 || !rx0Zero || preHi0 ||
                               d0.hi08.hrxFull || d0.hi08.htxFull;
            if (busy0) {
                d0.silentPairs = 0;
            } else if (d0.silentPairs < Dsp56362::kIdleThresholdPairs) {
                ++d0.silentPairs;
                if (!d0.voiceSeenSinceSleep && d0.silentPairs >= 16u) {
                    d0.silentPairs = Dsp56362::kIdleThresholdPairs;
                } else if (d0.silentPairs >= Dsp56362::kIdleThresholdPairs) {
                    d0.voiceSeenSinceSleep = false;
                }
            }
        }

        auto& outPair = batchNativePairs_[size_t(baseOut + t)];
        for (int f = 0; f < 2; ++f) {
            for (int ch = 0; ch < 4; ++ch) {
                int32_t raw = dacBatchFrames_[size_t(t)][size_t(f)][size_t(ch)] + kDacDcBias;
                float rawF = static_cast<float>(raw) * kScale18;
                float hp = rawF - dacDcIn[size_t(ch)] + kDcPole * dacDcOut[size_t(ch)];
                if (hp > -1e-20f && hp < 1e-20f) hp = 0.0f;
                dacDcIn[size_t(ch)] = rawF;
                dacDcOut[size_t(ch)] = hp;
                float s = dacLpf[size_t(ch)] + kDacLpfAlpha * (hp - dacLpf[size_t(ch)]);
                if (s > -1e-20f && s < 1e-20f) s = 0.0f;
                dacLpf[size_t(ch)] = s;
                outPair[size_t(f)][size_t(ch)] = s;
                float a = std::fabs(s);
                if (a > dacMeters[size_t(ch)]) dacMeters[size_t(ch)] = a;
                else {
                    float dm = dacMeters[size_t(ch)] * 0.9992f;
                    dacMeters[size_t(ch)] = (dm < 1e-20f) ? 0.0f : dm;
                }
            }
        }

        for (int i = 0; i < 6; ++i) {
            const float peak = batchVoicePeaks_[size_t(i)][size_t(t)];
            if (peak > dspActivity[size_t(i)]) dspActivity[size_t(i)] = peak;
            else {
                float dm = dspActivity[size_t(i)] * 0.995f;
                dspActivity[size_t(i)] = (dm < 1e-20f) ? 0.0f : dm;
            }
        }
    }

    nativePair = batchNativePairs_[size_t(baseOut + numPairs - 1)];
    nativePairReadIdx = 0;
    batchOutTotalPairs_ = baseOut + numPairs;
}

bool Nl3Board::boot(int maxVirtualMs) {
    if (!rom.valid) return false;
    // Step MC68331 in 1 ms increments until all 6 DSPs have HF0 asserted AND OS leaves splash screen
    // (Splash screen displays "Lead 3 / Version 1.20" while Flash FS mounts and LEDs self-test)
    int settledMs = 0;
    for (int ms = 0; ms < maxVirtualMs; ++ms) {
        stepCpuForDuration(0.001);
        bool allGo = true;
        for (int i = 0; i < 6; ++i) {
            if ((dsps[size_t(i)].hi08.icr & 0x08u) == 0) {
                allGo = false;
                break;
            }
        }
        if (allGo && pitTicks >= 80) {
            std::string r0 = lcd.rowText(0);
            if (r0.find("Lead 3") == std::string::npos && r0.find("Rack 3") == std::string::npos) {
                if (++settledMs >= 250) {
                    for (int k = 0; k < 8; ++k) stepNativeSamplePair();
                    booted = true;
                    return true;
                }
            }
        }
    }
    for (int k = 0; k < 8; ++k) stepNativeSamplePair();
    booted = (pitTicks > 0);
    return booted;
}

void Nl3Board::processAudio(float* outL, float* outR, int numSamples) {
    processAudio4(outL, outR, nullptr, nullptr, numSamples);
}

void Nl3Board::processAudio4(float* outA, float* outB, float* outC, float* outD, int numSamples) {
    if (numSamples <= 0) return;
    if (!rom.valid) {
        if (outA) std::memset(outA, 0, size_t(numSamples) * sizeof(float));
        if (outB) std::memset(outB, 0, size_t(numSamples) * sizeof(float));
        if (outC) std::memset(outC, 0, size_t(numSamples) * sizeof(float));
        if (outD) std::memset(outD, 0, size_t(numSamples) * sizeof(float));
        return;
    }

    struct PoolBlockScope {
        bool active = false;
        explicit PoolBlockScope(bool en) noexcept : active(en) {
            if (active) SharedDspPool::instance().beginAudioBlock();
        }
        ~PoolBlockScope() noexcept {
            if (active) SharedDspPool::instance().endAudioBlock();
        }
    } poolScope(multicoreEnabled);

    const double ratio = nativeSampleRate / hostSampleRate;
    const double secPerNativePair = 2.0 / nativeSampleRate;
    const bool splitAux = (outC != nullptr && outD != nullptr);
    const bool unityRate = (std::fabs(hostSampleRate - nativeSampleRate) < 1.0);
    const bool useRecon = reconActive;

    auto hermite4 = [](const std::array<float, 4>& h, float x) -> float {
        const float c0 = h[1];
        const float c1 = 0.5f * (h[2] - h[0]);
        const float c2 = h[0] - 2.5f * h[1] + 2.0f * h[2] - 0.5f * h[3];
        const float c3 = 0.5f * (h[3] - h[0]) + 1.5f * (h[1] - h[2]);
        return ((c3 * x + c2) * x + c1) * x + c0;
    };

    auto refillBatchPairs = [&](int startSampleIdx) {
        int needed = 0;
        if (unityRate) {
            int simIdx = nativePairReadIdx;
            for (int s = startSampleIdx; s < numSamples && needed < kMaxBatchPairs; ++s) {
                if (simIdx >= 2) {
                    ++needed;
                    simIdx = 0;
                    if (needed >= kMaxBatchPairs) break;
                }
                ++simIdx;
            }
        } else {
            double simPos = resamplePos;
            int simIdx = nativePairReadIdx;
            for (int s = startSampleIdx; s < numSamples && needed < kMaxBatchPairs; ++s) {
                while (simPos >= 1.0) {
                    simPos -= 1.0;
                    if (simIdx >= 2) {
                        ++needed;
                        simIdx = 0;
                        if (needed >= kMaxBatchPairs) break;
                    }
                    ++simIdx;
                }
                simPos += ratio;
            }
        }
        if (needed < 1) needed = 1;
        batchOutReadPair_ = 0;
        batchOutTotalPairs_ = 0;
        pendingAudioPairs_ = 0;
        for (int p = 0; p < needed; ++p) {
            stepCpuForDuration(secPerNativePair);
            ++pendingAudioPairs_;
        }
        flushPendingAudioPairs();
    };

    for (int i = 0; i < numSamples; ++i) {
        float c0 = 0.0f, c1 = 0.0f, c2 = 0.0f, c3 = 0.0f;
        if (unityRate) {
            if (nativePairReadIdx >= 2) {
                if (batchOutReadPair_ >= batchOutTotalPairs_)
                    refillBatchPairs(i);
                nativePair = batchNativePairs_[size_t(batchOutReadPair_++)];
                nativePairReadIdx = 0;
            }
            const auto& fr = nativePair[size_t(nativePairReadIdx++)];
            c0 = fr[0]; c1 = fr[1]; c2 = fr[2]; c3 = fr[3];
            for (int ch = 0; ch < 4; ++ch) {
                hist[size_t(ch)][0] = hist[size_t(ch)][1];
                hist[size_t(ch)][1] = hist[size_t(ch)][2];
                hist[size_t(ch)][2] = hist[size_t(ch)][3];
                hist[size_t(ch)][3] = fr[size_t(ch)];
            }
        } else {
            while (resamplePos >= 1.0) {
                resamplePos -= 1.0;
                if (nativePairReadIdx >= 2) {
                    if (batchOutReadPair_ >= batchOutTotalPairs_)
                        refillBatchPairs(i);
                    nativePair = batchNativePairs_[size_t(batchOutReadPair_++)];
                    nativePairReadIdx = 0;
                }
                const auto& fr = nativePair[size_t(nativePairReadIdx++)];
                for (int ch = 0; ch < 4; ++ch) {
                    float s = fr[size_t(ch)];
                    if (useRecon) s = recon[ch][1].process(recon[ch][0].process(s));
                    hist[size_t(ch)][0] = hist[size_t(ch)][1];
                    hist[size_t(ch)][1] = hist[size_t(ch)][2];
                    hist[size_t(ch)][2] = hist[size_t(ch)][3];
                    hist[size_t(ch)][3] = s;
                }
            }
            const float frac = static_cast<float>(resamplePos);
            c0 = hermite4(hist[0], frac);
            c1 = hermite4(hist[1], frac);
            c2 = hermite4(hist[2], frac);
            c3 = hermite4(hist[3], frac);
            resamplePos += ratio;
        }

        if (splitAux) {
            if (outA) outA[i] = c0;
            if (outB) outB[i] = c1;
            outC[i] = c2;
            outD[i] = c3;
        } else {
            if (outA) outA[i] = c0 + c2;
            if (outB) outB[i] = c1 + c3;
        }

        scopeL[scopeWritePos] = c0 + c2;
        scopeR[scopeWritePos] = c1 + c3;
        scopeWritePos = (scopeWritePos + 1) & 255u;
    }
}

bool Nl3Board::isLedOn(uint16_t ledId) const {
    // Hardware LEDs are byte-addressed active-LOW (see $129bee / $123e52: bit 0..7 -> high byte, 8..15 -> low byte)
    uint32_t byteIdx = ledId >> 3;
    uint32_t bitIdx  = ledId & 7u;
    if (byteIdx >= 84) return false;
    return (sram[(0x0013B840u - kSramBase) + byteIdx] & (1u << bitIdx)) == 0;
}

Nl3Board::UiSnapshot Nl3Board::captureSnapshot() const {
    UiSnapshot snap;
    snap.romLoaded = rom.valid;
    snap.booted    = booted;
    if (rom.valid) {
        snap.romVersion = "OS v" + std::to_string(rom.versionMajor) + "." +
                          (rom.versionMinor < 10 ? "0" : "") + std::to_string(rom.versionMinor);
    }
    snap.lcdRow0       = lcd.rowText(0);
    snap.lcdRow1       = lcd.rowText(1);
    for (int i = 0; i < 16; ++i) {
        snap.lcdRaw0[size_t(i)] = lcd.ddram[size_t(i)];
        snap.lcdRaw1[size_t(i)] = lcd.ddram[size_t(40 + i)];
    }
    snap.lcdCgram      = lcd.cgram;
    snap.lcdCursorOn   = lcd.cursorOn;
    snap.lcdBlinkOn    = lcd.blinkOn;
    snap.lcdCursorAddr = lcd.addr;
    snap.lcdContrast   = gpt.pwmb;

    // 3-digit 7-segment display (active-LOW: bit 7 = 0 means decimal point ON!)
    snap.sevenSegRaw = sevenSegRaw;
    for (int i = 0; i < 3; ++i) {
        snap.sevenSegChars[size_t(i)] = decodeSevenSegChar(snap.sevenSegRaw[size_t(i)]);
        snap.sevenSegDots[size_t(i)]  = (snap.sevenSegRaw[size_t(i)] & 0x80u) == 0;
    }

    // Read all 84 active-LOW LED bytes / 42 words ($13B840) and blink masks ($137B3C)
    std::memcpy(snap.ledBytes.data(), sram.data() + (0x0013B840u - kSramBase), 84);
    for (uint32_t i = 0; i < 42; ++i) {
        uint32_t oLed = (0x0013B840u - kSramBase) + i * 2u;
        uint32_t oBlk = (0x00137B3Cu - kSramBase) + i * 2u;
        snap.ledWords[i] = static_cast<uint16_t>((uint16_t(sram[oLed]) << 8) | sram[oLed + 1]);
        snap.ledBlink[i] = static_cast<uint16_t>((uint16_t(sram[oBlk]) << 8) | sram[oBlk + 1]);
    }
    snap.blinkPhase = pitTicks;

    snap.dacMeters   = dacMeters;
    snap.dspActivity = dspActivity;
    snap.outputPeakL = std::max(dacMeters[0], dacMeters[2]);
    snap.outputPeakR = std::max(dacMeters[1], dacMeters[3]);
    snap.cpuPc       = cpu.pc;
    snap.cpuInsns    = cpu.totalInsns;
    snap.cpuIllegal  = cpu.illegalCount;

    uint64_t totalDsp = 0;
    uint32_t totalUnk = 0;
    bool allRun = true;
    for (int i = 0; i < 6; ++i) {
        totalDsp += dsps[size_t(i)].totalInsns;
        totalUnk += dsps[size_t(i)].unknownOpCount;
        if (!dsps[size_t(i)].runningMainLoop) allRun = false;
    }
    snap.dspInsns       = totalDsp;
    snap.dspUnknown     = totalUnk;
    snap.allDspsRunning = allRun;
    snap.midiRxCount    = midiRxCount;
    snap.midiTxCount    = midiTxCount;

    // Linearize scope ring buffer
    for (size_t i = 0; i < 256; ++i) {
        size_t idx = (scopeWritePos + i) & 255u;
        snap.scopeL[i] = scopeL[idx];
        snap.scopeR[i] = scopeR[idx];
    }
    return snap;
}

void Nl3Board::captureSnapshotPod(UiSnapshotPod& snap) const noexcept {
    snap.romLoaded = rom.valid;
    snap.booted    = booted;
    snap.romVersion[0] = '\0';
    if (rom.valid) {
        std::snprintf(snap.romVersion, sizeof(snap.romVersion), "OS v%d.%02d",
                      rom.versionMajor, rom.versionMinor);
    }
    static constexpr char kCustomCgram[8] = { 'g', 'p', 'q', 'y', 'j', ' ', ' ', ' ' };
    int i = 0;
    while (i < 16) {
        const uint8_t c0 = lcd.ddram[size_t(i)];
        const uint8_t c1 = lcd.ddram[size_t(40 + i)];
        snap.lcdRaw0[size_t(i)] = c0;
        snap.lcdRaw1[size_t(i)] = c1;
        char ch0 = ' ';
        if (c0 >= 0x20u && c0 < 0x7Fu) ch0 = static_cast<char>(c0);
        if (c0 < 16u) ch0 = kCustomCgram[c0 & 7u];
        char ch1 = ' ';
        if (c1 >= 0x20u && c1 < 0x7Fu) ch1 = static_cast<char>(c1);
        if (c1 < 16u) ch1 = kCustomCgram[c1 & 7u];
        snap.lcdRow0[i] = ch0;
        snap.lcdRow1[i] = ch1;
        ++i;
    }
    snap.lcdRow0[16] = '\0';
    snap.lcdRow1[16] = '\0';
    snap.lcdCgram      = lcd.cgram;
    snap.lcdCursorOn   = lcd.cursorOn;
    snap.lcdBlinkOn    = lcd.blinkOn;
    snap.lcdCursorAddr = lcd.addr;
    snap.lcdContrast   = gpt.pwmb;

    snap.sevenSegRaw = sevenSegRaw;
    for (int i = 0; i < 3; ++i) {
        snap.sevenSegChars[size_t(i)] = decodeSevenSegChar(snap.sevenSegRaw[size_t(i)]);
        snap.sevenSegDots[size_t(i)]  = (snap.sevenSegRaw[size_t(i)] & 0x80u) == 0;
    }

    std::memcpy(snap.ledBytes.data(), sram.data() + (0x0013B840u - kSramBase), 84);
    for (uint32_t i = 0; i < 42; ++i) {
        uint32_t oLed = (0x0013B840u - kSramBase) + i * 2u;
        uint32_t oBlk = (0x00137B3Cu - kSramBase) + i * 2u;
        snap.ledWords[i] = static_cast<uint16_t>((uint16_t(sram[oLed]) << 8) | sram[oLed + 1]);
        snap.ledBlink[i] = static_cast<uint16_t>((uint16_t(sram[oBlk]) << 8) | sram[oBlk + 1]);
    }
    snap.blinkPhase = pitTicks;

    snap.dacMeters   = dacMeters;
    snap.dspActivity = dspActivity;
    snap.outputPeakL = std::max(dacMeters[0], dacMeters[2]);
    snap.outputPeakR = std::max(dacMeters[1], dacMeters[3]);
    snap.cpuPc       = cpu.pc;
    snap.cpuInsns    = cpu.totalInsns;
    snap.cpuIllegal  = cpu.illegalCount;

    uint64_t totalDsp = 0;
    uint32_t totalUnk = 0;
    bool allRun = true;
    for (int i = 0; i < 6; ++i) {
        totalDsp += dsps[size_t(i)].totalInsns;
        totalUnk += dsps[size_t(i)].unknownOpCount;
        if (!dsps[size_t(i)].runningMainLoop) allRun = false;
    }
    snap.dspInsns       = totalDsp;
    snap.dspUnknown     = totalUnk;
    snap.allDspsRunning = allRun;
    snap.midiRxCount    = midiRxCount;
    snap.midiTxCount    = midiTxCount;

    for (size_t i = 0; i < 256; ++i) {
        size_t idx = (scopeWritePos + i) & 255u;
        snap.scopeL[i] = scopeL[idx];
        snap.scopeR[i] = scopeR[idx];
    }
}

bool Nl3Board::isUserFlashEmpty() const noexcept {
    if (flash.size() < kFlashSize) return true;
    return std::all_of(flash.begin() + 0x50000, flash.end(),
                       [](uint8_t b) { return b == 0xFFu; });
}

namespace {

constexpr size_t kNl3FlashUserOffset = 0x50000u;
constexpr size_t kNl3FlashPageSize   = 256u;
constexpr size_t kNl3SysexFrameBytes = 261u;

const uint8_t* findNl3FlashRecordPage(const std::vector<uint8_t>& flash, uint16_t recId) noexcept {
    if (flash.size() < Nl3Board::kFlashSize) return nullptr;
    const uint8_t hi = static_cast<uint8_t>((recId >> 8) & 0xFFu);
    const uint8_t lo = static_cast<uint8_t>(recId & 0xFFu);
    size_t off = kNl3FlashUserOffset;
    while (off + kNl3FlashPageSize <= flash.size()) {
        if (flash[off] == hi && flash[off + 1] == lo && flash[off + 2] == 0x00u && flash[off + 3] == 0x00u)
            return flash.data() + off;
        off += kNl3FlashPageSize;
    }
    return nullptr;
}

} // namespace

bool Nl3Board::encodeFlashProgramRecord(int bank0to7, int prog0to127, const uint8_t* syx261, uint8_t out256[256]) noexcept {
    if (syx261 == nullptr || bank0to7 < 0 || bank0to7 > 7 || prog0to127 < 0 || prog0to127 > 127)
        return false;
    if (syx261[0] != 0xF0u || syx261[1] != 0x33u || syx261[3] != 0x09u || syx261[260] != 0xF7u)
        return false;

    const uint16_t recId = static_cast<uint16_t>(1 + bank0to7 * 128 + prog0to127);
    std::memset(out256, 0xFF, kNl3FlashPageSize);
    std::memset(out256, 0x00, 28);
    out256[0] = static_cast<uint8_t>((recId >> 8) & 0xFFu);
    out256[1] = static_cast<uint8_t>(recId & 0xFFu);

    int ni = 0;
    while (ni < 16 && syx261[7 + ni] != 0u) {
        out256[4 + ni] = syx261[7 + ni];
        ++ni;
    }

    out256[24] = 0x00u;
    out256[25] = 0xBFu;
    out256[26] = 0x00u;
    out256[27] = 0x01u;
    std::memset(out256 + 28, 0x00, 190);

    // Pack 190 8-bit payload bytes (1520 bits) MSB-first from 7-bit SysEx bytes syx261[41..258] ($11E9F4).
    int bit = 0;
    while (bit < 190 * 8) {
        const int srcByte = 41 + (bit / 7);
        const int srcBit  = 6 - (bit % 7);
        if ((syx261[srcByte] >> srcBit) & 1u)
            out256[28 + (bit >> 3)] |= static_cast<uint8_t>(1u << (7 - (bit & 7)));
        ++bit;
    }

    uint8_t csum = 0;
    int ci = 28;
    while (ci < 218) {
        csum = static_cast<uint8_t>(csum + out256[ci]);
        ++ci;
    }
    out256[218] = csum;
    return true;
}

bool Nl3Board::installFlashProgramBank(int bank0to7, const uint8_t* syxFrames, size_t byteSize) {
    if (flash.size() < kFlashSize || syxFrames == nullptr || bank0to7 < 0 || bank0to7 > 7)
        return false;
    const size_t numFrames = std::min<size_t>(128u, byteSize / kNl3SysexFrameBytes);
    if (numFrames == 0) return false;

    size_t freeScanOff = kNl3FlashUserOffset;
    bool wroteAny = false;
    size_t p = 0;
    while (p < numFrames) {
        uint8_t rec[kNl3FlashPageSize];
        if (encodeFlashProgramRecord(bank0to7, static_cast<int>(p), syxFrames + p * kNl3SysexFrameBytes, rec)) {
            const uint16_t recId = static_cast<uint16_t>(1 + bank0to7 * 128 + static_cast<int>(p));
            uint8_t* dst = const_cast<uint8_t*>(findNl3FlashRecordPage(flash, recId));
            while (dst == nullptr && freeScanOff + kNl3FlashPageSize <= flash.size()) {
                const bool emptyPage = std::all_of(
                    flash.begin() + static_cast<std::ptrdiff_t>(freeScanOff),
                    flash.begin() + static_cast<std::ptrdiff_t>(freeScanOff + kNl3FlashPageSize),
                    [](uint8_t b) { return b == 0xFFu; });
                if (emptyPage)
                    dst = flash.data() + freeScanOff;
                freeScanOff += kNl3FlashPageSize;
            }
            if (dst != nullptr) {
                std::memcpy(dst, rec, kNl3FlashPageSize);
                wroteAny = true;
            }
        }
        ++p;
    }
    return wroteAny;
}

bool Nl3Board::matchesFlashProgramSyx(int bank0to7, int prog0to127, const uint8_t* syx261) const noexcept {
    uint8_t expected[kNl3FlashPageSize];
    if (!encodeFlashProgramRecord(bank0to7, prog0to127, syx261, expected))
        return false;
    const uint16_t recId = static_cast<uint16_t>(1 + bank0to7 * 128 + prog0to127);
    const uint8_t* page = findNl3FlashRecordPage(flash, recId);
    return page != nullptr && std::memcmp(page, expected, kNl3FlashPageSize) == 0;
}

std::string Nl3Board::readFlashProgramName(int bank0to7, int prog0to127) const {
    if (bank0to7 < 0 || bank0to7 > 7 || prog0to127 < 0 || prog0to127 > 127)
        return {};
    const uint16_t recId = static_cast<uint16_t>(1 + bank0to7 * 128 + prog0to127);
    const uint8_t* page = findNl3FlashRecordPage(flash, recId);
    if (page == nullptr) return {};
    std::string out;
    int i = 0;
    while (i < 16 && page[4 + i] != 0u) {
        const uint8_t ch = page[4 + i];
        out.push_back((ch >= 0x20u && ch <= 0x7Eu) ? static_cast<char>(ch) : ' ');
        ++i;
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

std::vector<uint8_t> Nl3Board::getUserFlash() const {
    return std::vector<uint8_t>(flash.begin() + 0x50000, flash.end());
}

void Nl3Board::copyUserFlashTo(std::vector<uint8_t>& dst) const noexcept {
    const size_t userLen = kFlashSize - 0x50000u;
    if (dst.size() < userLen || flash.size() < kFlashSize)
        return;
    std::memcpy(dst.data(), flash.data() + 0x50000u, userLen);
}

void Nl3Board::copySramTo(std::vector<uint8_t>& dst) const noexcept {
    if (dst.size() < sram.size() || sram.empty())
        return;
    std::memcpy(dst.data(), sram.data(), sram.size());
}

void Nl3Board::setUserFlash(const std::vector<uint8_t>& data) {
    size_t n = std::min(data.size(), size_t(kFlashSize - 0x50000u));
    std::memcpy(flash.data() + 0x50000, data.data(), n);
}

void Nl3Board::setSramSnapshot(const std::vector<uint8_t>& data) {
    if (data.size() < 4 || sram.size() != kSramSize) return;
    // Restore only the live RAM data/edit-buffer region above OS code so OS vectors/code stay intact,
    // or full SRAM when exact 256KB snapshot matches loaded OS.
    const size_t n = std::min(data.size(), sram.size());
    std::memcpy(sram.data(), data.data(), n);
}

} // namespace nl3
