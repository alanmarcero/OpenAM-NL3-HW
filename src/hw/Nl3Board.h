#pragma once

#include "hw/Cpu68331.h"
#include "hw/Dsp56362.h"
#include "hw/Nl3RomLoader.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <vector>

namespace nl3 {

// Verified Lead 3 OS v1.20 hardware front-panel IDs (extracted directly from ROM tables)
namespace hw {

// 26 Infinite Rotary Encoders -> hardware encoder IDs ($128326) & 15-LED ring bases ($11980e / $100a0a)
enum EncId : int {
    ENC_FLT_ENV_AMT = 0,   // Ring 0x250
    ENC_AMP_SUS     = 1,   // Ring 0x130
    ENC_AMP_ATK     = 2,   // Ring 0x010
    ENC_OSC1_SHAPE  = 3,   // Ring 0x150
    ENC_LFO2_RATE   = 4,   // Ring 0x030
    ENC_GAIN        = 8,   // Ring 0x220
    ENC_FLT_RES     = 9,   // Ring 0x100
    ENC_OSC_MIX     = 10,  // Ring 0x240
    ENC_MOD_ENV_AMT = 11,  // Ring 0x120
    ENC_LFO1_RATE   = 12,  // Ring 0x000
    ENC_FLT_REL     = 16,  // Ring 0x1F0
    ENC_FLT_DCY     = 17,  // Ring 0x0D0
    ENC_OSC2_SHAPE  = 18,  // Ring 0x210
    ENC_LFO2_AMT    = 19,  // Ring 0x0F0
    ENC_AMP_REL     = 20,  // Ring 0x1C0
    ENC_AMP_DCY     = 21,  // Ring 0x0A0
    ENC_OSC_FINE    = 22,  // Ring 0x1E0
    ENC_LFO1_AMT    = 23,  // Ring 0x0C0
    ENC_FLT2_FREQ   = 24,  // Ring 0x190
    ENC_FLT1_FREQ   = 25,  // Ring 0x070
    ENC_OSC_COARSE  = 26,  // Ring 0x1B0
    ENC_MOD_ENV_DCY = 27,  // Ring 0x090
    ENC_FLT_SUS     = 28,  // Ring 0x160
    ENC_FLT_ATK     = 29,  // Ring 0x040
    ENC_OSC_MOD     = 30,  // Ring 0x180
    ENC_MOD_ENV_ATK = 31,  // Ring 0x060
};

// Verified Front-Panel Hardware Button IDs (empirically verified via OS v1.20 MIDI CC & LCD probe)
enum BtnId : int {
    BTN_MORPH_VEL    = 0,
    BTN_LFO2_DEST    = 1,
    BTN_MOD_ENV_DEST = 2,
    BTN_FLT_SLOPE    = 3,   // 6dB / 12dB / 24dB slope selector (CC 58)
    BTN_FLT_MODE     = 3,   // Legacy alias
    BTN_MONITOR      = 8,   // Monitor / Copy / Mute (Shift = Paste)
    BTN_MORPH_CLEAR  = 8,   // Legacy alias
    BTN_SHIFT        = 9,
    BTN_OSC_MOD_TYPE = 10,  // Osc Mod 6-mode selector (CC 105)
    BTN_FLT_VEL      = 11,  // Filter Envelope Velocity on/off (CC 45)
    BTN_MORPH_AT     = 16,
    BTN_LFO1_DEST    = 17,
    BTN_OSC2_PARTIAL = 18,  // Osc 2 Partial No. (CC 104, Shift = KBT Off Hz)
    BTN_OSC_SYNC     = 18,  // Legacy alias
    BTN_FLT_KB_TRK   = 19,  // Filter KBT on/off (CC 46, Shift = Osc2 Bypass)
    BTN_FLT_DIST     = 19,  // Legacy alias
    BTN_MORPH_KB     = 24,
    BTN_LFO2_WAVE    = 25,  // Shift = Env / KBS
    BTN_OSC2_WAVE    = 26,  // Shift = Osc 2 Sync
    BTN_FLT_TYPE     = 27,  // Single Filter 6-type selector (CC 44)
    BTN_OCT_UP       = 34,
    BTN_SYNTH_MENU   = 35,  // Synth Menu (Master Tune; Shift = Init FM Sound)
    BTN_SOUND_MENU   = 36,  // Sound Menu (ARP Range; Shift = Init Sound)
    BTN_PERF_MODE    = 37,  // Performance Mode (Shift = New Perf)
    BTN_KB_HOLD      = 38,  // Keyboard Hold
    BTN_NAV_UP       = 39,  // Navigator Up
    BTN_MORPH_WHEEL  = 40,
    BTN_LFO1_WAVE    = 41,  // Shift = Env / KBS
    BTN_OSC1_WAVE    = 42,  // Shift = Osc 1 Sync
    BTN_FLT_MULTI    = 43,  // Multi Filter 6-mode selector (Shift = Filt.Env)
    BTN_CLOCK_MENU   = 49,  // Master Clock (BPM / Int / Ext)
    BTN_SYS_MENU     = 49,  // Legacy alias
    BTN_KB_SPLIT     = 50,  // Keyboard Split (Shift = Set Split)
    BTN_BANK         = 50,  // Legacy alias
    BTN_MIDI_MENU    = 51,  // MIDI Menu (Shift = Dump Slot)
    BTN_CHORD_MEM    = 52,  // Chord Memory (CC 112, Shift = Stack)
    BTN_GLIDE        = 53,  // Glide Off / On / Auto (CC 65)
    BTN_LEGATO       = 54,  // Voice Legato (CC 111)
    BTN_NAV_RIGHT    = 55,  // Navigator Right
    BTN_OCT_DOWN     = 58,  // Octave Down (Shift = Note Trig)
    BTN_STORE        = 59,  // Store Program / Performance
    BTN_VIBRATO      = 60,  // Vibrato Off / Wheel / A.Touch (CC 56, Shift = Edit)
    BTN_MONO         = 61,  // Voice Mono (CC 15, Shift = Lo / Hi priority)
    BTN_UNISON       = 62,  // Stereo Unison (CC 16)
    BTN_ACTIVE_DEV   = 63,  // Active Device (P.Stick / S.Pedal; Shift = Wheel)
    BTN_NAV_DOWN     = 73,  // Navigator Down (Shift = Category sort)
    BTN_SLOT_A       = 74,
    BTN_ARP_RUN      = 75,  // Arpeggio Run (CC 47, Shift = Arp Edit)
    BTN_SLOT_B       = 76,
    BTN_SLOT_C       = 77,
    BTN_SLOT_D       = 78,
    BTN_NAV_LEFT     = 79,  // Navigator Left
};

// Verified Front-Panel Status & Selector LED IDs (OS v1.20 SRAM $13B840)
enum LedId : uint16_t {
    // 2x3 Triangular Green Selector Group Bases (pass to UiSnapshot::ledGroup6Index)
    GRP_LFO1_WAVE    = 0x020,
    GRP_LFO2_WAVE    = 0x050,
    GRP_LFO1_DEST    = 0x080,
    GRP_LFO2_DEST    = 0x0B0,
    GRP_MOD_ENV_DEST = 0x0E0,
    GRP_OSC1_WAVE    = 0x110,
    GRP_OSC2_WAVE    = 0x140,
    GRP_FLT_TYPE     = 0x170,
    GRP_FLT_MULTI    = 0x1A0,
    GRP_OSC_MOD      = 0x1D0,

