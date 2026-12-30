#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_utils/juce_audio_utils.h>

#include "hw/Nl3Board.h"
#include "hw/Nl3RomLoader.h"
#include "suite/AbSlots.h"
#include "suite/AnalogUnisonEnsemble.h"
#include "suite/ExtendedSettings.h"
#include "suite/ExtendedSettingsDialog.h"
#include "suite/LastSessionState.h"
#include "suite/LockFreeQueue.h"
#include "suite/MidiCcMapping.h"
#include "suite/MidiOutFramer.h"
#include "suite/ParameterUndo.h"
#include "suite/PatchBankManager.h"
#include "suite/PostFxRack.h"
#include "suite/SafetyLimiter.h"
#include "suite/StandaloneAudioBridge.h"

#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

class OpenNl3Processor : public juce::AudioProcessor, private juce::Timer {
public:
    struct SynthCcParamDef {
        const char* id;
        const char* name;
        int cc;
        int defVal;
        int programField;
    };

    static constexpr std::array<SynthCcParamDef, 20> kSynthCcParams = {{
        { "flt1Freq",  "Filter 1 Freq",      74, 127, 23 },
        { "flt2Freq",  "Filter 2 Freq",      59,  64, 25 },
        { "fltRes",    "Filter Resonance",   42,   0, 24 },
        { "fltEnvAmt", "Filter Env Amount",  43,  64, 22 },
        { "oscMix",    "Osc 1/2 Mix",         8,  64,  4 },
        { "oscMod",    "Osc Mod Amount",     70,   0,  5 },
        { "osc1Shape", "Osc 1 Shape",        79,  64,  0 },
        { "osc2Shape", "Osc 2 Shape",       102,  64,  3 },
        { "lfo1Rate",  "LFO 1 Rate",         19,  48,  6 },
        { "lfo1Amt",   "LFO 1 Amount",       22,   0,  7 },
        { "lfo2Rate",  "LFO 2 Rate",         23,  48,  8 },
        { "lfo2Amt",   "LFO 2 Amount",       25,   0,  9 },
        { "ampAtk",    "Amp Attack",         73,   0, 10 },
        { "ampDcy",    "Amp Decay",          36,  64, 11 },
        { "ampSus",    "Amp Sustain",        37, 127, 12 },
        { "ampRel",    "Amp Release",        72,  24, 13 },
        { "fltAtk",    "Filter Attack",      38,   0, 15 },
        { "fltDcy",    "Filter Decay",       39,  64, 16 },
        { "fltSus",    "Filter Sustain",     40, 127, 17 },
        { "fltRel",    "Filter Release",     41,  24, 18 },
    }};

    struct UiState {
        nl3::Nl3Board::UiSnapshot hw;
        juce::String romFilename;
        juce::String statusToast;
        float masterLevel = 0.90f;
        float arpRate     = 0.38f;
        float glideRate   = 0.16f;
        float unisonAmt   = 0.25f;
        float pitchStick  = 0.0f;
        float modWheel    = 0.0f;
        bool  auditionOn  = false;
        std::array<bool, 128> heldNotes{};
        float peakL = 0.0f;
        float peakR = 0.0f;
        float limiterGrDb = 0.0f;
        bool  clipped = false;
        float cpuLoadPct = 0.0f;
        int   currentBank = 0;
        int   currentProgram = 0;
        int   activeSlot = 0;
    };

    struct UiStatePod {
        nl3::Nl3Board::UiSnapshotPod hw;
        char romFilename[96]{};
        char statusToast[128]{};
        float masterLevel = 0.90f;
        float arpRate     = 0.38f;
        float glideRate   = 0.16f;
        float unisonAmt   = 0.25f;
        float pitchStick  = 0.0f;
        float modWheel    = 0.0f;
        bool  auditionOn  = false;
        std::array<bool, 128> heldNotes{};
        float peakL = 0.0f;
        float peakR = 0.0f;
        float limiterGrDb = 0.0f;
        bool  clipped = false;
        float cpuLoadPct = 0.0f;
        int   currentBank = 0;
        int   currentProgram = 0;
        int   activeSlot = 0;
    };

    OpenNl3Processor();
    ~OpenNl3Processor() override;

