#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_utils/juce_audio_utils.h>

#include "hw/Nl3Board.h"
#include "hw/Nl3RomLoader.h"

#include <array>
#include <atomic>
#include <deque>
#include <mutex>
#include <vector>

class OpenNl3Processor : public juce::AudioProcessor {
public:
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
    };

    OpenNl3Processor();
    ~OpenNl3Processor() override = default;

    // AudioProcessor overrides
    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "OpenAM-NL3-HW"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return true; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 4.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return "Nord Lead 3"; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    // Thread-safe UI -> Hardware actions
    bool loadRomFromFile(const juce::File& file, bool persistPath = true);
    bool importSysexFromFile(const juce::File& file);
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
    void triggerInitSound(bool fmInit = false);
    void triggerAuditionChord(bool down);
    void sendAllNotesOff();
    void sendVirtualNote(int midiNote, bool isOn, int velocity = 100);
    void sendVirtualMidi(const juce::MidiMessage& msg);

    UiState getUiState() const;
    bool isPanelButtonDown(int hwBtnId) const;
    juce::MidiKeyboardState keyboardState;

private:
    struct PendingCmd {
        enum Type : uint8_t {
            EncTurn, DialTurn, BtnSet, ShiftDeferredRelease,
            PitchStick, ModWheel, MasterLevel, ArpRate, GlideRate, UnisonAmt, Aftertouch,
            MidiMsg, InitSound
        } type = EncTurn;
        int   id = 0;
        int   iVal = 0;
        float fVal = 0.0f;
        uint8_t midiBytes[3]{};
        uint8_t midiLen = 0;
    };

    mutable std::mutex boardMutex_;
    nl3::Nl3Board board_;

    mutable std::mutex cmdMutex_;
    std::deque<PendingCmd> cmdQueue_;

    mutable std::mutex snapMutex_;
    UiState uiState_;

    juce::String loadedRomPath_;
    juce::String loadedRomName_;
    juce::String statusToast_;
    int toastFramesRemaining_ = 0;
    bool auditionDown_ = false;
    std::array<bool, 128> heldNotes_{};
    std::array<int, 80>   buttonHoldSamples_{};
    std::array<bool, 80>  buttonPendingRelease_{};
    double hostSampleRate_ = 48000.0;

    float masterLevel_ = 0.90f;
    float arpRate_     = 0.38f;
    float glideRate_   = 0.16f;
    float unisonAmt_   = 0.25f;
    float pitchStick_  = 0.0f;
    float modWheel_    = 0.0f;

    // MIDI OUT parser state (reassembles raw bytes from MC68331 SCI TX)
    std::vector<uint8_t> midiOutBuf_;

    void autoDiscoverAndLoadRom();
    void saveRomPathConfig(const juce::String& path);
    juce::File getRomConfigFile() const;
    void enqueueCmd(const PendingCmd& cmd);
    void flushCommandsLocked();
    void advanceButtonDwellLocked(int numSamples);
    void publishSnapshotLocked();
    void setToastLocked(const juce::String& msg);
    void trackMidiMessage(const uint8_t* data, int len);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(OpenNl3Processor)
};
