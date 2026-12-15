#include "PluginProcessor.h"
#include "PluginEditor.h"

#include <algorithm>
#include <cmath>

OpenNl3Processor::OpenNl3Processor()
    : AudioProcessor(BusesProperties()
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true)) {
    autoDiscoverAndLoadRom();
}

juce::File OpenNl3Processor::getRomConfigFile() const {
    auto dir = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                   .getChildFile("OpenAM-NL3-HW");
    dir.createDirectory();
    return dir.getChildFile("rom_path.txt");
}

void OpenNl3Processor::saveRomPathConfig(const juce::String& path) {
    auto f = getRomConfigFile();
    f.replaceWithText(path);
}

void OpenNl3Processor::autoDiscoverAndLoadRom() {
    // 1. Check saved user ROM path first
    auto cfg = getRomConfigFile();
    if (cfg.existsAsFile()) {
        auto saved = cfg.loadFileAsString().trim();
        if (saved.isNotEmpty()) {
            juce::File f(saved);
            if (f.existsAsFile() && loadRomFromFile(f, false)) {
                return;
            }
        }
    }

    // 2. Auto-discover from Documents/OpenAM-NL3-HW/ROMs (or OpenNL3/ROMs), Downloads, app directory
    std::string found = nl3::Nl3RomLoader::findDefaultRomPath();
    if (!found.empty()) {
        juce::File f(found);
        if (f.existsAsFile() && loadRomFromFile(f, false)) {
            return;
        }
    }

    std::lock_guard<std::mutex> lk(boardMutex_);
    setToastLocked("Drop Nord Lead 3 OS v1.20 ROM (.zip / .exe) or click Load ROM");
    publishSnapshotLocked();
}

bool OpenNl3Processor::loadRomFromFile(const juce::File& file, bool persistPath) {
    nl3::Nl3RomImage img;
    if (!nl3::Nl3RomLoader::loadFromFile(file.getFullPathName().toStdString(), img)) {
        std::lock_guard<std::mutex> lk(boardMutex_);
        setToastLocked(juce::String("ROM Error: ") + img.statusMessage);
        publishSnapshotLocked();
        return false;
    }

    std::lock_guard<std::mutex> lk(boardMutex_);
    if (!board_.loadRom(img)) {
        setToastLocked("Failed to mount ROM image");
        publishSnapshotLocked();
        return false;
    }

    board_.setMasterLevel(masterLevel_);
    board_.setArpRate(arpRate_);
    board_.setGlideRate(glideRate_);
    board_.setUnisonAmt(unisonAmt_);
    board_.setPitchStick(0.0f);
    board_.setModWheel(0.0f);
    buttonHoldSamples_.fill(0);
    buttonPendingRelease_.fill(false);

    bool ok = board_.boot(8000);
    if (ok) {
        // Initialize Slot A to Clavia's built-in Init Sound so the synth plays immediately on first key
        board_.triggerInitSound(false);
    }

    loadedRomPath_ = file.getFullPathName();
    loadedRomName_ = file.getFileName();
    if (persistPath) {
        saveRomPathConfig(loadedRomPath_);
    }

    setToastLocked(ok ? ("Booted Nord Lead 3 " + juce::String(board_.captureSnapshot().romVersion) + " (MC68331 + 6x DSP56362)")
                      : "ROM loaded (boot incomplete)");
    publishSnapshotLocked();
    return ok;
}

bool OpenNl3Processor::importSysexFromFile(const juce::File& file) {
    juce::MemoryBlock mb;
    if (!file.loadFileAsData(mb) || mb.getSize() < 4) {
        std::lock_guard<std::mutex> lk(boardMutex_);
        setToastLocked("Invalid SysEx file");
        publishSnapshotLocked();
        return false;
    }

    std::lock_guard<std::mutex> lk(boardMutex_);
    if (!board_.rom.valid) {
        setToastLocked("Load Nord Lead 3 ROM before importing .syx");
        publishSnapshotLocked();
        return false;
    }

    const auto* bytes = static_cast<const uint8_t*>(mb.getData());
    board_.pushMidiMessage(bytes, mb.getSize());
    setToastLocked("Streaming SysEx: " + file.getFileName() + " (" + juce::String(mb.getSize()) + " bytes)");
    publishSnapshotLocked();
    return true;
}