    // AudioProcessor overrides
    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    void reset() override;
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlockBypassed(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "OpenAM-NL3-HW"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return true; }
    bool isMidiEffect() const override { return false; }
    // 45 s amp release (last finite panel mark, manual p. 80) + 92 s Post-FX delay ring to -60 dB.
    double getTailLengthSeconds() const override { return 137.0; }

    int getNumPrograms() override { return 128; }
    int getCurrentProgram() override;
    void setCurrentProgram(int index) override;
    const juce::String getProgramName(int index) override;
    void changeProgramName(int index, const juce::String& newName) override;

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    // Lock-free UI -> Hardware actions
    bool loadRomFromFile(const juce::File& file, bool persistPath = true, bool applyActivePatch = true);
    bool importSysexFromFile(const juce::File& file);
    bool exportSysexDump(const juce::File& file);
    bool exportFlashBackup(const juce::File& file);
    bool importFlashBackup(const juce::File& file);
    void turnEncoder(int hwEncId, int steps);
    void turnDial(int steps);
    void setPanelButton(int hwBtnId, bool pressed);
    void releaseShiftAfterCombo();
    void setPitchStick(float normMinus1To1);
    void setModWheel(float norm0To1);
    void setMasterLevel(float norm0To1);
    void setArpRate(float norm0To1);
    void setGlideRate(float norm0To1);
    void setUnisonAmt(float norm0To1);
    void setAftertouch(float norm0To1);
    void selectBankAndProgram(int bank0to7, int prog0to127);
    void selectSlot(int slot0to3);
    void copySlotToSlot(int srcSlot, int dstSlot);
    void swapSlots(int slotA, int slotB);
    void triggerInitSound(bool fmInit = false);
    void triggerAuditionChord(bool down);
    void sendAllNotesOff();
    void sendVirtualNote(int midiNote, bool isOn, int velocity = 100);
    void sendVirtualMidi(const juce::MidiMessage& msg);
    void uiBeginParamGesture(const juce::String& id);
    void uiEndParamGesture(const juce::String& id);

    // Shared Suite API
    UiState getUiState() const;
    std::unique_lock<std::mutex> acquireBoardLockForTest() { return std::unique_lock<std::mutex>(boardMutex_); }
    bool isPanelButtonDown(int hwBtnId) const;
    suite::HardwareRomInfo buildHardwareRomInfo() const;
    juce::AudioProcessorValueTreeState& apvts() { return apvts_; }
    MidiCcMapping& midiCc() { return midiCc_; }
    const suite::ExtendedSettings& getExtendedSettings() const noexcept { return extSettings_; }
    void applyExtendedSettings(const suite::ExtendedSettings& next);
    suite::MtsEspClient& mtsClient() noexcept { return mtsEsp_; }
    suite::PatchBankManager& patchManager() noexcept { return patchManager_; }
    void rebuildPatchManagerBanks();
    bool loadPatchRecord(const suite::PatchRecord& rec);
    bool saveCurrentPatchToUserBank(const juce::String& name, const juce::String& bankId);
    void revertToSavedPatch();
    void mutateCurrentPatch(float amount);
    void copyPatchToClipboard();
    bool pastePatchFromClipboard();
    bool importPatchFile(const juce::File& file);
    bool exportPatchPackZip(const juce::File& destZip);
    bool createUserPatchBank(const juce::String& name);
    bool renameUserPatchBank(const juce::String& bankId, const juce::String& newName);
    bool duplicateUserPatchBank(const juce::String& bankId);
    bool deleteUserPatchBank(const juce::String& bankId);
    bool performUndo();
    bool performRedo();
    bool canUndo() const;
    bool canRedo() const;
    void selectAbSlot(int slot);
    void copyActiveAbSlot();
    int abActiveSlot() const noexcept { return abSlots_.activeSlot(); }
    bool isPatchDirty() const noexcept { return patchDirty_.load(std::memory_order_relaxed); }
    juce::File renderPreviewWav();
    juce::File renderArpMidiClip();

    int savedEditorWidth() const noexcept { return savedEditorW_.load(std::memory_order_relaxed); }
    int savedEditorHeight() const noexcept { return savedEditorH_.load(std::memory_order_relaxed); }
    void setSavedEditorSize(int w, int h) noexcept {
        savedEditorW_.store(w, std::memory_order_relaxed);
        savedEditorH_.store(h, std::memory_order_relaxed);
    }