    // Morph Assign Green LEDs
    LED_MORPH_VEL    = 0x026,
    LED_MORPH_KB     = 0x056,
    LED_MORPH_AT     = 0x086,
    LED_MORPH_WHEEL  = 0x0B6,

    // LFO 1 / LFO 2 / Mod Env Dest 1/2 & Shift LEDs
    LED_LFO1_CLK     = 0x0E6,
    LED_LFO1_ENV     = 0x265,
    LED_LFO1_KBS     = 0x146,
    LED_LFO1_MONO    = 0x1D6,
    LED_LFO1_INV     = 0x266,
    LED_LFO1_D1      = 0x202,
    LED_LFO1_D2      = 0x232,

    LED_LFO2_CLK     = 0x116,
    LED_LFO2_ENV     = 0x203,
    LED_LFO2_KBS     = 0x176,
    LED_LFO2_MONO    = 0x206,
    LED_LFO2_INV     = 0x027,
    LED_LFO2_D1      = 0x201,
    LED_LFO2_D2      = 0x231,

    LED_MOD_EXP      = 0x207,
    LED_MOD_REL      = 0x1A6,
    LED_MOD_REP      = 0x236,
    LED_MOD_INV      = 0x057,
    LED_MOD_D1       = 0x200,
    LED_MOD_D2       = 0x230,