void OpenNl3Processor::prepareToPlay(double sampleRate, int /*samplesPerBlock*/) {
    std::lock_guard<std::mutex> lk(boardMutex_);
    hostSampleRate_ = (sampleRate > 0.0) ? sampleRate : 48000.0;
    board_.setHostSampleRate(hostSampleRate_);
    publishSnapshotLocked();
}

bool OpenNl3Processor::isBusesLayoutSupported(const BusesLayout& layouts) const {
    return layouts.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
}

void OpenNl3Processor::enqueueCmd(const PendingCmd& cmd) {
    std::lock_guard<std::mutex> lk(cmdMutex_);
    cmdQueue_.push_back(cmd);
}

void OpenNl3Processor::turnEncoder(int hwEncId, int steps) {
    PendingCmd c;
    c.type = PendingCmd::EncTurn;
    c.id = hwEncId;
    c.iVal = steps;
    enqueueCmd(c);
}

void OpenNl3Processor::turnDial(int steps) {
    PendingCmd c;
    c.type = PendingCmd::DialTurn;
    c.iVal = steps;
    enqueueCmd(c);
}

void OpenNl3Processor::setPanelButton(int hwBtnId, bool pressed) {
    PendingCmd c;
    c.type = PendingCmd::BtnSet;
    c.id = hwBtnId;
    c.iVal = pressed ? 1 : 0;
    enqueueCmd(c);
}

void OpenNl3Processor::releaseShiftAfterCombo() {
    PendingCmd c;
    c.type = PendingCmd::ShiftDeferredRelease;
    enqueueCmd(c);
}

void OpenNl3Processor::setPitchStick(float normMinus1To1) {
    PendingCmd c;
    c.type = PendingCmd::PitchStick;
    c.fVal = std::clamp(normMinus1To1, -1.0f, 1.0f);
    enqueueCmd(c);
}

void OpenNl3Processor::setModWheel(float norm0To1) {
    PendingCmd c;
    c.type = PendingCmd::ModWheel;
    c.fVal = std::clamp(norm0To1, 0.0f, 1.0f);
    enqueueCmd(c);
}

void OpenNl3Processor::setMasterLevel(float norm0To1) {
    PendingCmd c;
    c.type = PendingCmd::MasterLevel;
    c.fVal = std::clamp(norm0To1, 0.0f, 1.0f);
    enqueueCmd(c);
}

void OpenNl3Processor::setArpRate(float norm0To1) {
    PendingCmd c;
    c.type = PendingCmd::ArpRate;
    c.fVal = std::clamp(norm0To1, 0.0f, 1.0f);
    enqueueCmd(c);
}

void OpenNl3Processor::setGlideRate(float norm0To1) {
    PendingCmd c;
    c.type = PendingCmd::GlideRate;
    c.fVal = std::clamp(norm0To1, 0.0f, 1.0f);
    enqueueCmd(c);
}

void OpenNl3Processor::setUnisonAmt(float norm0To1) {
    PendingCmd c;
    c.type = PendingCmd::UnisonAmt;
    c.fVal = std::clamp(norm0To1, 0.0f, 1.0f);
    enqueueCmd(c);
}

void OpenNl3Processor::setAftertouch(float norm0To1) {
    PendingCmd c;
    c.type = PendingCmd::Aftertouch;
    c.fVal = std::clamp(norm0To1, 0.0f, 1.0f);
    enqueueCmd(c);
}

void OpenNl3Processor::triggerInitSound(bool fmInit) {
    PendingCmd c;
    c.type = PendingCmd::InitSound;
    c.iVal = fmInit ? 1 : 0;
    enqueueCmd(c);
}

void OpenNl3Processor::sendVirtualNote(int midiNote, bool isOn, int velocity) {
    if (midiNote < 0 || midiNote > 127) return;
    if (isOn) keyboardState.noteOn(1, midiNote, float(velocity) / 127.0f);
    else      keyboardState.noteOff(1, midiNote, 0.0f);
    auto msg = isOn ? juce::MidiMessage::noteOn(1, midiNote, static_cast<juce::uint8>(velocity))
                    : juce::MidiMessage::noteOff(1, midiNote, static_cast<juce::uint8>(0));
    sendVirtualMidi(msg);
}