    template <typename RenderFn, typename TickFn>
    static void advanceMidiClockSpan(double& phase, double clocksPerSample,
                                     int start, int end,
                                     RenderFn&& render, TickFn&& emitTick) {
        int pos = start;
        if (clocksPerSample <= 0.0 || !std::isfinite(clocksPerSample)) {
            if (end > pos) render(pos, end - pos);
            return;
        }
        constexpr double kSampleEps = 1e-9;
        while (pos < end) {
            const int span = end - pos;
            const double samplesToTick = (1.0 - phase) / clocksPerSample;
            if (samplesToTick <= kSampleEps) {
                emitTick();
                phase -= 1.0;
                continue;
            }
            const int offset = (samplesToTick >= static_cast<double>(span))
                ? span
                : std::max(1, static_cast<int>(std::ceil(samplesToTick - kSampleEps)));
            if (offset >= span) {
                render(pos, span);
                phase += clocksPerSample * static_cast<double>(span);
                break;
            }
            render(pos, offset);
            pos += offset;
            phase += clocksPerSample * static_cast<double>(offset);
            emitTick();
            phase -= 1.0;
        }
    }

    juce::MidiKeyboardState keyboardState;

private:
    struct PendingCmd {
        enum Type : uint8_t {
            EncTurn, DialTurn, BtnSet, ShiftDeferredRelease,
            PitchStick, ModWheel, MasterLevel, ArpRate, GlideRate, UnisonAmt, Aftertouch,
            MidiMsg, InitSound, SelectProg, SelectSlot, Panic
        } type = EncTurn;
        int   id = 0;
        int   iVal = 0;
        float fVal = 0.0f;
        uint8_t midiBytes[3]{};
        uint8_t midiLen = 0;
    };

    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();
    void timerCallback() override;
    void autoDiscoverAndLoadRom();
    bool importSysexBytes(const uint8_t* data, size_t size, const juce::String& label);
    void syncSynthCcParamsFromFrameLocked(const uint8_t* src, bool syncParams = true);
    bool queueBundledPatchLocked(int bankIdx, int slot, bool drain, bool syncParams = true);
    void saveRomPathConfig(const juce::String& path);
    juce::File getRomConfigFile() const;
    void enqueueCmd(const PendingCmd& cmd) noexcept;
    void flushCommandsLocked();
    void syncApvtsToBoardLocked();
    void syncBoardToApvtsLocked();
    uint32_t currentSynthCcEditMaskLocked() const noexcept;
    void resetSynthCcTrackingToApvtsLocked() noexcept;
    double updateMidiClockTransportLocked(double bpm, bool playing);
    void advanceButtonDwellLocked(int numSamples);
    void publishSnapshotLocked();
    void setToastLocked(const juce::String& msg);
    void trackMidiMessage(const uint8_t* data, int len);
    void releaseTrackedNotesLocked(int channelOrNegAll);
    uint64_t computeUndoStateHash() const noexcept;
    juce::MemoryBlock capturePatchStateBlock();
    void applyPatchStateBlock(const juce::MemoryBlock& mb, bool preserveLocked = false);

    mutable std::mutex boardMutex_;
    nl3::Nl3Board board_;

    juce::AudioProcessorValueTreeState apvts_;
    MidiCcMapping midiCc_{ apvts_ };
    suite::StateUndoManager undo_;
    suite::AbCompareSlots abSlots_;
    suite::ExtendedSettings extSettings_;
    mutable suite::TripleBuffer<suite::RtSettings> rtSettings_;
    suite::MtsEspClient mtsEsp_;
    suite::AnalogUnisonEnsemble analogUnison_;
    suite::SafetyLimiter safetyLimiter_;
    suite::PostFxRack postFx_;
    suite::MidiOutFramer<> midiOutFramer_;
    suite::PatchBankManager patchManager_{ "OpenAM-NL3-HW" };
    juce::File userBanksRoot_;
    juce::MemoryBlock lastSavedBlock_;
    juce::MemoryBlock clipboardBlock_;

    suite::SpscRing<PendingCmd, 512> cmdFifo_;
    juce::MidiBuffer deferredMidi_; // MIDI of a block that missed boardMutex_
    mutable suite::TripleBuffer<UiStatePod> snapPodBuf_;
    std::array<std::atomic<bool>, 80> btnDownAtomic_{};