    // Oscillator & Amp / Filter Shift + Status LEDs
    LED_OSC1_SYNC    = 0x087,
    LED_OSC2_PARTIAL = 0x0B7,
    LED_OSC2_KBT_OFF = 0x177,
    LED_OSC2_SYNC    = 0x1D7,
    LED_OSC_NOISE3   = 0x1A7,
    LED_AMP_EXP      = 0x233,
    LED_FLT_EXP      = 0x264,
    LED_FLT_INV      = 0x0E7,
    LED_FLT_VEL      = 0x235,
    LED_FLT_KB_TRK   = 0x267,
    LED_FLT_OSC2_BYP = 0x263,
    LED_FLT_SLOPE_6  = 0x204,
    LED_FLT_SLOPE_12 = 0x205,
    LED_FLT_SLOPE_24 = 0x234,
    LED_FLT2_ENV     = 0x117,

    // Upper Performance Band & Program / Display Status LEDs
    LED_MIDI_IN      = 0x285,
    LED_ACT_PSTICK   = 0x29C,
    LED_ACT_SPEDAL   = 0x28C,
    LED_ACT_WHEEL    = 0x27C,
    LED_OCT_M2       = 0x280,
    LED_OCT_M1       = 0x288,
    LED_OCT_0        = 0x290,
    LED_OCT_P1       = 0x298,
    LED_OCT_P2       = 0x271,
    LED_VIB_WHEEL    = 0x279,
    LED_VIB_AT       = 0x281,
    LED_ARP_CLOCK    = 0x278,
    LED_ARP_RUN      = 0x27B,
    LED_CHORD_MEM    = 0x282,
    LED_KB_HOLD      = 0x289,
    LED_GLIDE_ON     = 0x292,
    LED_GLIDE_AUTO   = 0x28A,
    LED_MONO         = 0x293,
    LED_MONO_LO      = 0x29D,
    LED_MONO_HI      = 0x283,
    LED_LEGATO       = 0x27D,
    LED_UNISON       = 0x29B,
    LED_STORE        = 0x270,
    LED_PERF_MODE    = 0x275,
    LED_KB_SPLIT     = 0x28D,
    LED_SLOT_A       = 0x299,
    LED_SLOT_B       = 0x27A,
    LED_SLOT_C       = 0x273,
    LED_SLOT_D       = 0x28B,
    LED_CLOCK_MENU   = 0x295,
    LED_MIDI_MENU    = 0x291,
    LED_SYNTH_MENU   = 0x272,
    LED_SOUND_MENU   = 0x29A,
};

} // namespace hw

// Complete Lead 3 hardware motherboard:
//   - Motorola MC68331 (25.166 MHz CPU32) + SIM/PIT + QSM(SCI MIDI, QSPI ADC) + GPT
//   - 256 KB SRAM ($100000-$13FFFF) + 1 MB Flash ($300000-$3FFFFF, Intel 28F008 / AMD 29F080)
//   - 6 x Motorola DSP56362 connected via HI08 ($0FF9F0..$0FF8F8) + ESAI/DMA TDM chain
//   - HD44780 2x16 backlit LCD ($0FF00A/$0FF00B)
//   - 3-digit 7-segment display ($0FF006/$0FF007)
//   - 672-LED panel matrix ($0FF000-$0FF005 -> 26 LED rings + status LEDs)
//   - 26 quadrature rotary encoders ($0FF005 -> $0FF0FD/$0FF0FE)
//   - Front panel button matrix ($0FF008/$0FF009 -> $0FF0F7 + GPIO)
//   - 49-key velocity-sensitive Fatar keybed ($0FE800 -> $FFF907)
class Nl3Board : public Bus68k {
public:
    static constexpr uint32_t kSramBase  = 0x00100000u;
    static constexpr uint32_t kSramSize  = 0x00040000u; // 256 KB
    static constexpr uint32_t kFlashBase = 0x00300000u;
    static constexpr uint32_t kFlashSize = 0x00100000u; // 1 MB (704 KB user FS at $350000)