void OpenNl3Processor::sendVirtualMidi(const juce::MidiMessage& msg) {
    if (msg.getRawDataSize() <= 0 || msg.getRawDataSize() > 3) return;
    PendingCmd c;
    c.type = PendingCmd::MidiMsg;
    c.midiLen = static_cast<uint8_t>(msg.getRawDataSize());
    std::memcpy(c.midiBytes, msg.getRawData(), c.midiLen);
    enqueueCmd(c);
}

void OpenNl3Processor::triggerAuditionChord(bool down) {
    // Rich Cm9 / lush synth chord: C3, G3, Bb3, D4, G4
    static constexpr int kNotes[5] = { 48, 55, 58, 62, 67 };
    auditionDown_ = down;
    for (int n : kNotes) {
        sendVirtualNote(n, down, 102);
    }
}

void OpenNl3Processor::sendAllNotesOff() {
    auditionDown_ = false;
    keyboardState.allNotesOff(0);
    for (int ch = 1; ch <= 4; ++ch) {
        sendVirtualMidi(juce::MidiMessage::controllerEvent(ch, 123, 0));
        sendVirtualMidi(juce::MidiMessage::controllerEvent(ch, 120, 0));
    }
    std::lock_guard<std::mutex> lk(boardMutex_);
    heldNotes_.fill(false);
    setToastLocked("All Notes Off (MIDI Panic)");
    publishSnapshotLocked();
}

void OpenNl3Processor::trackMidiMessage(const uint8_t* data, int len) {
    if (len < 2) return;
    uint8_t status = data[0] & 0xF0u;
    if (status == 0x90u && len >= 3) {
        uint8_t note = data[1] & 0x7Fu;
        heldNotes_[note] = (data[2] > 0);
    } else if (status == 0x80u && len >= 2) {
        uint8_t note = data[1] & 0x7Fu;
        heldNotes_[note] = false;
    } else if (status == 0xB0u && len >= 3) {
        if (data[1] == 1) {
            modWheel_ = float(data[2]) / 127.0f;
            board_.setModWheel(modWheel_);
        } else if (data[1] == 120 || data[1] == 123) {
            heldNotes_.fill(false);
        }
    } else if (status == 0xE0u && len >= 3) {
        int val14 = int(data[1] & 0x7Fu) | (int(data[2] & 0x7Fu) << 7);
        pitchStick_ = float(val14 - 8192) / 8192.0f;
        board_.setPitchStick(pitchStick_);
    } else if (status == 0xD0u && len >= 2) {
        board_.setAftertouch(float(data[1] & 0x7Fu) / 127.0f);
    }
}

void OpenNl3Processor::flushCommandsLocked() {
    std::deque<PendingCmd> local;
    {
        std::lock_guard<std::mutex> lk(cmdMutex_);
        local.swap(cmdQueue_);
    }
    for (const auto& c : local) {
        switch (c.type) {
            case PendingCmd::EncTurn:
                board_.turnEncoder(c.id, c.iVal);
                break;
            case PendingCmd::DialTurn:
                board_.turnDial(c.iVal);
                break;
            case PendingCmd::BtnSet: {
                const bool validIdx = (c.id >= 0 && c.id < 80);
                if (!validIdx) break;
                const auto idx = static_cast<size_t>(c.id);
                if (c.iVal != 0) {
                    board_.setButton(c.id, true);
                    buttonPendingRelease_[idx] = false;
                    buttonHoldSamples_[idx] = std::max(256, static_cast<int>(hostSampleRate_ * 0.030));
                    break;
                }
                if (buttonHoldSamples_[idx] > 0) {
                    buttonPendingRelease_[idx] = true;
                    break;
                }
                board_.setButton(c.id, false);
                buttonPendingRelease_[idx] = false;
                break;
            }
            case PendingCmd::ShiftDeferredRelease: {
                const auto shiftIdx = static_cast<size_t>(nl3::hw::BTN_SHIFT);
                const int minShiftTail = std::max(512, static_cast<int>(hostSampleRate_ * 0.055));
                buttonHoldSamples_[shiftIdx] = std::max(buttonHoldSamples_[shiftIdx], minShiftTail);
                buttonPendingRelease_[shiftIdx] = true;
                break;
            }
            case PendingCmd::PitchStick:
                pitchStick_ = c.fVal;
                board_.setPitchStick(c.fVal);
                break;
            case PendingCmd::ModWheel:
                modWheel_ = c.fVal;
                board_.setModWheel(c.fVal);
                break;
            case PendingCmd::MasterLevel:
                masterLevel_ = c.fVal;
                board_.setMasterLevel(c.fVal);
                break;
            case PendingCmd::ArpRate:
                arpRate_ = c.fVal;
                board_.setArpRate(c.fVal);
                break;
            case PendingCmd::GlideRate:
                glideRate_ = c.fVal;
                board_.setGlideRate(c.fVal);
                break;
            case PendingCmd::UnisonAmt:
                unisonAmt_ = c.fVal;
                board_.setUnisonAmt(c.fVal);
                break;
            case PendingCmd::Aftertouch:
                board_.setAftertouch(c.fVal);
                break;
            case PendingCmd::MidiMsg:
                trackMidiMessage(c.midiBytes, c.midiLen);
                board_.pushMidiMessage(c.midiBytes, c.midiLen);
                break;
            case PendingCmd::InitSound:
                board_.triggerInitSound(c.iVal != 0);
                setToastLocked(c.iVal ? "Initialized FM Sound (Shift + Synth)"
                                      : "Initialized Sawtooth Patch (Shift + Sound)");
                break;
        }
    }
}