    juce::String loadedRomPath_;
    juce::String loadedRomName_;
    std::string loadedRomSha256_;
    uint32_t loadedRomCrc32_ = 0;
    char statusToastBuf_[128]{};
    int toastFramesRemaining_ = 0;
    bool auditionDown_ = false;
    bool bypassed_ = false; // set when a bypassed block queued the release; processBlock clears it
    std::array<bool, 128> heldNotes_{};
    std::array<uint64_t, 16> activeNotesChLo_{};
    std::array<uint64_t, 16> activeNotesChHi_{};
    std::array<uint8_t, 16>  midiOutBank_{};
    std::array<int, 80>   buttonHoldSamples_{};
    std::array<bool, 80>  buttonPendingRelease_{};
    double hostSampleRate_ = 48000.0;
    std::vector<float> monoScratchR_;
    bool hostWasPlaying_ = false;
    double midiClockPhase_ = 0.0;
    float lastCpuPct_ = 0.0f;

    float masterLevel_ = 0.90f;
    float arpRate_     = 0.38f;
    float glideRate_   = 0.16f;
    float unisonAmt_   = 0.25f;
    float pitchStick_  = 0.0f;
    float modWheel_    = 0.0f;

    float lastApvtsMaster_ = 0.90f;
    float lastApvtsArp_    = 0.38f;
    float lastApvtsGlide_  = 0.16f;
    float lastApvtsUnison_ = 0.25f;
    float lastApvtsPitch_  = 0.0f;
    float lastApvtsMod_    = 0.0f;
    float lastApvtsAt_     = 0.0f;
    int   lastApvtsSlot_   = 0;
    std::array<std::atomic<int>, 20> lastSynthCcVal_{};
    std::atomic<uint32_t> synthCcSentMask_{ 0 };
    const MidiCcMapping::Entry* ccMaster_ = nullptr;
    const MidiCcMapping::Entry* ccArp_    = nullptr;
    const MidiCcMapping::Entry* ccGlide_  = nullptr;
    const MidiCcMapping::Entry* ccUnison_ = nullptr;
    const MidiCcMapping::Entry* ccPitch_  = nullptr;
    const MidiCcMapping::Entry* ccMod_    = nullptr;
    const MidiCcMapping::Entry* ccAt_     = nullptr;
    const MidiCcMapping::Entry* ccSlot_   = nullptr;
    const std::atomic<float>* unisonEnsOnRaw_      = nullptr;
    const std::atomic<float>* unisonEnsModelRaw_   = nullptr;
    const std::atomic<float>* unisonEnsVoicesRaw_  = nullptr;
    const std::atomic<float>* unisonEnsDetuneRaw_  = nullptr;
    const std::atomic<float>* unisonEnsSpreadRaw_  = nullptr;
    const std::atomic<float>* unisonEnsBodyRaw_    = nullptr;
    const std::atomic<float>* unisonEnsVintageRaw_ = nullptr;
    const MidiCcMapping::Entry* ccUniOn_      = nullptr;
    const MidiCcMapping::Entry* ccUniModel_   = nullptr;
    const MidiCcMapping::Entry* ccUniVoices_  = nullptr;
    const MidiCcMapping::Entry* ccUniDetune_  = nullptr;
    const MidiCcMapping::Entry* ccUniSpread_  = nullptr;
    const MidiCcMapping::Entry* ccUniBody_    = nullptr;
    const MidiCcMapping::Entry* ccUniVintage_ = nullptr;
    std::array<const MidiCcMapping::Entry*, 20> synthCcEntries_{};
    std::vector<std::atomic<float>*> allParamRaws_;
    uint64_t lastUndoStateHash_ = 0;
    bool hasUndoStateHash_ = false;

    std::atomic<int> activeBundledBank_{ 0 }; // -1 = hardware Flash currentBank_, 0..1 = bundledBanks()
    std::atomic<int> currentBank_{ 0 };
    std::atomic<int> currentProgram_{ 0 };
    std::atomic<int> activeSlot_{ 0 };
    std::atomic<bool> patchDirty_{ false };
    std::atomic<bool> hostProgramNotifyPending_{ false };
    std::atomic<int> savedEditorW_{ 0 };
    std::atomic<int> savedEditorH_{ 0 };
    bool stateRestored_ = false;

    suite::LastSessionState lastSession_{ *this, "OpenAM-NL3-HW" };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(OpenNl3Processor)
};