    // HD44780 2x16 LCD state
    struct LcdState {
        std::array<uint8_t, 80> ddram{};
        std::array<uint8_t, 64> cgram{};
        uint8_t addr = 0;
        bool    inCgram = false;
        bool    displayOn = false;
        bool    cursorOn  = false;
        bool    blinkOn   = false;
        uint8_t dataLatch = 0;
        uint8_t ctrlLatch = 0;

        void reset();
        void writeCtrl(uint8_t val);
        void writeData(uint8_t val) { dataLatch = val; }
        std::string rowText(int row) const;
    };

    // Zero-allocation POD snapshot for real-time audio -> UI publishing
    struct UiSnapshotPod {
        bool romLoaded = false;
        bool booted = false;
        char romVersion[24]{};
        char lcdRow0[17]{};
        char lcdRow1[17]{};
        std::array<uint8_t, 16> lcdRaw0{};
        std::array<uint8_t, 16> lcdRaw1{};
        std::array<uint8_t, 64> lcdCgram{};
        bool lcdCursorOn = false;
        bool lcdBlinkOn  = false;
        uint8_t lcdCursorAddr = 0;
        uint8_t lcdContrast = 128;
        std::array<uint8_t, 3> sevenSegRaw{ 0xFF, 0xFF, 0xFF };
        std::array<char, 3>    sevenSegChars{ ' ', ' ', ' ' };
        std::array<bool, 3>    sevenSegDots{ false, false, false };
        std::array<uint8_t, 84>  ledBytes{};
        std::array<uint16_t, 42> ledWords{};
        std::array<uint16_t, 42> ledBlink{};
        uint32_t blinkPhase = 0;
        std::array<float, 4>  dacMeters{};
        std::array<float, 6>  dspActivity{};
        float                 outputPeakL = 0.0f;
        float                 outputPeakR = 0.0f;
        uint32_t              cpuPc = 0;
        uint64_t              cpuInsns = 0;
        uint64_t              dspInsns = 0;
        uint32_t              cpuIllegal = 0;
        uint32_t              dspUnknown = 0;
        bool                  allDspsRunning = false;
        uint32_t              midiRxCount = 0;
        uint32_t              midiTxCount = 0;
        std::array<float, 256> scopeL{};
        std::array<float, 256> scopeR{};
    };

    // Snapshot for UI rendering (thread-safe copyable)
    struct UiSnapshot {
        bool romLoaded = false;
        bool booted = false;
        std::string romVersion;
        std::string lcdRow0;
        std::string lcdRow1;
        std::array<uint8_t, 16> lcdRaw0{};
        std::array<uint8_t, 16> lcdRaw1{};
        std::array<uint8_t, 64> lcdCgram{};
        bool lcdCursorOn = false;
        bool lcdBlinkOn  = false;
        uint8_t lcdCursorAddr = 0;
        uint8_t lcdContrast = 128;

        // 3-digit 7-segment display (raw active-LOW segment bytes + decoded chars)
        std::array<uint8_t, 3> sevenSegRaw{ 0xFF, 0xFF, 0xFF };
        std::array<char, 3>    sevenSegChars{ ' ', ' ', ' ' };
        std::array<bool, 3>    sevenSegDots{ false, false, false };

        // Hardware LED matrix (84 active-LOW bytes = 672 LEDs at $13B840, plus blink mask $137B3C)
        std::array<uint8_t, 84>  ledBytes{};
        std::array<uint16_t, 42> ledWords{};
        std::array<uint16_t, 42> ledBlink{};
        uint32_t blinkPhase = 0;

        bool isLedOn(uint16_t ledId) const {
            uint32_t byteIdx = ledId >> 3;
            if (byteIdx >= 84) return false;
            return (ledBytes[byteIdx] & (1u << (ledId & 7u))) == 0;
        }
        // Returns 15-bit active-HIGH mask (bit 0 = leftmost LED .. bit 14 = rightmost LED) for an LED ring base
        uint16_t ringMask(uint16_t ringBase) const {
            uint32_t b = ringBase >> 3;
            if (b + 1 >= 84) return 0;
            uint8_t lo = static_cast<uint8_t>(~ledBytes[b]);
            uint8_t hi = static_cast<uint8_t>(~ledBytes[b + 1]);
            return static_cast<uint16_t>((uint16_t(hi) << 8) | lo) & 0x7FFFu;
        }
        // Returns 6-LED selector index (-1 if none lit) for a 6-LED group base ($100c6a / $1274aa bit order)
        int ledGroup6Index(uint16_t groupBase) const {
            static constexpr uint8_t kBits[6] = { 4, 2, 0, 1, 3, 5 };
            uint32_t b = groupBase >> 3;
            if (b >= 84) return -1;
            uint8_t on = static_cast<uint8_t>(~ledBytes[b]);
            for (int i = 0; i < 6; ++i) {
                if (on & (1u << kBits[i])) return i;
            }
            return -1;
        }