void OpenNl3Processor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) {
    juce::ScopedNoDenormals noDenormals;

    const int numSamples = buffer.getNumSamples();
    if (buffer.getNumChannels() < 2) {
        buffer.clear();
        return;
    }

    float* outL = buffer.getWritePointer(0);
    float* outR = buffer.getWritePointer(1);

    keyboardState.processNextMidiBuffer(midiMessages, 0, numSamples, false);

    std::lock_guard<std::mutex> lk(boardMutex_);
    flushCommandsLocked();

    // Forward incoming host MIDI (notes, CCs, pitch bend, aftertouch, program change, SysEx)
    for (const auto metadata : midiMessages) {
        const auto msg = metadata.getMessage();
        const uint8_t* raw = msg.getRawData();
        const int sz = msg.getRawDataSize();
        if (sz > 0) {
            trackMidiMessage(raw, sz);
            board_.pushMidiMessage(raw, static_cast<size_t>(sz));
        }
    }

    // Synthesize stereo audio via real MC68331 + 6x Motorola DSP56362 silicon
    board_.processAudio(outL, outR, numSamples);
    advanceButtonDwellLocked(numSamples);

    // Collect MIDI OUT bytes from MC68331 QSM SCI TX (optional outgoing CC/SysEx)
    midiMessages.clear();
    uint8_t outByte = 0;
    while (board_.popMidiOutByte(outByte)) {
        if (outByte & 0x80u) {
            if (outByte >= 0xF8u) {
                midiMessages.addEvent(juce::MidiMessage(outByte), 0);
                continue;
            }
            midiOutBuf_.clear();
            midiOutBuf_.push_back(outByte);
        } else if (!midiOutBuf_.empty()) {
            midiOutBuf_.push_back(outByte);
            uint8_t st = midiOutBuf_[0] & 0xF0u;
            size_t expected = (st == 0xC0u || st == 0xD0u) ? 2u : 3u;
            if (midiOutBuf_.size() >= expected && st >= 0x80u && st <= 0xE0u) {
                midiMessages.addEvent(
                    juce::MidiMessage(midiOutBuf_.data(), static_cast<int>(midiOutBuf_.size())), 0);
                midiOutBuf_.clear();
            }
        }
    }

    if (toastFramesRemaining_ > 0) {
        toastFramesRemaining_ -= numSamples;
        if (toastFramesRemaining_ <= 0) {
            toastFramesRemaining_ = 0;
            statusToast_.clear();
        }
    }

    publishSnapshotLocked();
}

void OpenNl3Processor::advanceButtonDwellLocked(int numSamples) {
    for (size_t i = 0; i < buttonHoldSamples_.size(); ++i) {
        if (buttonHoldSamples_[i] <= 0) continue;
        buttonHoldSamples_[i] -= numSamples;
        if (buttonHoldSamples_[i] > 0) continue;
        buttonHoldSamples_[i] = 0;
        if (!buttonPendingRelease_[i]) continue;
        board_.setButton(static_cast<int>(i), false);
        buttonPendingRelease_[i] = false;
    }
}