        // 6-DSP & CPU hardware telemetry
        std::array<float, 4>  dacMeters{};      // Out A, B, C, D peak meters
        std::array<float, 6>  dspActivity{};    // Per-DSP voice energy
        float                 outputPeakL = 0.0f;
        float                 outputPeakR = 0.0f;
        uint32_t              cpuPc = 0;
        uint64_t              cpuInsns = 0;
        uint64_t              dspInsns = 0;
        uint32_t              cpuIllegal = 0;
        uint32_t              dspUnknown = 0;
        bool                  allDspsRunning = false;
        uint32_t              midiRxCount = 0;
        uint32_t              midiTxCount = 0;

        // Oscilloscope ring buffer snapshot (last 256 stereo samples)
        std::array<float, 256> scopeL{};
        std::array<float, 256> scopeR{};
    };

    Cpu68331 cpu;
    std::array<Dsp56362, 6> dsps;
    LcdState lcd;

    std::vector<uint8_t> sram;
    std::vector<uint8_t> flash;
    Nl3RomImage rom;

    // Hardware model ID read from $0FF00B: 1 = Lead 3 Keyboard, 3 = Rack 3
    uint8_t hardwareModelId = 1;

    // Native Lead 3 internal DAC sample rate (44.1 kHz external DAC, 2x oversampled 88.2 kHz voice DSP)
    // Verified against OS v1.20 oscillator pitch table: MIDI A4 (note 69) = 440.00 Hz!
    double nativeSampleRate = 44100.0;
    double hostSampleRate   = 48000.0;

    Nl3Board();
    ~Nl3Board();
    Nl3Board(const Nl3Board&) = delete;
    Nl3Board& operator=(const Nl3Board&) = delete;

    bool loadRom(const Nl3RomImage& img);
    void reset(bool formatEmptyFlash = true);
    void setHostSampleRate(double sr);

    // Run boot sequence until OS finishes initializing LCD + 6 DSPs (typically ~150-400 ms virtual time)
    bool boot(int maxVirtualMs = 1500);

    // Generate `numSamples` stereo (or 4-channel A/B + C/D) float audio samples at hostSampleRate
    void processAudio(float* outL, float* outR, int numSamples);
    void processAudio4(float* outA, float* outB, float* outC, float* outD, int numSamples);
    void setMulticoreEnabled(bool enable) noexcept { multicoreEnabled = enable; }
    void setTurboMidi(bool turbo) noexcept { turboMidi = turbo; }

    // Hardware MIDI IN (streams directly into MC68331 QSM SCI UART + vector $42 RX IRQ!)
    void pushMidiByte(uint8_t byte);
    void pushMidiMessage(const uint8_t* data, size_t len);
    bool drainMidiIn(int maxVirtualMs = 100, int settleMs = 30);
    bool popMidiOutByte(uint8_t& out);

    // Hardware Front Panel Controls
    // Button IDs: 0..79 mapped to exact hardware matrix ($13B834..$13B83C)
    void setButton(int buttonIndex, bool pressed);
    bool isButtonPressed(int buttonIndex) const {
        return buttonIndex >= 0 && buttonIndex < int(buttonPressed.size()) && buttonPressed[size_t(buttonIndex)];
    }
    // Encoder IDs: 0..31 mapped to exact quadrature encoder matrix ($13AB74)
    void turnEncoder(int encoderIndex, int steps);
    // Master Program / Navigator Rotary Dial ($13B898)
    void turnDial(int steps);
    // Continuous ADCs (exact QSPI ring mapping from $1222DA / $10B88A / $128316)
    void setPitchStick(float normMinus1To1);
    void setMasterLevel(float norm0To1);
    void setArpRate(float norm0To1);
    void setGlideRate(float norm0To1);
    void setUnisonAmt(float norm0To1);
    void setModWheel(float norm0To1);
    void setControlPedal(float norm0To1);
    void setAftertouch(float norm0To1);
    void setSustainPedal(bool pressed);

    // Trigger real OS Init Sound (Shift + Sound) or Init FM Sound (Shift + Synth)
    void triggerInitSound(bool fmInit = false);

    // Query LED state directly from emulated LED matrix ($13B840)
    bool isLedOn(uint16_t ledId) const;
    UiSnapshot captureSnapshot() const;
    void captureSnapshotPod(UiSnapshotPod& snap) const noexcept;

    // Persistence of user Flash ($350000..$3FFFFF, 704 KB) and live SRAM ($100000..$13FFFF, 256 KB)
    static bool encodeFlashProgramRecord(int bank0to7, int prog0to127, const uint8_t* syx261, uint8_t out256[256]) noexcept;
    bool isUserFlashEmpty() const noexcept;
    bool installFlashProgramBank(int bank0to7, const uint8_t* syxFrames, size_t byteSize);
    bool matchesFlashProgramSyx(int bank0to7, int prog0to127, const uint8_t* syx261) const noexcept;
    std::string readFlashProgramName(int bank0to7, int prog0to127) const;
    std::vector<uint8_t> getUserFlash() const;
    void copyUserFlashTo(std::vector<uint8_t>& dst) const noexcept;
    void setUserFlash(const std::vector<uint8_t>& data);
    std::vector<uint8_t> getSramSnapshot() const { return sram; }
    void copySramTo(std::vector<uint8_t>& dst) const noexcept;
    void setSramSnapshot(const std::vector<uint8_t>& data);

    // Bus68k overrides
    uint8_t  read8(uint32_t addr) override;
    uint16_t read16(uint32_t addr) override;
    uint32_t read32(uint32_t addr) override;
    void write8(uint32_t addr, uint8_t val) override;
    void write16(uint32_t addr, uint16_t val) override;
    void write32(uint32_t addr, uint32_t val) override;

    // Debug diagnostics
    uint32_t pitTicks = 0;
    uint32_t midiRxCount = 0;
    uint32_t midiTxCount = 0;
    bool     booted = false;

private:
    // MC68331 On-Chip Peripheral Registers
    struct SimRegs {
        uint16_t syncr = 0xD708u; // Bit 3 SLOCK = 1 (PLL locked)
        uint16_t picr  = 0x000Fu;
        uint16_t pitr  = 0x0000u;
        uint8_t  portE = 0xFFu;
        uint8_t  portF = 0xFFu;
    } sim;

    struct QsmRegs {
        uint16_t qmcr  = 0;
        uint16_t qilr  = 0;
        uint16_t sccr0 = 0;
        uint16_t sccr1 = 0;
        uint16_t scsr  = 0x0180u; // TDRE=1, TC=1
        uint8_t  scdrRx = 0;
        bool     rxFull = false;
        uint8_t  portQs = 0xFFu;
        uint16_t spcr0 = 0, spcr1 = 0, spcr2 = 0, spcr3 = 0;
        std::array<uint16_t, 16> qspiRx{}; // ADC channels at $FFFD00..$FFFD1F
        std::array<uint16_t, 16> qspiTx{};
        std::array<uint8_t,  16> qspiCmd{};
    } qsm;

    struct GptRegs {
        uint16_t tcnt = 0;
        uint16_t toc1 = 0;
        uint8_t  tflg1 = 0;
        uint8_t  portGp = 0xFFu;
        uint8_t  pwmb = 128;
    } gpt;

    // Flash command state machine (supports Intel 28F008 autoselect/program/erase)
    struct FlashState {
        uint8_t mode = 0; // 0=read, 1=autoselect($90), 2=status($70), 3=program($40), 4=erase_setup($20)
        uint8_t status = 0x80u; // Ready (bit 7 = 1)
    } flashState;

    // Front Panel Hardware Registers
    uint8_t  panelEncMux   = 0;      // $0FF005 write
    uint8_t  panelBtnMux8  = 0;      // $0FF008 write
    uint8_t  panelBtnMux9  = 0;      // $0FF009 write
    uint8_t  segDataLatch  = 0;      // $0FF006 write
    uint8_t  segDigitLatch = 0;      // $0FF007 write
    std::array<uint8_t, 3> sevenSegRaw{};
    uint16_t keybedColMask = 0xFFFFu; // $0FE800 write