void OpenNl3Processor::setToastLocked(const juce::String& msg) {
    statusToast_ = msg;
    toastFramesRemaining_ = 48000 * 4;
}

void OpenNl3Processor::publishSnapshotLocked() {
    UiState next;
    next.hw          = board_.captureSnapshot();
    next.romFilename = loadedRomName_;
    next.statusToast = statusToast_;
    next.masterLevel = masterLevel_;
    next.arpRate     = arpRate_;
    next.glideRate   = glideRate_;
    next.unisonAmt   = unisonAmt_;
    next.pitchStick  = pitchStick_;
    next.modWheel    = modWheel_;
    next.auditionOn  = auditionDown_;
    next.heldNotes   = heldNotes_;

    std::lock_guard<std::mutex> slk(snapMutex_);
    uiState_ = std::move(next);
}

OpenNl3Processor::UiState OpenNl3Processor::getUiState() const {
    std::lock_guard<std::mutex> slk(snapMutex_);
    return uiState_;
}

bool OpenNl3Processor::isPanelButtonDown(int hwBtnId) const {
    std::lock_guard<std::mutex> lk(boardMutex_);
    return board_.isButtonPressed(hwBtnId);
}

void OpenNl3Processor::getStateInformation(juce::MemoryBlock& destData) {
    juce::ValueTree state("OpenNL3State");
    std::vector<uint8_t> userFlash;
    {
        std::lock_guard<std::mutex> lk(boardMutex_);
        state.setProperty("romPath", loadedRomPath_, nullptr);
        state.setProperty("masterLevel", masterLevel_, nullptr);
        state.setProperty("arpRate", arpRate_, nullptr);
        state.setProperty("glideRate", glideRate_, nullptr);
        state.setProperty("unisonAmt", unisonAmt_, nullptr);
        userFlash = board_.getUserFlash();
    }

    // Compress 704 KB user Flash efficiently (erased Flash compresses to <1 KB!)
    juce::MemoryOutputStream compressed;
    {
        juce::GZIPCompressorOutputStream gz(compressed, 5);
        gz.write(userFlash.data(), userFlash.size());
    }
    state.setProperty("userFlashGz", juce::var(compressed.getData(), compressed.getDataSize()), nullptr);

    juce::MemoryOutputStream mos(destData, false);
    state.writeToStream(mos);
}

void OpenNl3Processor::setStateInformation(const void* data, int sizeInBytes) {
    auto state = juce::ValueTree::readFromData(data, static_cast<size_t>(sizeInBytes));
    if (!state.isValid() || !state.hasType("OpenNL3State")) return;

    auto savedPath = state.getProperty("romPath").toString();
    masterLevel_ = float(state.getProperty("masterLevel", 0.90f));
    arpRate_     = float(state.getProperty("arpRate", 0.38f));
    glideRate_   = float(state.getProperty("glideRate", 0.16f));
    unisonAmt_   = float(state.getProperty("unisonAmt", 0.25f));

    if (savedPath.isNotEmpty() && savedPath != loadedRomPath_) {
        juce::File f(savedPath);
        if (f.existsAsFile()) {
            loadRomFromFile(f, false);
        }
    }

    if (auto* mb = state.getProperty("userFlashGz").getBinaryData()) {
        juce::MemoryInputStream mis(mb->getData(), mb->getSize(), false);
        juce::GZIPDecompressorInputStream gz(mis);
        juce::MemoryBlock rawFlash;
        gz.readIntoMemoryBlock(rawFlash);
        if (rawFlash.getSize() > 0) {
            std::vector<uint8_t> vec(rawFlash.getSize());
            std::memcpy(vec.data(), rawFlash.getData(), rawFlash.getSize());
            std::lock_guard<std::mutex> lk(boardMutex_);
            board_.setUserFlash(vec);
            board_.setMasterLevel(masterLevel_);
            board_.setArpRate(arpRate_);
            board_.setGlideRate(glideRate_);
            board_.setUnisonAmt(unisonAmt_);
            publishSnapshotLocked();
        }
    }
}

juce::AudioProcessorEditor* OpenNl3Processor::createEditor() {
    return new OpenNl3Editor(*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() {
    return new OpenNl3Processor();
}