    // Encoder quadrature state: 32 slots + Master Rotary Dial
    std::array<uint8_t, 32> encPhase{};
    std::array<int32_t, 32> encPending{};
    uint8_t  dialPhase = 0;
    int32_t  dialPending = 0;
    bool     dialCentered = false;
    uint32_t encStepDivider = 0;
    uint32_t dialStepDivider = 0;

    // Button press bitmap (9 bytes = 72 hardware switch positions, active-LOW in matrix!)
    std::array<bool, 80> buttonPressed{};

    // Zero-allocation fixed MIDI ring buffers (no heap allocations on audio thread)
    template <size_t N>
    struct ByteRing {
        static constexpr size_t kMask = N - 1;
        std::array<uint8_t, N> buf{};
        size_t head = 0;
        size_t tail = 0;
        void clear() noexcept { head = 0; tail = 0; }
        bool empty() const noexcept { return head == tail; }
        void push(uint8_t b) noexcept {
            const size_t next = (head + 1) & kMask;
            if (next == tail) return;
            buf[head] = b;
            head = next;
        }
        bool pop(uint8_t& out) noexcept {
            if (head == tail) return false;
            out = buf[tail];
            tail = (tail + 1) & kMask;
            return true;
        }
    };
    ByteRing<65536> midiInFifo;
    ByteRing<16384> midiOutFifo;
    bool multicoreEnabled = false;
    bool turboMidi = true;
    double midiBytePaceCycles = 0.0;

    // Timing accumulators
    double   cpuCycleAccum = 0.0;
    double   pitCycleAccum = 0.0;
    double   resamplePos   = 0.0;

    // Current native audio pair from DSP0 TX0..TX3 (4 channels x 2 samples)
    std::array<std::array<float, 4>, 2> nativePair{};
    std::array<float, 4> dacDcIn{};
    std::array<float, 4> dacDcOut{};
    std::array<float, 4> dacLpf{};
    int nativePairReadIdx = 2; // 2 = need new pair from 6-DSP chain
    std::array<std::array<float, 4>, 4> hist{}; // 4-point Hermite history [ch][tap]
    struct Bq2 {
        float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f, z1 = 0.0f, z2 = 0.0f;
        void reset() noexcept { z1 = z2 = 0.0f; }
        inline float process(float x) noexcept {
            float y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            if (z1 > -1e-20f && z1 < 1e-20f) z1 = 0.0f;
            if (z2 > -1e-20f && z2 < 1e-20f) z2 = 0.0f;
            return y;
        }
    };
    Bq2 recon[4][2]{};
    bool reconActive = false;
    void updateReconFilter();

    // Pipelined ESAI TDM double-buffer (matches hardware 1-pair serial shift register across DSP5->DSP0)
    std::array<std::array<std::array<int32_t, 4>, 2>, 6> tdmPrevTx{};
    bool hasPoolRef_ = false;

    static constexpr int kMaxBatchPairs = 64;
    int pendingAudioPairs_ = 0;
    int batchOutReadPair_ = 0;
    int batchOutTotalPairs_ = 0;
    std::array<std::array<std::array<float, 4>, 2>, kMaxBatchPairs> batchNativePairs_{};
    std::array<std::array<std::array<std::array<int32_t, 4>, 2>, kMaxBatchPairs>, 6> tdmBatchFrames_{};
    std::array<std::array<std::array<int32_t, 4>, 2>, kMaxBatchPairs> dacBatchFrames_{};
    std::array<std::array<float, kMaxBatchPairs>, 6> batchVoicePeaks_{};
    std::array<std::atomic<int>, 6> dspBatchProgress_{};

    // Live meters & oscilloscope
    std::array<float, 4>   dacMeters{};
    std::array<float, 6>   dspActivity{};
    std::array<float, 256> scopeL{};
    std::array<float, 256> scopeR{};
    size_t scopeWritePos = 0;

    void stepNativeSamplePair();
    void flushPendingAudioPairs();
    void runAudioPairsBatch(int numPairs);
    void stepCpuForDuration(double seconds);
    void deliverMidiRxIfReady();
    void advanceEncodersOnPit();
    uint8_t readEncoderByte(bool highByte) const;
    uint8_t readButtonByte() const;
    void formatMinimalFlashFs();
    void updateSevenSeg(uint8_t digitCtrl, uint8_t segData);
};

} // namespace nl3
