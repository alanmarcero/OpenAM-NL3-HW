#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "Nl3Presets.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#include <emmintrin.h>
#endif

namespace {

inline void rtSpinPause() noexcept {
#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
    _mm_pause();
#elif defined(__aarch64__) || defined(_M_ARM64)
    __asm__ volatile("yield" ::: "memory");
#else
    std::atomic_signal_fence(std::memory_order_seq_cst);
#endif
}

constexpr auto& kSynthCcParams = OpenNl3Processor::kSynthCcParams;

template <size_t N>
void copyCString(char (&dst)[N], const char* src) noexcept {
    if (src == nullptr) {
        dst[0] = '\0';
        return;
    }
    const size_t n = std::min(std::strlen(src), N - 1);
    std::memcpy(dst, src, n);
    dst[n] = '\0';
}

void setParamSynced(juce::AudioProcessorValueTreeState& apvts, const char* id, float plainVal) {
    if (auto* p = apvts.getParameter(id))
        p->setValueNotifyingHost(p->convertTo0to1(plainVal));
}

int slotButtonForIndex(int slot) noexcept {
    switch (std::clamp(slot, 0, 3)) {
        case 0: return nl3::hw::BTN_SLOT_A;
        case 1: return nl3::hw::BTN_SLOT_B;
        case 2: return nl3::hw::BTN_SLOT_C;
        default: return nl3::hw::BTN_SLOT_D;
    }
}

void computeFileChecksums(const juce::File& file, std::string& shaHexOut, uint32_t& crcOut) {
    shaHexOut.clear();
    crcOut = 0;
    juce::MemoryBlock mb;
    if (!file.loadFileAsData(mb) || mb.getSize() == 0) return;
    const auto* bytes = static_cast<const uint8_t*>(mb.getData());
    const size_t n = mb.getSize();
    shaHexOut = suite::sha256Hex(bytes, n);
    crcOut = suite::crc32(bytes, n);
}

constexpr size_t kNl3SyxFrameSize = 261;
constexpr size_t kNl3SyxProgramsPerBank = 128;
constexpr size_t kNl3SyxNameOffset = 7;
constexpr size_t kNl3SyxNameLength = 16;

struct BundledBankDef {
    const char* id;
    const char* name;
    const char* data;
    int size;
};

const std::array<BundledBankDef, 2>& bundledBanks() noexcept {
    static const std::array<BundledBankDef, 2> kBanks = {{
        { "bundled_alan_nl3_rev3",    "Alan M: NL3 rev3",    nl3presets::Alan_M_NL3_rev3_syx,    nl3presets::Alan_M_NL3_rev3_syxSize },
        { "bundled_alan_nl2_for_nl3", "Alan M: NL2 for NL3", nl3presets::Alan_M_NL2_for_NL3_syx, nl3presets::Alan_M_NL2_for_NL3_syxSize },
    }};
    return kBanks;
}

const uint8_t* bundledPatchFrame(const BundledBankDef& bank, size_t slot) noexcept {
    if (bank.data == nullptr || bank.size <= 0 || slot >= kNl3SyxProgramsPerBank)
        return nullptr;
    const size_t offset = slot * kNl3SyxFrameSize;
    if (offset + kNl3SyxFrameSize > static_cast<size_t>(bank.size))
        return nullptr;
    const auto* frame = reinterpret_cast<const uint8_t*>(bank.data) + offset;
    if (frame[0] != 0xF0u || frame[kNl3SyxFrameSize - 1] != 0xF7u)
        return nullptr;
    return frame;
}

juce::String readNl3PatchName(const uint8_t* frame) {
    char buf[kNl3SyxNameLength + 1]{};
    for (size_t i = 0; i < kNl3SyxNameLength; ++i) {
        const uint8_t ch = frame[kNl3SyxNameOffset + i];
        if (ch == 0u) break;
        buf[i] = (ch >= 0x20u && ch <= 0x7Eu) ? static_cast<char>(ch) : ' ';
    }
    return juce::String(buf).trim();
}

bool isValidNl3PatchFrame(const uint8_t* frame, size_t len) noexcept {
    if (frame == nullptr || len != kNl3SyxFrameSize)
        return false;
    if (frame[0] != 0xF0u || frame[1] != 0x33u || frame[3] != 0x09u || frame[kNl3SyxFrameSize - 1] != 0xF7u)
        return false;
    if (frame[4] != 0x20u && frame[4] != 0x21u)
        return false;
    for (size_t i = 1; i + 1 < kNl3SyxFrameSize; ++i) {
        if (frame[i] >= 0x80u)
            return false;
    }
    return true;
}

bool readSmfVlq(const uint8_t* data, size_t end, size_t& pos, uint32_t& out) noexcept {
    out = 0;
    for (int i = 0; i < 4; ++i) {
        if (pos >= end) return false;
        const uint8_t b = data[pos++];
        out = (out << 7) | (b & 0x7Fu);
        if ((b & 0x80u) == 0u) return true;
    }
    return false;
}

std::vector<std::array<uint8_t, kNl3SyxFrameSize>> extractNl3SyxFrames(const uint8_t* data, size_t size) {
    std::vector<std::array<uint8_t, kNl3SyxFrameSize>> out;
    if (data == nullptr || size < kNl3SyxFrameSize)
        return out;

    if (size >= 14 && std::memcmp(data, "MThd", 4) == 0) {
        size_t pos = 0;
        while (pos + 8 <= size) {
            const bool isTrack = (std::memcmp(data + pos, "MTrk", 4) == 0);
            const uint32_t chunkLen = (uint32_t(data[pos + 4]) << 24) | (uint32_t(data[pos + 5]) << 16)
                                    | (uint32_t(data[pos + 6]) << 8) | uint32_t(data[pos + 7]);
            pos += 8;
            if (chunkLen > size - pos)
                break;
            const size_t trackEnd = pos + chunkLen;
            if (!isTrack) {
                pos = trackEnd;
                continue;
            }
            uint8_t runningStatus = 0;
            while (pos < trackEnd) {
                uint32_t delta = 0;
                if (!readSmfVlq(data, trackEnd, pos, delta) || pos >= trackEnd)
                    break;
                uint8_t status = data[pos];
                if (status >= 0x80u) {
                    ++pos;
                    if (status < 0xF0u)
                        runningStatus = status;
                } else {
                    status = runningStatus;
                }
                if (status == 0xF0u || status == 0xF7u) {
                    uint32_t len = 0;
                    if (!readSmfVlq(data, trackEnd, pos, len) || len > trackEnd - pos)
                        break;
                    if (status == 0xF0u && len == kNl3SyxFrameSize - 1) {
                        std::array<uint8_t, kNl3SyxFrameSize> frame{};
                        frame[0] = 0xF0u;
                        std::memcpy(frame.data() + 1, data + pos, len);
                        if (isValidNl3PatchFrame(frame.data(), frame.size()))
                            out.push_back(frame);
                    }
                    pos += len;
                } else if (status == 0xFFu) {
                    if (pos >= trackEnd) break;
                    ++pos; // meta type
                    uint32_t len = 0;
                    if (!readSmfVlq(data, trackEnd, pos, len) || len > trackEnd - pos)
                        break;
                    pos += len;
                } else if (status >= 0x80u && status < 0xF0u) {
                    const uint8_t hi = status & 0xF0u;
                    const size_t nBytes = (hi == 0xC0u || hi == 0xD0u) ? 1u : 2u;
                    if (nBytes > trackEnd - pos) break;
                    pos += nBytes;
                } else {
                    break;
                }
            }
            pos = trackEnd;
        }
        return out;
    }

    for (size_t i = 0; i + kNl3SyxFrameSize <= size; ++i) {
        if (isValidNl3PatchFrame(data + i, kNl3SyxFrameSize)) {
            std::array<uint8_t, kNl3SyxFrameSize> frame{};
            std::memcpy(frame.data(), data + i, kNl3SyxFrameSize);
            out.push_back(frame);
            i += kNl3SyxFrameSize - 1;
        }
    }
    return out;
}

void queueNl3FrameLocked(nl3::Nl3Board& board, const uint8_t* src, bool drain) {
    std::array<uint8_t, kNl3SyxFrameSize> frame{};
    std::memcpy(frame.data(), src, frame.size());
    // Retarget memory-location dump (0x21) to active-slot edit buffer (0x20, 0x04) so user Flash stays intact;
    // NL3's checksum only covers the packed payload (bytes 41..259).
    frame[4] = 0x20u;
    frame[5] = 0x04u;
    frame[6] = 0x00u;
    board.pushMidiMessage(frame.data(), frame.size());
    if (drain)
        board.drainMidiIn(100, 160); // OS v1.20 commits SysEx at ~60 ms and finishes 2x16 LCD redraw by ~140 ms.
}

} // namespace

OpenNl3Processor::OpenNl3Processor()
    : AudioProcessor(BusesProperties()
                         .withOutput("Out A/B (Main)", juce::AudioChannelSet::stereo(), true)
                         .withOutput("Out C/D (Aux)", juce::AudioChannelSet::stereo(), false)),
      apvts_(*this, nullptr, "PARAMS", createParameterLayout()) {
    (void)suite::StandaloneAudioBridge::instance();
    for (auto& a : btnDownAtomic_) a.store(false, std::memory_order_relaxed);
    for (size_t i = 0; i < kSynthCcParams.size(); ++i) {
        lastSynthCcVal_[i].store(kSynthCcParams[i].defVal, std::memory_order_relaxed);
        synthCcEntries_[i] = midiCc_.findEntry(apvts_.getRawParameterValue(kSynthCcParams[i].id));
    }
    ccMaster_ = midiCc_.findEntry(apvts_.getRawParameterValue("masterLevel"));
    ccArp_    = midiCc_.findEntry(apvts_.getRawParameterValue("arpRate"));
    ccGlide_  = midiCc_.findEntry(apvts_.getRawParameterValue("glideRate"));
    ccUnison_ = midiCc_.findEntry(apvts_.getRawParameterValue("unisonAmt"));
    ccPitch_  = midiCc_.findEntry(apvts_.getRawParameterValue("pitchStick"));
    ccMod_    = midiCc_.findEntry(apvts_.getRawParameterValue("modWheel"));
    ccAt_     = midiCc_.findEntry(apvts_.getRawParameterValue("aftertouch"));
    ccSlot_   = midiCc_.findEntry(apvts_.getRawParameterValue("activeSlot"));
    unisonEnsOnRaw_      = apvts_.getRawParameterValue("openam_unison_on");
    unisonEnsModelRaw_   = apvts_.getRawParameterValue("openam_unison_model");
    unisonEnsVoicesRaw_  = apvts_.getRawParameterValue("openam_unison_voices");
    unisonEnsDetuneRaw_  = apvts_.getRawParameterValue("openam_unison_detune");
    unisonEnsSpreadRaw_  = apvts_.getRawParameterValue("openam_unison_spread");
    unisonEnsBodyRaw_    = apvts_.getRawParameterValue("openam_unison_body");
    unisonEnsVintageRaw_ = apvts_.getRawParameterValue("openam_unison_vintage");
    ccUniOn_      = midiCc_.findEntry(unisonEnsOnRaw_);
    ccUniModel_   = midiCc_.findEntry(unisonEnsModelRaw_);
    ccUniVoices_  = midiCc_.findEntry(unisonEnsVoicesRaw_);
    ccUniDetune_  = midiCc_.findEntry(unisonEnsDetuneRaw_);
    ccUniSpread_  = midiCc_.findEntry(unisonEnsSpreadRaw_);
    ccUniBody_    = midiCc_.findEntry(unisonEnsBodyRaw_);
    ccUniVintage_ = midiCc_.findEntry(unisonEnsVintageRaw_);
    analogUnison_.prepare(hostSampleRate_);
    allParamRaws_.reserve(40);
    for (auto* p : getParameters()) {
        if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(p)) {
            if (auto* raw = apvts_.getRawParameterValue(ranged->paramID))
                allParamRaws_.push_back(raw);
        }
    }

    userBanksRoot_ = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
                         .getChildFile("Alan Marcero")
                         .getChildFile("OpenAM-NL3-HW")
                         .getChildFile("UserBanks");
    if (wrapperType != wrapperType_Undefined) {
        extSettings_.loadDefaults("OpenAM-NL3-HW");
        patchManager_.loadDatabase();
    }
    rtSettings_.publish(extSettings_.rt);

    autoDiscoverAndLoadRom();
    {
        std::lock_guard<std::mutex> lk(boardMutex_);
        board_.setTurboMidi(extSettings_.rt.turboMidi);
        board_.setMulticoreEnabled(extSettings_.rt.multicoreEnabled);
        publishSnapshotLocked();
    }

    rebuildPatchManagerBanks();
    lastSession_.initialize();
    if (!stateRestored_) {
        auto suppress = lastSession_.suppressMarkingDirty();
        activeBundledBank_.store(0, std::memory_order_relaxed);
        currentProgram_.store(0, std::memory_order_relaxed);
        {
            std::lock_guard<std::mutex> lk(boardMutex_);
            if (board_.rom.valid) {
                queueBundledPatchLocked(0, 0, true);
                publishSnapshotLocked();
            }
        }
        lastSavedBlock_ = capturePatchStateBlock();
        abSlots_.captureCurrentIntoActive(lastSavedBlock_);
    } else if (!abSlots_.isSlotValid(abSlots_.activeSlot())) {
        abSlots_.captureCurrentIntoActive(lastSavedBlock_);
    }
    undo_.reset(lastSavedBlock_);
    lastUndoStateHash_ = computeUndoStateHash();
    hasUndoStateHash_ = true;
    if (juce::MessageManager::getInstanceWithoutCreating() != nullptr)
        startTimerHz(5);
}

OpenNl3Processor::~OpenNl3Processor() {
    stopTimer();
    lastSession_.shutdown();
}

uint64_t OpenNl3Processor::computeUndoStateHash() const noexcept {
    auto mix = [](uint64_t h, uint64_t v) noexcept {
        h ^= v;
        return h * 1099511628211ULL;
    };
    auto mixFloat = [&](uint64_t h, float f) noexcept {
        uint32_t bits = 0;
        std::memcpy(&bits, &f, sizeof(bits));
        return mix(h, bits);
    };
    const auto uiSnap = snapPodBuf_.read();
    uint64_t h = 14695981039346656037ULL;
    h = mixFloat(h, uiSnap.masterLevel);
    h = mixFloat(h, uiSnap.arpRate);
    h = mixFloat(h, uiSnap.glideRate);
    h = mixFloat(h, uiSnap.unisonAmt);
    h = mix(h, static_cast<uint64_t>(activeBundledBank_.load(std::memory_order_relaxed) + 1));
    h = mix(h, static_cast<uint64_t>(currentBank_.load(std::memory_order_relaxed)));
    h = mix(h, static_cast<uint64_t>(currentProgram_.load(std::memory_order_relaxed)));
    h = mix(h, static_cast<uint64_t>(activeSlot_.load(std::memory_order_relaxed)));
    for (const auto* raw : allParamRaws_)
        h = mixFloat(h, raw->load(std::memory_order_relaxed));
    return h;
}

void OpenNl3Processor::timerCallback() {
    if (hostProgramNotifyPending_.exchange(false, std::memory_order_relaxed)) {
        updateHostDisplay(ChangeDetails().withProgramChanged(true));
        lastSession_.markDirty();
    }
    const uint64_t h = computeUndoStateHash();
    if (hasUndoStateHash_ && h == lastUndoStateHash_)
        return;
    lastUndoStateHash_ = h;
    hasUndoStateHash_ = true;
    undo_.pushSnapshot(capturePatchStateBlock(), "panel");
}

juce::AudioProcessorValueTreeState::ParameterLayout OpenNl3Processor::createParameterLayout() {
    juce::AudioProcessorValueTreeState::ParameterLayout layout;
    auto pctFmt = [](float v, int) { return juce::String(juce::roundToInt(v * 100.0f)) + "%"; };
    auto pctParse = [](const juce::String& s) {
        return s.trim().trimCharactersAtEnd("%").trim().getFloatValue() * 0.01f;
    };
    auto biPctFmt = [](float v, int) {
        const int p = juce::roundToInt(v * 100.0f);
        return (p > 0 ? "+" : "") + juce::String(p) + "%";
    };
    auto biPctParse = [](const juce::String& s) {
        return s.trim().trimCharactersAtEnd("%").trim().getFloatValue() * 0.01f;
    };

    auto perf = std::make_unique<juce::AudioProcessorParameterGroup>("perf", "Performance & Output", "|");
    perf->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("masterLevel", 1), "Master Level",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.001f), 0.90f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(pctFmt).withValueFromStringFunction(pctParse)));
    perf->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("arpRate", 1), "Arp Rate",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.001f), 0.38f,
        juce::AudioParameterFloatAttributes()
            .withStringFromValueFunction([](float v, int) {
                return juce::String(juce::roundToInt(30.0f + v * 210.0f)) + " BPM";
            })
            .withValueFromStringFunction([](const juce::String& s) {
                const float bpm = s.trim().upToFirstOccurrenceOf("B", false, true).trim().getFloatValue();
                return (bpm - 30.0f) / 210.0f;
            })));
    perf->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("glideRate", 1), "Glide Rate",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.001f), 0.16f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(pctFmt).withValueFromStringFunction(pctParse)));
    perf->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("unisonAmt", 1), "Unison Detune",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.001f), 0.25f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(pctFmt).withValueFromStringFunction(pctParse)));
    perf->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("pitchStick", 1), "Pitch Stick",
        juce::NormalisableRange<float>(-1.0f, 1.0f, 0.001f), 0.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(biPctFmt).withValueFromStringFunction(biPctParse)));
    perf->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("modWheel", 1), "Mod Wheel",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.001f), 0.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(pctFmt).withValueFromStringFunction(pctParse)));
    perf->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("aftertouch", 1), "Aftertouch",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.001f), 0.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(pctFmt).withValueFromStringFunction(pctParse)));
    perf->addChild(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID("activeSlot", 1), "Active Slot",
        juce::StringArray{ "Slot A", "Slot B", "Slot C", "Slot D" }, 0));
    layout.add(std::move(perf));

    auto synth = std::make_unique<juce::AudioProcessorParameterGroup>("synth", "Synthesis MIDI CC", "|");
    for (const auto& def : kSynthCcParams) {
        synth->addChild(std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID(def.id, 1), def.name, 0, 127, def.defVal,
            juce::AudioParameterIntAttributes()
                .withStringFromValueFunction([](int v, int) { return juce::String(v); })
                .withValueFromStringFunction([](const juce::String& s) { return s.trim().getIntValue(); })));
    }
    layout.add(std::move(synth));

    auto detAttrs = juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int) { return juce::String(v, 1) + " ct"; })
        .withValueFromStringFunction([](const juce::String& s) { return s.trim().getFloatValue(); });
    auto sprAttrs = juce::AudioParameterFloatAttributes()
        .withStringFromValueFunction([](float v, int) { return juce::String(juce::roundToInt(v)) + "%"; })
        .withValueFromStringFunction([](const juce::String& s) { return s.trim().trimCharactersAtEnd("%").trim().getFloatValue(); });
    auto uni = std::make_unique<juce::AudioProcessorParameterGroup>("unison", "Analog Unison", "|");
    uni->addChild(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID("openam_unison_on", 1), "Analog Unison", false));
    uni->addChild(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID("openam_unison_model", 1), "Analog Unison Model",
        juce::StringArray{ "Classic", "Analog 60%", "Analog Full" }, 1));
    uni->addChild(std::make_unique<juce::AudioParameterInt>(
        juce::ParameterID("openam_unison_voices", 1), "Analog Unison Voices", 2, 12, 4));
    uni->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("openam_unison_detune", 1), "Analog Unison Detune",
        juce::NormalisableRange<float>(0.0f, 50.0f, 0.1f), 14.0f, detAttrs));
    uni->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("openam_unison_spread", 1), "Analog Unison Spread",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.1f), 75.0f, sprAttrs));
    uni->addChild(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID("openam_unison_body", 1), "Analog Unison Body", true));
    uni->addChild(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID("openam_unison_vintage", 1), "Analog Unison Vintage", true));
    layout.add(std::move(uni));
    return layout;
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
    auto cfg = getRomConfigFile();
    if (cfg.existsAsFile()) {
        auto saved = cfg.loadFileAsString().trim();
        if (saved.isNotEmpty()) {
            juce::File f(saved);
            if (f.existsAsFile() && loadRomFromFile(f, false, false))
                return;
        }
    }

    std::string found = nl3::Nl3RomLoader::findDefaultRomPath();
    if (!found.empty()) {
        juce::File f(found);
        if (f.existsAsFile() && loadRomFromFile(f, false, false))
            return;
    }

    std::lock_guard<std::mutex> lk(boardMutex_);
    setToastLocked("Drop Lead 3 OS v1.20 ROM (.zip / .exe) or click Load ROM");
    publishSnapshotLocked();
}

bool OpenNl3Processor::loadRomFromFile(const juce::File& file, bool persistPath, bool applyActivePatch) {
    nl3::Nl3RomImage img;
    if (!nl3::Nl3RomLoader::loadFromFile(file.getFullPathName().toStdString(), img)) {
        std::lock_guard<std::mutex> lk(boardMutex_);
        setToastLocked(juce::String("ROM Error: ") + img.statusMessage);
        publishSnapshotLocked();
        return false;
    }

    std::string sha;
    uint32_t crc = 0;
    computeFileChecksums(file, sha, crc);

    std::lock_guard<std::mutex> lk(boardMutex_);
    if (!board_.loadRom(img)) {
        setToastLocked("Failed to mount ROM image");
        publishSnapshotLocked();
        return false;
    }

    const auto& initBanks = bundledBanks();
    std::for_each(initBanks.begin(), initBanks.end(), [this, bi = 0](const auto& b) mutable {
        if (b.data != nullptr && b.size > 0) {
            board_.installFlashProgramBank(bi,
                                           reinterpret_cast<const uint8_t*>(b.data),
                                           static_cast<size_t>(b.size));
        }
        ++bi;
    });
    midiOutBank_.fill(0);
    board_.setMasterLevel(masterLevel_);
    board_.setArpRate(arpRate_);
    board_.setGlideRate(glideRate_);
    board_.setUnisonAmt(unisonAmt_);
    board_.setPitchStick(0.0f);
    board_.setModWheel(0.0f);
    board_.setTurboMidi(extSettings_.rt.turboMidi);
    board_.setMulticoreEnabled(extSettings_.rt.multicoreEnabled);
    buttonHoldSamples_.fill(0);
    buttonPendingRelease_.fill(false);
    for (auto& a : btnDownAtomic_) a.store(false, std::memory_order_relaxed);

    const bool ok = board_.boot(8000);
    if (ok && applyActivePatch) {
        const int bundledIdx = activeBundledBank_.load(std::memory_order_relaxed);
        const int prog = std::clamp(currentProgram_.load(std::memory_order_relaxed), 0, 127);
        if (bundledIdx >= 0)
            queueBundledPatchLocked(bundledIdx, prog, true);
        if (bundledIdx < 0) {
            const uint8_t ch = static_cast<uint8_t>(activeSlot_.load(std::memory_order_relaxed) & 0x03);
            const int bank = std::clamp(currentBank_.load(std::memory_order_relaxed), 0, 7);
            const uint8_t sel[5] = {
                static_cast<uint8_t>(0xB0u | ch), 32u, static_cast<uint8_t>(bank),
                static_cast<uint8_t>(0xC0u | ch), static_cast<uint8_t>(prog)
            };
            board_.pushMidiMessage(sel, sizeof(sel));
            board_.drainMidiIn(80, 100);
        }
    }

    loadedRomPath_ = file.getFullPathName();
    loadedRomName_ = file.getFileName();
    loadedRomSha256_ = sha;
    loadedRomCrc32_ = crc;
    if (persistPath)
        saveRomPathConfig(loadedRomPath_);

    setToastLocked(ok ? ("Booted Lead 3 " + juce::String(board_.captureSnapshot().romVersion) + " (MC68331 + 6x DSP56362)")
                      : "ROM loaded (boot incomplete)");
    publishSnapshotLocked();
    return ok;
}

void OpenNl3Processor::syncSynthCcParamsFromFrameLocked(const uint8_t* src, bool syncParams) {
    if (src == nullptr)
        return;
    // The payload packs 7 bits per byte after a 16-bit version, so value f spans bytes 43 + f and 44 + f.
    // The next block sends a locked parameter's value to the firmware.
    for (size_t i = 0; i < kSynthCcParams.size(); ++i) {
        const uint8_t* bytes = src + 43 + kSynthCcParams[i].programField;
        const int value = ((bytes[0] & 0x1F) << 2) | ((bytes[1] >> 5) & 0x03);
        lastSynthCcVal_[i].store(value, std::memory_order_relaxed);
        if (syncParams && !MidiCcMapping::isLockedEntry(synthCcEntries_[i])) {
            setParamSynced(apvts_, kSynthCcParams[i].id, static_cast<float>(value));
            synthCcSentMask_.fetch_and(~(1u << static_cast<uint32_t>(i)), std::memory_order_relaxed);
        }
    }
}

bool OpenNl3Processor::queueBundledPatchLocked(int bankIdx, int slot, bool drain, bool syncParams) {
    const auto& banks = bundledBanks();
    if (!board_.rom.valid || bankIdx < 0 || bankIdx >= static_cast<int>(banks.size()) || slot < 0)
        return false;
    const uint8_t* src = bundledPatchFrame(banks[static_cast<size_t>(bankIdx)], static_cast<size_t>(slot));
    if (src == nullptr)
        return false;
    const bool inFlash = board_.booted && board_.matchesFlashProgramSyx(bankIdx, slot, src);
    if (inFlash) {
        currentBank_.store(bankIdx, std::memory_order_relaxed);
        const uint8_t ch = static_cast<uint8_t>(activeSlot_.load(std::memory_order_relaxed) & 0x03);
        midiOutBank_[ch] = static_cast<uint8_t>(bankIdx);
        const uint8_t sel[5] = {
            static_cast<uint8_t>(0xB0u | ch), 32u, static_cast<uint8_t>(bankIdx),
            static_cast<uint8_t>(0xC0u | ch), static_cast<uint8_t>(slot & 0x7F)
        };
        board_.pushMidiMessage(sel, sizeof(sel));
        if (drain)
            board_.drainMidiIn(80, 120);
    }
    if (!inFlash)
        queueNl3FrameLocked(board_, src, drain);
    syncSynthCcParamsFromFrameLocked(src, syncParams);
    return true;
}

bool OpenNl3Processor::importSysexBytes(const uint8_t* data, size_t size, const juce::String& label) {
    if (data == nullptr || size < 4) {
        std::lock_guard<std::mutex> lk(boardMutex_);
        setToastLocked("Invalid SysEx file");
        publishSnapshotLocked();
        return false;
    }

    const bool isSmf = (size >= 14 && std::memcmp(data, "MThd", 4) == 0);
    const auto frames = extractNl3SyxFrames(data, size);

    std::lock_guard<std::mutex> lk(boardMutex_);
    flushCommandsLocked();
    if (!board_.rom.valid) {
        setToastLocked("Load Lead 3 ROM before importing .syx");
        publishSnapshotLocked();
        return false;
    }

    if (isSmf && frames.empty()) {
        setToastLocked("No NL3 SysEx found in MIDI file");
        publishSnapshotLocked();
        return false;
    }

    if (frames.size() == 1) {
        queueNl3FrameLocked(board_, frames[0].data(), false);
        setToastLocked("Streaming SysEx: " + label + " (" + juce::String(kNl3SyxFrameSize) + " bytes)");
    } else if (isSmf) {
        for (const auto& f : frames)
            board_.pushMidiMessage(f.data(), f.size());
        setToastLocked("Streaming MIDI SysEx: " + label + " (" + juce::String(static_cast<int>(frames.size())) + " patches)");
    } else {
        board_.pushMidiMessage(data, size);
        setToastLocked("Streaming SysEx: " + label + " (" + juce::String(size) + " bytes)");
    }
    if (!frames.empty()) {
        activeBundledBank_.store(-1, std::memory_order_relaxed);
        syncSynthCcParamsFromFrameLocked(frames.back().data(), true);
    } else {
        resetSynthCcTrackingToApvtsLocked();
    }
    publishSnapshotLocked();
    lastSession_.markDirty();
    return true;
}

bool OpenNl3Processor::importSysexFromFile(const juce::File& file) {
    juce::MemoryBlock mb;
    if (!file.loadFileAsData(mb))
        return importSysexBytes(nullptr, 0, file.getFileName());
    return importSysexBytes(static_cast<const uint8_t*>(mb.getData()), mb.getSize(), file.getFileName());
}

bool OpenNl3Processor::exportSysexDump(const juce::File& file) {
    std::lock_guard<std::mutex> lk(boardMutex_);
    flushCommandsLocked();
    std::vector<uint8_t> syx;
    if (board_.rom.valid && board_.booted) {
        board_.drainMidiIn(100, 160);
        uint8_t outByte = 0;
        while (board_.popMidiOutByte(outByte)) {}
        const uint8_t slot = static_cast<uint8_t>(activeSlot_.load(std::memory_order_relaxed) & 0x03);
        const uint8_t req[8] = { 0xF0u, 0x33u, 0x7Fu, 0x09u, 0x30u, slot, 0x00u, 0xF7u };
        board_.pushMidiMessage(req, sizeof(req));
        board_.drainMidiIn(60, 80);
        std::vector<uint8_t> rawOut;
        rawOut.reserve(kNl3SyxFrameSize + 16);
        while (board_.popMidiOutByte(outByte))
            rawOut.push_back(outByte);
        const auto frames = extractNl3SyxFrames(rawOut.data(), rawOut.size());
        if (!frames.empty())
            syx.assign(frames.back().begin(), frames.back().end());
    }
    if (syx.empty()) {
        const int bundledIdx = activeBundledBank_.load(std::memory_order_relaxed);
        const int prog = std::clamp(currentProgram_.load(std::memory_order_relaxed), 0, 127);
        const auto& banks = bundledBanks();
        if (bundledIdx >= 0 && bundledIdx < static_cast<int>(banks.size())) {
            if (const uint8_t* src = bundledPatchFrame(banks[static_cast<size_t>(bundledIdx)], static_cast<size_t>(prog)))
                syx.assign(src, src + kNl3SyxFrameSize);
        }
    }
    if (syx.empty()) {
        syx.assign(kNl3SyxFrameSize, 0x00u);
        syx[0] = 0xF0u;
        syx[1] = 0x33u;
        syx[2] = static_cast<uint8_t>(activeSlot_.load(std::memory_order_relaxed) & 0x0Fu);
        syx[3] = 0x09u;
        syx[4] = 0x20u;
        syx[5] = 0x04u;
        syx[6] = 0x00u;
        syx[kNl3SyxFrameSize - 1] = 0xF7u;
    }
    const bool ok = file.replaceWithData(syx.data(), syx.size());
    setToastLocked(ok ? ("Exported SysEx: " + file.getFileName()) : "SysEx export failed");
    publishSnapshotLocked();
    return ok;
}

bool OpenNl3Processor::exportFlashBackup(const juce::File& file) {
    std::vector<uint8_t> flashData;
    {
        std::lock_guard<std::mutex> lk(boardMutex_);
        flashData = board_.getUserFlash();
    }
    return file.replaceWithData(flashData.data(), flashData.size());
}

bool OpenNl3Processor::importFlashBackup(const juce::File& file) {
    juce::MemoryBlock mb;
    if (!file.loadFileAsData(mb) || mb.getSize() < 1024) return false;
    std::vector<uint8_t> vec(mb.getSize());
    std::memcpy(vec.data(), mb.getData(), mb.getSize());
    {
        std::lock_guard<std::mutex> lk(boardMutex_);
        board_.setUserFlash(vec);
        if (board_.rom.valid) {
            board_.reset(false);
            board_.boot(6000);
        }
        publishSnapshotLocked();
    }
    lastSession_.markDirty();
    return true;
}

suite::HardwareRomInfo OpenNl3Processor::buildHardwareRomInfo() const {
    std::lock_guard<std::mutex> lk(boardMutex_);
    suite::HardwareRomInfo info;
    info.isHardwareEmulator = true;
    info.expectedFiles = "Lead 3 OS v1.20 ROM (.zip / .exe / .bin)";
    info.loadedPath = loadedRomPath_;
    info.sha256 = juce::String(loadedRomSha256_);
    info.crc32Hex = board_.rom.valid ? juce::String::formatted("0x%08X", loadedRomCrc32_) : "";
    info.firmwareRevision = board_.rom.valid
        ? juce::String::formatted("OS v%d.%02d (6x DSP56362)", board_.rom.versionMajor, board_.rom.versionMinor)
        : "No ROM Loaded";
    info.dspTelemetry = juce::String::formatted(
        "MC68331 @ 25.17 MHz + 6x DSP56362 | Load %.1f%%", lastCpuPct_);
    return info;
}

void OpenNl3Processor::prepareToPlay(double sampleRate, int samplesPerBlock) {
    int latency = 0;
    {
        std::lock_guard<std::mutex> lk(boardMutex_);
        hostSampleRate_ = (sampleRate > 0.0) ? sampleRate : 48000.0;
        monoScratchR_.assign(static_cast<size_t>(std::max(16384, samplesPerBlock)), 0.0f);
        board_.setHostSampleRate(hostSampleRate_);
        analogUnison_.prepare(hostSampleRate_);
        safetyLimiter_.prepare(hostSampleRate_);
        const auto mode = suite::SafetyLimiter::effectiveMode(extSettings_.rt.limiterMode, extSettings_.rt.zeroLatencyMode);
        safetyLimiter_.setMode(mode);
        latency = suite::SafetyLimiter::latencyForMode(mode);
        postFx_.prepare(hostSampleRate_);
        midiOutFramer_.reset();
        midiClockPhase_ = 0.0;
        hostWasPlaying_ = false;
        publishSnapshotLocked();
    }
    deferredMidi_.ensureSize(4096);
    setLatencySamples(latency);
}

void OpenNl3Processor::releaseResources() {
    std::lock_guard<std::mutex> lk(boardMutex_);
    analogUnison_.reset();
    safetyLimiter_.reset();
    postFx_.reset();
}

void OpenNl3Processor::releaseTrackedNotesLocked(int channelOrNegAll) {
    // Lead 3 OS v1.20 ignores CC 123 (All Notes Off) alone, so explicitly emit
    // Note Off + Sustain Off for every tracked active note.
    const int chStart = (channelOrNegAll >= 0 && channelOrNegAll < 16) ? channelOrNegAll : 0;
    const int chEnd   = (channelOrNegAll >= 0 && channelOrNegAll < 16) ? (channelOrNegAll + 1) : 16;
    for (int ch = chStart; ch < chEnd; ++ch) {
        uint64_t lo = activeNotesChLo_[size_t(ch)];
        uint64_t hi = activeNotesChHi_[size_t(ch)];
        if (lo || hi) {
            const uint8_t susOff[3] = { static_cast<uint8_t>(0xB0u | ch), 64u, 0u };
            board_.pushMidiMessage(susOff, 3);
            for (int n = 0; lo != 0 && n < 64; ++n, lo >>= 1) {
                if (lo & 1ULL) {
                    const uint8_t noff[3] = { static_cast<uint8_t>(0x80u | ch), static_cast<uint8_t>(n), 0u };
                    board_.pushMidiMessage(noff, 3);
                }
            }
            for (int n = 0; hi != 0 && n < 64; ++n, hi >>= 1) {
                if (hi & 1ULL) {
                    const uint8_t noff[3] = { static_cast<uint8_t>(0x80u | ch), static_cast<uint8_t>(64 + n), 0u };
                    board_.pushMidiMessage(noff, 3);
                }
            }
        }
        activeNotesChLo_[size_t(ch)] = 0;
        activeNotesChHi_[size_t(ch)] = 0;
    }
    uint64_t anyLo = 0, anyHi = 0;
    for (int ch = 0; ch < 16; ++ch) {
        anyLo |= activeNotesChLo_[size_t(ch)];
        anyHi |= activeNotesChHi_[size_t(ch)];
    }
    for (int n = 0; n < 64; ++n) heldNotes_[size_t(n)] = ((anyLo >> n) & 1ULL) != 0;
    for (int n = 0; n < 64; ++n) heldNotes_[size_t(64 + n)] = ((anyHi >> n) & 1ULL) != 0;
}

void OpenNl3Processor::reset() {
    std::lock_guard<std::mutex> lk(boardMutex_);
    auditionDown_ = false;
    keyboardState.reset();
    releaseTrackedNotesLocked(-1);
    board_.setSustainPedal(false);
    for (uint8_t ch = 0; ch < 4; ++ch) {
        const uint8_t m0[3] = { static_cast<uint8_t>(0xB0u | ch), 64u, 0u };
        const uint8_t m1[3] = { static_cast<uint8_t>(0xB0u | ch), 123u, 0u };
        const uint8_t m2[3] = { static_cast<uint8_t>(0xB0u | ch), 120u, 0u };
        board_.pushMidiMessage(m0, 3);
        board_.pushMidiMessage(m1, 3);
        board_.pushMidiMessage(m2, 3);
    }
    analogUnison_.reset();
    safetyLimiter_.reset();
    postFx_.reset();
    midiOutFramer_.reset();
    publishSnapshotLocked();
}

bool OpenNl3Processor::isBusesLayoutSupported(const BusesLayout& layouts) const {
    if (layouts.getMainOutputChannelSet() != juce::AudioChannelSet::stereo())
        return false;
    if (layouts.outputBuses.size() > 1) {
        const auto& aux = layouts.outputBuses.getReference(1);
        if (!aux.isDisabled() && aux != juce::AudioChannelSet::stereo())
            return false;
    }
    return true;
}

int OpenNl3Processor::getCurrentProgram() {
    return currentProgram_.load(std::memory_order_relaxed);
}

void OpenNl3Processor::setCurrentProgram(int index) {
    const int bundledIdx = activeBundledBank_.load(std::memory_order_relaxed);
    if (bundledIdx >= 0 && bundledIdx < static_cast<int>(bundledBanks().size())) {
        const int prog = std::clamp(index, 0, 127);
        currentProgram_.store(prog, std::memory_order_relaxed);
        {
            std::lock_guard<std::mutex> lk(boardMutex_);
            flushCommandsLocked();
            if (board_.rom.valid)
                queueBundledPatchLocked(bundledIdx, prog, true);
            publishSnapshotLocked();
        }
        patchDirty_.store(false, std::memory_order_relaxed);
        updateHostDisplay(ChangeDetails().withProgramChanged(true));
        lastSession_.markDirty();
        return;
    }
    selectBankAndProgram(currentBank_.load(std::memory_order_relaxed), index);
}

const juce::String OpenNl3Processor::getProgramName(int index) {
    const int progIdx = std::clamp(index, 0, 127);
    const int bundledIdx = activeBundledBank_.load(std::memory_order_relaxed);
    const auto& banks = bundledBanks();
    if (bundledIdx >= 0 && bundledIdx < static_cast<int>(banks.size())) {
        if (const uint8_t* frame = bundledPatchFrame(banks[static_cast<size_t>(bundledIdx)], static_cast<size_t>(progIdx))) {
            const auto name = readNl3PatchName(frame);
            if (name.isNotEmpty())
                return name;
        }
    }
    const int bank = currentBank_.load(std::memory_order_relaxed) + 1;
    return juce::String::formatted("B%d-%03d", bank, progIdx + 1);
}

void OpenNl3Processor::changeProgramName(int, const juce::String&) {}

void OpenNl3Processor::selectBankAndProgram(int bank0to7, int prog0to127) {
    const int bank = std::clamp(bank0to7, 0, 7);
    const int prog = std::clamp(prog0to127, 0, 127);
    activeBundledBank_.store(-1, std::memory_order_relaxed);
    currentBank_.store(bank, std::memory_order_relaxed);
    currentProgram_.store(prog, std::memory_order_relaxed);
    PendingCmd c;
    c.type = PendingCmd::SelectProg;
    c.id = bank;
    c.iVal = prog;
    enqueueCmd(c);
    patchDirty_.store(false, std::memory_order_relaxed);
    updateHostDisplay(ChangeDetails().withProgramChanged(true));
    lastSession_.markDirty();
}

void OpenNl3Processor::selectSlot(int slot0to3) {
    const int slot = std::clamp(slot0to3, 0, 3);
    activeSlot_.store(slot, std::memory_order_relaxed);
    setParamSynced(apvts_, "activeSlot", static_cast<float>(slot));
    lastApvtsSlot_ = slot;
    PendingCmd c;
    c.type = PendingCmd::SelectSlot;
    c.id = slot;
    enqueueCmd(c);
    lastSession_.markDirty();
}

void OpenNl3Processor::copySlotToSlot(int srcSlot, int dstSlot) {
    // Hardware Lead 3 Slot Copy: select src, press Monitor(Copy), select dst, press Shift+Monitor(Paste)
    selectSlot(srcSlot);
    setPanelButton(nl3::hw::BTN_MONITOR, true);
    setPanelButton(nl3::hw::BTN_MONITOR, false);
    selectSlot(dstSlot);
    setPanelButton(nl3::hw::BTN_SHIFT, true);
    setPanelButton(nl3::hw::BTN_MONITOR, true);
    setPanelButton(nl3::hw::BTN_MONITOR, false);
    releaseShiftAfterCombo();
    std::lock_guard<std::mutex> lk(boardMutex_);
    setToastLocked(juce::String::formatted("Copied Slot %c -> Slot %c",
                                           'A' + std::clamp(srcSlot, 0, 3),
                                           'A' + std::clamp(dstSlot, 0, 3)));
    publishSnapshotLocked();
    lastSession_.markDirty();
}

void OpenNl3Processor::swapSlots(int slotA, int slotB) {
    // Toggle between slots & mark swap request cleanly
    copySlotToSlot(slotA, slotB);
    selectSlot(slotB);
}

void OpenNl3Processor::enqueueCmd(const PendingCmd& cmd) noexcept {
    (void)cmdFifo_.push(cmd);
}

void OpenNl3Processor::turnEncoder(int hwEncId, int steps) {
    PendingCmd c;
    c.type = PendingCmd::EncTurn;
    c.id = hwEncId;
    c.iVal = steps;
    enqueueCmd(c);
    patchDirty_.store(true, std::memory_order_relaxed);
    lastSession_.markDirty();
}

void OpenNl3Processor::turnDial(int steps) {
    PendingCmd c;
    c.type = PendingCmd::DialTurn;
    c.iVal = steps;
    enqueueCmd(c);
    lastSession_.markDirty();
}

void OpenNl3Processor::setPanelButton(int hwBtnId, bool pressed) {
    if (pressed && !btnDownAtomic_[static_cast<size_t>(nl3::hw::BTN_SHIFT)].load(std::memory_order_relaxed)) {
        int slot = -1;
        if (hwBtnId == nl3::hw::BTN_SLOT_A) slot = 0;
        else if (hwBtnId == nl3::hw::BTN_SLOT_B) slot = 1;
        else if (hwBtnId == nl3::hw::BTN_SLOT_C) slot = 2;
        else if (hwBtnId == nl3::hw::BTN_SLOT_D) slot = 3;
        if (slot >= 0) {
            activeSlot_.store(slot, std::memory_order_relaxed);
            lastApvtsSlot_ = slot;
            setParamSynced(apvts_, "activeSlot", static_cast<float>(slot));
            lastSession_.markDirty();
        }
    }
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
    const float v = std::clamp(normMinus1To1, -1.0f, 1.0f);
    setParamSynced(apvts_, "pitchStick", v);
    PendingCmd c;
    c.type = PendingCmd::PitchStick;
    c.fVal = v;
    enqueueCmd(c);
}

void OpenNl3Processor::setModWheel(float norm0To1) {
    const float v = std::clamp(norm0To1, 0.0f, 1.0f);
    setParamSynced(apvts_, "modWheel", v);
    PendingCmd c;
    c.type = PendingCmd::ModWheel;
    c.fVal = v;
    enqueueCmd(c);
}

void OpenNl3Processor::setMasterLevel(float norm0To1) {
    const float v = std::clamp(norm0To1, 0.0f, 1.0f);
    setParamSynced(apvts_, "masterLevel", v);
    PendingCmd c;
    c.type = PendingCmd::MasterLevel;
    c.fVal = v;
    enqueueCmd(c);
    lastSession_.markDirty();
}

void OpenNl3Processor::setArpRate(float norm0To1) {
    const float v = std::clamp(norm0To1, 0.0f, 1.0f);
    setParamSynced(apvts_, "arpRate", v);
    PendingCmd c;
    c.type = PendingCmd::ArpRate;
    c.fVal = v;
    enqueueCmd(c);
    patchDirty_.store(true, std::memory_order_relaxed);
    lastSession_.markDirty();
}

void OpenNl3Processor::setGlideRate(float norm0To1) {
    const float v = std::clamp(norm0To1, 0.0f, 1.0f);
    setParamSynced(apvts_, "glideRate", v);
    PendingCmd c;
    c.type = PendingCmd::GlideRate;
    c.fVal = v;
    enqueueCmd(c);
    patchDirty_.store(true, std::memory_order_relaxed);
    lastSession_.markDirty();
}

void OpenNl3Processor::setUnisonAmt(float norm0To1) {
    const float v = std::clamp(norm0To1, 0.0f, 1.0f);
    setParamSynced(apvts_, "unisonAmt", v);
    PendingCmd c;
    c.type = PendingCmd::UnisonAmt;
    c.fVal = v;
    enqueueCmd(c);
    patchDirty_.store(true, std::memory_order_relaxed);
    lastSession_.markDirty();
}

void OpenNl3Processor::setAftertouch(float norm0To1) {
    const float v = std::clamp(norm0To1, 0.0f, 1.0f);
    setParamSynced(apvts_, "aftertouch", v);
    PendingCmd c;
    c.type = PendingCmd::Aftertouch;
    c.fVal = v;
    enqueueCmd(c);
}

void OpenNl3Processor::uiBeginParamGesture(const juce::String& id) {
    if (auto* p = apvts_.getParameter(id)) p->beginChangeGesture();
}

void OpenNl3Processor::uiEndParamGesture(const juce::String& id) {
    if (auto* p = apvts_.getParameter(id)) p->endChangeGesture();
}

void OpenNl3Processor::triggerInitSound(bool fmInit) {
    activeBundledBank_.store(-1, std::memory_order_relaxed);
    PendingCmd c;
    c.type = PendingCmd::InitSound;
    c.iVal = fmInit ? 1 : 0;
    enqueueCmd(c);
    patchDirty_.store(false, std::memory_order_relaxed);
    lastSession_.markDirty();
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
    static constexpr int kNotes[5] = { 48, 55, 58, 62, 67 };
    auditionDown_ = down;
    for (int n : kNotes)
        sendVirtualNote(n, down, 102);
}

void OpenNl3Processor::sendAllNotesOff() {
    auditionDown_ = false;
    keyboardState.reset();
    midiCc_.clearPerformance();
    PendingCmd c;
    c.type = PendingCmd::Panic;
    enqueueCmd(c);
}

void OpenNl3Processor::trackMidiMessage(const uint8_t* data, int len) {
    if (len < 2) return;
    const uint8_t status = data[0] & 0xF0u;
    const uint8_t ch = data[0] & 0x0Fu;
    if (status == 0x90u && len >= 3) {
        const uint8_t n = data[1] & 0x7Fu;
        const bool on = (data[2] > 0);
        heldNotes_[n] = on;
        if (n < 64) { if (on) activeNotesChLo_[ch] |= (1ULL << n); else activeNotesChLo_[ch] &= ~(1ULL << n); }
        else { if (on) activeNotesChHi_[ch] |= (1ULL << (n - 64)); else activeNotesChHi_[ch] &= ~(1ULL << (n - 64)); }
    } else if (status == 0x80u && len >= 2) {
        const uint8_t n = data[1] & 0x7Fu;
        heldNotes_[n] = false;
        if (n < 64) activeNotesChLo_[ch] &= ~(1ULL << n);
        else activeNotesChHi_[ch] &= ~(1ULL << (n - 64));
    } else if (status == 0xB0u && len >= 3) {
        // Incoming MIDI controllers stream into the MC68331 UART; leave front-panel QSPI ADCs untouched
        // so external CC 1, Pitch Bend, and Aftertouch are not summed with physical wheel/stick ADCs.
        if (data[1] == 1) {
            modWheel_ = float(data[2]) / 127.0f;
        } else if (data[1] == 120 || data[1] == 123) {
            heldNotes_.fill(false);
        } else if (data[1] == 121) {
            pitchStick_ = 0.0f;
            modWheel_ = 0.0f;
            board_.setPitchStick(0.0f);
            board_.setModWheel(0.0f);
            board_.setAftertouch(0.0f);
            board_.setSustainPedal(false);
            midiCc_.clearPerformance();
        }
    } else if (status == 0xE0u && len >= 3) {
        const int val14 = int(data[1] & 0x7Fu) | (int(data[2] & 0x7Fu) << 7);
        pitchStick_ = float(val14 - 8192) / 8192.0f;
    }
}

void OpenNl3Processor::flushCommandsLocked() {
    PendingCmd c;
    while (cmdFifo_.pop(c)) {
        switch (c.type) {
            case PendingCmd::EncTurn:
                board_.turnEncoder(c.id, c.iVal);
                break;
            case PendingCmd::DialTurn:
                board_.turnDial(c.iVal);
                break;
            case PendingCmd::BtnSet: {
                if (c.id < 0 || c.id >= 80) break;
                const auto idx = static_cast<size_t>(c.id);
                if (c.iVal != 0) {
                    board_.setButton(c.id, true);
                    btnDownAtomic_[idx].store(true, std::memory_order_relaxed);
                    buttonPendingRelease_[idx] = false;
                    buttonHoldSamples_[idx] = std::max(256, static_cast<int>(hostSampleRate_ * 0.030));
                    break;
                }
                if (buttonHoldSamples_[idx] > 0) {
                    buttonPendingRelease_[idx] = true;
                    break;
                }
                board_.setButton(c.id, false);
                btnDownAtomic_[idx].store(false, std::memory_order_relaxed);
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
                resetSynthCcTrackingToApvtsLocked();
                setToastLocked(c.iVal ? "Initialized FM Sound (Shift + Synth)"
                                      : "Initialized Sawtooth Patch (Shift + Sound)");
                break;
            case PendingCmd::SelectProg: {
                const uint8_t ch = static_cast<uint8_t>(activeSlot_.load(std::memory_order_relaxed) & 0x03);
                const uint8_t bankLsb[3] = { static_cast<uint8_t>(0xB0u | ch), 32u, static_cast<uint8_t>(c.id & 0x07) };
                const uint8_t pc[2]      = { static_cast<uint8_t>(0xC0u | ch), static_cast<uint8_t>(c.iVal & 0x7F) };
                board_.pushMidiMessage(bankLsb, 3);
                board_.pushMidiMessage(pc, 2);
                resetSynthCcTrackingToApvtsLocked();
                break;
            }
            case PendingCmd::SelectSlot: {
                const int btn = slotButtonForIndex(c.id);
                board_.setButton(btn, true);
                btnDownAtomic_[static_cast<size_t>(btn)].store(true, std::memory_order_relaxed);
                buttonHoldSamples_[static_cast<size_t>(btn)] = std::max(256, static_cast<int>(hostSampleRate_ * 0.030));
                buttonPendingRelease_[static_cast<size_t>(btn)] = true;
                break;
            }
            case PendingCmd::Panic: {
                releaseTrackedNotesLocked(-1);
                pitchStick_ = 0.0f;
                board_.setPitchStick(0.0f);
                board_.setSustainPedal(false);
                for (uint8_t ch = 0; ch < 4; ++ch) {
                    const uint8_t m1[3] = { static_cast<uint8_t>(0xB0u | ch), 123u, 0u };
                    const uint8_t m2[3] = { static_cast<uint8_t>(0xB0u | ch), 120u, 0u };
                    board_.pushMidiMessage(m1, 3);
                    board_.pushMidiMessage(m2, 3);
                }
                analogUnison_.reset();
                safetyLimiter_.reset();
                postFx_.reset();
                setToastLocked("All Notes Off (MIDI Panic)");
                break;
            }
        }
    }
}

void OpenNl3Processor::syncApvtsToBoardLocked() {
    const float ml = MidiCcMapping::valueForEntry(ccMaster_);
    const float ar = MidiCcMapping::valueForEntry(ccArp_);
    const float gl = MidiCcMapping::valueForEntry(ccGlide_);
    const float un = MidiCcMapping::valueForEntry(ccUnison_);
    const float ps = MidiCcMapping::valueForEntry(ccPitch_);
    const float mw = MidiCcMapping::valueForEntry(ccMod_);
    const float at = MidiCcMapping::valueForEntry(ccAt_);
    const int sl = std::clamp(static_cast<int>(std::lround(MidiCcMapping::valueForEntry(ccSlot_))), 0, 3);

    if (std::abs(ml - lastApvtsMaster_) > 1e-4f) {
        masterLevel_ = ml; lastApvtsMaster_ = ml; board_.setMasterLevel(ml);
    }
    if (std::abs(ar - lastApvtsArp_) > 1e-4f) {
        arpRate_ = ar; lastApvtsArp_ = ar; board_.setArpRate(ar);
    }
    if (std::abs(gl - lastApvtsGlide_) > 1e-4f) {
        glideRate_ = gl; lastApvtsGlide_ = gl; board_.setGlideRate(gl);
    }
    if (std::abs(un - lastApvtsUnison_) > 1e-4f) {
        unisonAmt_ = un; lastApvtsUnison_ = un; board_.setUnisonAmt(un);
    }
    if (std::abs(ps - lastApvtsPitch_) > 1e-4f) {
        pitchStick_ = ps; lastApvtsPitch_ = ps; board_.setPitchStick(ps);
    }
    if (std::abs(mw - lastApvtsMod_) > 1e-4f) {
        modWheel_ = mw; lastApvtsMod_ = mw; board_.setModWheel(mw);
    }
    if (std::abs(at - lastApvtsAt_) > 1e-4f) {
        lastApvtsAt_ = at; board_.setAftertouch(at);
    }
    if (sl != lastApvtsSlot_) {
        lastApvtsSlot_ = sl;
        activeSlot_.store(sl, std::memory_order_relaxed);
        const int btn = slotButtonForIndex(sl);
        board_.setButton(btn, true);
        btnDownAtomic_[static_cast<size_t>(btn)].store(true, std::memory_order_relaxed);
        buttonHoldSamples_[static_cast<size_t>(btn)] = std::max(256, static_cast<int>(hostSampleRate_ * 0.030));
        buttonPendingRelease_[static_cast<size_t>(btn)] = true;
    }

    const uint8_t ch = static_cast<uint8_t>(activeSlot_.load(std::memory_order_relaxed) & 0x03);
    for (size_t i = 0; i < kSynthCcParams.size(); ++i) {
        const int v = std::clamp(static_cast<int>(std::lround(MidiCcMapping::valueForEntry(synthCcEntries_[i]))), 0, 127);
        if (v != lastSynthCcVal_[i].load(std::memory_order_relaxed)) {
            lastSynthCcVal_[i].store(v, std::memory_order_relaxed);
            synthCcSentMask_.fetch_or(1u << static_cast<uint32_t>(i), std::memory_order_relaxed);
            const uint8_t ccMsg[3] = { static_cast<uint8_t>(0xB0u | ch),
                                       static_cast<uint8_t>(kSynthCcParams[i].cc),
                                       static_cast<uint8_t>(v) };
            board_.pushMidiMessage(ccMsg, 3);
            patchDirty_.store(true, std::memory_order_relaxed);
        }
    }
}

uint32_t OpenNl3Processor::currentSynthCcEditMaskLocked() const noexcept {
    uint32_t mask = synthCcSentMask_.load(std::memory_order_relaxed);
    size_t i = 0;
    while (i < kSynthCcParams.size()) {
        const int v = std::clamp(static_cast<int>(std::lround(MidiCcMapping::valueForEntry(synthCcEntries_[i]))), 0, 127);
        if (v != lastSynthCcVal_[i].load(std::memory_order_relaxed))
            mask |= (1u << static_cast<uint32_t>(i));
        ++i;
    }
    return mask;
}

void OpenNl3Processor::resetSynthCcTrackingToApvtsLocked() noexcept {
    synthCcSentMask_.store(0u, std::memory_order_relaxed);
    size_t i = 0;
    while (i < kSynthCcParams.size()) {
        if (!MidiCcMapping::isLockedEntry(synthCcEntries_[i])) {
            const int curVal = std::clamp(static_cast<int>(std::lround(MidiCcMapping::valueForEntry(synthCcEntries_[i]))), 0, 127);
            lastSynthCcVal_[i].store(curVal, std::memory_order_relaxed);
        }
        ++i;
    }
}

void OpenNl3Processor::syncBoardToApvtsLocked() {
    setParamSynced(apvts_, "masterLevel", masterLevel_);
    setParamSynced(apvts_, "arpRate", arpRate_);
    setParamSynced(apvts_, "glideRate", glideRate_);
    setParamSynced(apvts_, "unisonAmt", unisonAmt_);
    setParamSynced(apvts_, "pitchStick", pitchStick_);
    setParamSynced(apvts_, "modWheel", modWheel_);
    setParamSynced(apvts_, "activeSlot", static_cast<float>(activeSlot_.load(std::memory_order_relaxed)));

    lastApvtsMaster_ = masterLevel_;
    lastApvtsArp_    = arpRate_;
    lastApvtsGlide_  = glideRate_;
    lastApvtsUnison_ = unisonAmt_;
    lastApvtsPitch_  = pitchStick_;
    lastApvtsMod_    = modWheel_;
    lastApvtsSlot_   = activeSlot_.load(std::memory_order_relaxed);

    for (size_t i = 0; i < kSynthCcParams.size(); ++i) {
        const int curVal = std::clamp(
            static_cast<int>(std::lround(MidiCcMapping::valueForEntry(synthCcEntries_[i]))), 0, 127);
        lastSynthCcVal_[i].store(curVal, std::memory_order_relaxed);
    }
}

double OpenNl3Processor::updateMidiClockTransportLocked(double bpm, bool playing) {
    if (playing && !hostWasPlaying_) {
        board_.pushMidiByte(0xFA);
        midiClockPhase_ = 0.0;
    } else if (!playing && hostWasPlaying_) {
        board_.pushMidiByte(0xFC);
    }
    hostWasPlaying_ = playing;
    if (!playing) return 0.0;

    const double safeSr = (hostSampleRate_ > 0.0 && std::isfinite(hostSampleRate_)) ? hostSampleRate_ : 48000.0;
    const double safeBpm = std::clamp(std::isfinite(bpm) ? bpm : 120.0, 20.0, 300.0);
    return (safeBpm * 24.0) / (60.0 * safeSr);
}

// A host bypass drops MIDI and its note-offs. The first bypassed block queues a release of every tracked note and the pedal.
void OpenNl3Processor::processBlockBypassed(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) {
    std::unique_lock<std::mutex> lk(boardMutex_, std::try_to_lock);
    if (!bypassed_ && lk.owns_lock()) {
        deferredMidi_.clear();
        releaseTrackedNotesLocked(-1);
        board_.setSustainPedal(false);
        bypassed_ = true;
    }
    buffer.clear();
}

void OpenNl3Processor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) {
    juce::ScopedNoDenormals noDenormals;
    bypassed_ = false;
    const auto t0 = std::chrono::steady_clock::now();

    const int numSamples = buffer.getNumSamples();
    const int totalBufCh = buffer.getNumChannels();
    if (totalBufCh <= 0 || numSamples <= 0) {
        for (const auto metadata : midiMessages) deferredMidi_.addEvent(metadata.data, metadata.numBytes, 0);
        buffer.clear();
        return;
    }

    // Bounds-check bus pointers directly against buffer.getNumChannels() so 1-ch buffers never read OOB.
    const int bus0Ch = getChannelCountOfBus(false, 0);
    const int mainCh = std::min(totalBufCh, std::max(1, bus0Ch));
    const bool isStereoMain = (mainCh > 1);
    float* outL = buffer.getWritePointer(0);
    float* outR = isStereoMain ? buffer.getWritePointer(1) : nullptr;
    const bool useMonoScratch = (!isStereoMain && numSamples <= static_cast<int>(monoScratchR_.size()));
    if (useMonoScratch)
        outR = monoScratchR_.data();

    float* auxL = nullptr;
    float* auxR = nullptr;
    const int bus1Ch = (getBusCount(false) > 1) ? getChannelCountOfBus(false, 1) : 0;
    if (getBusCount(false) > 1 && getBus(false, 1)->isEnabled() && bus1Ch >= 2 && bus0Ch + 2 <= totalBufCh) {
        auxL = buffer.getWritePointer(bus0Ch);
        auxR = buffer.getWritePointer(bus0Ch + 1);
    }

    keyboardState.processNextMidiBuffer(midiMessages, 0, numSamples, false);

    // Brief spin-retry absorbs transient message-thread state snapshots without dropping audio blocks.
    std::unique_lock<std::mutex> lk(boardMutex_, std::try_to_lock);
    for (int retry = 0; !lk.owns_lock() && retry < 8; ++retry) {
        for (int spin = 0; spin < 64; ++spin)
            rtSpinPause();
        if (lk.try_lock())
            break;
    }
    if (!lk.owns_lock()) {
        // A lost note-off leaves the note on, so the next block plays this MIDI.
        for (const auto metadata : midiMessages) deferredMidi_.addEvent(metadata.data, metadata.numBytes, 0);
        buffer.clear();
        return;
    }

    const auto rt = rtSettings_.read();
    board_.setTurboMidi(rt.turboMidi);
    board_.setMulticoreEnabled(rt.multicoreEnabled);

    flushCommandsLocked();
    syncApvtsToBoardLocked();

    double hostBpm = 120.0;
    bool hostPlaying = false;
    if (auto* ph = getPlayHead()) {
        if (const auto pos = ph->getPosition()) {
            if (const auto bpm = pos->getBpm()) hostBpm = *bpm;
            hostPlaying = pos->getIsPlaying();
        }
    }
    const double clocksPerSample = updateMidiClockTransportLocked(hostBpm, hostPlaying);

    auto handleIncomingMidi = [&](const juce::MidiMessage& msg) {
        const uint8_t* raw = msg.getRawData();
        const int sz = msg.getRawDataSize();
        if (sz <= 0) return;
        if (msg.isSysEx()) {
            if (isValidNl3PatchFrame(raw, static_cast<size_t>(sz))) {
                activeBundledBank_.store(-1, std::memory_order_relaxed);
                queueNl3FrameLocked(board_, raw, false);
                syncSynthCcParamsFromFrameLocked(raw, true);
                return;
            }
            board_.pushMidiMessage(raw, static_cast<size_t>(sz));
            return;
        }
        if (rt.midiChannelFilter > 0 && msg.getChannel() != rt.midiChannelFilter)
            return;

        if (msg.isController()) {
            const int cc = msg.getControllerNumber();
            const int val = msg.getControllerValue();
            if (cc == 120 || cc == 123) {
                releaseTrackedNotesLocked(std::clamp(msg.getChannel() - 1, 0, 15));
                board_.pushMidiMessage(raw, static_cast<size_t>(sz));
                if (cc == 120) {
                    analogUnison_.reset();
                    safetyLimiter_.reset();
                    postFx_.reset();
                }
                return;
            }
            if (cc == 121) {
                pitchStick_ = 0.0f;
                modWheel_ = 0.0f;
                board_.setPitchStick(0.0f);
                board_.setModWheel(0.0f);
                board_.setAftertouch(0.0f);
                board_.setSustainPedal(false);
                midiCc_.clearPerformance();
                board_.pushMidiMessage(raw, static_cast<size_t>(sz));
                return;
            }
            const bool allowBankCc = (cc != 0 && cc != 32) || midiCc_.isLearning() || midiCc_.hasMapping(cc);
            if (allowBankCc && midiCc_.applyCc(cc, val)) {
                syncApvtsToBoardLocked();
                return;
            }
            if (cc == 64 && rt.sustainInverted) {
                uint8_t inv[3] = { raw[0], 64u, static_cast<uint8_t>(127 - val) };
                board_.pushMidiMessage(inv, 3);
                return;
            }
            if (cc == 0 || cc == 32) {
                if (cc == 32) {
                    activeBundledBank_.store(-1, std::memory_order_relaxed);
                    currentBank_.store(val & 0x07, std::memory_order_relaxed);
                }
                board_.pushMidiMessage(raw, static_cast<size_t>(sz));
                return;
            }
            trackMidiMessage(raw, sz);
            board_.pushMidiMessage(raw, static_cast<size_t>(sz));
            return;
        }

        if (msg.isProgramChange()) {
            if (rt.ignoreProgramChange) return;
            const int pc = std::clamp(msg.getProgramChangeNumber(), 0, 127);
            currentProgram_.store(pc, std::memory_order_relaxed);
            midiCc_.clearPerformance();
            const int bundledIdx = activeBundledBank_.load(std::memory_order_relaxed);
            if (bundledIdx >= 0)
                queueBundledPatchLocked(bundledIdx, pc, false);
            else
                board_.pushMidiMessage(raw, static_cast<size_t>(sz));
            return;
        }

        if (msg.isNoteOn()) {
            const int note = suite::applyScaleLock(msg.getNoteNumber(), rt.scaleLockRoot,
                                                   static_cast<suite::ScaleLockType>(rt.scaleLockType));
            const uint8_t vel = static_cast<uint8_t>(suite::shapeVelocity127(msg.getVelocity(), rt.velocityCurve));
            uint8_t shaped[3] = { raw[0], static_cast<uint8_t>(note & 0x7F), vel };
            trackMidiMessage(shaped, 3);
            board_.pushMidiMessage(shaped, 3);
            return;
        }

        if (msg.isNoteOff()) {
            const int note = suite::applyScaleLock(msg.getNoteNumber(), rt.scaleLockRoot,
                                                   static_cast<suite::ScaleLockType>(rt.scaleLockType));
            uint8_t shaped[3] = { raw[0], static_cast<uint8_t>(note & 0x7F), raw[2] };
            trackMidiMessage(shaped, 3);
            board_.pushMidiMessage(shaped, 3);
            return;
        }

        if (msg.isChannelPressure()) {
            const uint8_t shaped = static_cast<uint8_t>(suite::shapeVelocity127(msg.getChannelPressureValue(), rt.aftertouchCurve));
            uint8_t atMsg[2] = { raw[0], shaped };
            trackMidiMessage(atMsg, 2);
            board_.pushMidiMessage(atMsg, 2);
            return;
        }

        trackMidiMessage(raw, sz);
        board_.pushMidiMessage(raw, static_cast<size_t>(sz));
    };

    auto renderSpan = [&](int start, int count) {
        if (count <= 0) return;
        if (outR != nullptr) {
            board_.processAudio4(outL + start, outR + start,
                                 auxL ? (auxL + start) : nullptr,
                                 auxR ? (auxR + start) : nullptr, count);
            return;
        }
        const int scratchCap = static_cast<int>(monoScratchR_.size());
        int pos = 0;
        while (pos < count) {
            const int chunk = scratchCap > 0 ? std::min(count - pos, scratchCap) : (count - pos);
            float* tmpR = scratchCap > 0 ? monoScratchR_.data() : (outL + start + pos);
            board_.processAudio4(outL + start + pos, tmpR,
                                 auxL ? (auxL + start + pos) : nullptr,
                                 auxR ? (auxR + start + pos) : nullptr, chunk);
            if (tmpR != outL + start + pos) {
                for (int i = 0; i < chunk; ++i)
                    outL[start + pos + i] = 0.5f * (outL[start + pos + i] + tmpR[i]);
            }
            pos += chunk;
        }
    };

    auto renderClockSpan = [&](int start, int end) {
        advanceMidiClockSpan(midiClockPhase_, clocksPerSample, start, end,
                             renderSpan, [&]() { board_.pushMidiByte(0xF8); });
    };

    for (const auto metadata : deferredMidi_) handleIncomingMidi(metadata.getMessage());
    deferredMidi_.clear();

    // Sample-accurate MIDI sub-block and 24-PPQN clock rendering across samplePosition boundaries
    int cursor = 0;
    for (const auto metadata : midiMessages) {
        const int evPos = std::clamp(metadata.samplePosition, cursor, numSamples);
        if (evPos > cursor) {
            renderClockSpan(cursor, evPos);
            cursor = evPos;
        }
        handleIncomingMidi(metadata.getMessage());
    }
    if (cursor < numSamples)
        renderClockSpan(cursor, numSamples);

    advanceButtonDwellLocked(numSamples);

    suite::AnalogUnisonEnsemble::Params uniP;
    uniP.enabled = MidiCcMapping::valueForEntry(ccUniOn_, unisonEnsOnRaw_) >= 0.5f;
    uniP.model = unisonEnsModelRaw_ != nullptr
        ? std::clamp(static_cast<int>(std::lround(MidiCcMapping::valueForEntry(ccUniModel_, unisonEnsModelRaw_))), 0, 2)
        : 1;
    uniP.voices = std::clamp(static_cast<int>(std::lround(MidiCcMapping::valueForEntry(ccUniVoices_, unisonEnsVoicesRaw_))), 2, 12);
    uniP.detuneCents = std::clamp(MidiCcMapping::valueForEntry(ccUniDetune_, unisonEnsDetuneRaw_), 0.0f, 50.0f);
    uniP.spread = std::clamp(MidiCcMapping::valueForEntry(ccUniSpread_, unisonEnsSpreadRaw_) * 0.01f, 0.0f, 1.0f);
    uniP.body = (unisonEnsBodyRaw_ == nullptr || MidiCcMapping::valueForEntry(ccUniBody_, unisonEnsBodyRaw_) >= 0.5f) ? 1.0f : 0.0f;
    uniP.vintage = (unisonEnsVintageRaw_ == nullptr || MidiCcMapping::valueForEntry(ccUniVintage_, unisonEnsVintageRaw_) >= 0.5f) ? 1.0f : 0.0f;

    // Analog Unison Ensemble + Optional studio Post-FX Rack
    if (outR != nullptr) {
        analogUnison_.process(outL, outR, numSamples, uniP);
        postFx_.process(outL, outR, numSamples, rt.postFx, hostBpm);
        if (useMonoScratch) {
            for (int i = 0; i < numSamples; ++i)
                outL[i] = 0.5f * (outL[i] + outR[i]);
        }
    } else {
        const int scratchCap = static_cast<int>(monoScratchR_.size());
        int pos = 0;
        while (pos < numSamples) {
            const int chunk = scratchCap > 0 ? std::min(numSamples - pos, scratchCap) : (numSamples - pos);
            float* tmpR = scratchCap > 0 ? monoScratchR_.data() : (outL + pos);
            if (tmpR != outL + pos)
                std::memcpy(tmpR, outL + pos, static_cast<size_t>(chunk) * sizeof(float));
            analogUnison_.process(outL + pos, tmpR, chunk, uniP);
            postFx_.process(outL + pos, tmpR, chunk, rt.postFx, hostBpm);
            if (tmpR != outL + pos) {
                for (int i = 0; i < chunk; ++i)
                    outL[pos + i] = 0.5f * (outL[pos + i] + tmpR[i]);
            }
            pos += chunk;
        }
    }

    // Master Volume + Safety Limiter (smooth gain + zero-alloc metering)
    safetyLimiter_.setMasterVolumeDb(rt.masterVolumeDb);
    safetyLimiter_.setMode(suite::SafetyLimiter::effectiveMode(rt.limiterMode, rt.zeroLatencyMode));
    safetyLimiter_.setCeilingDb(rt.limiterCeilingDb);
    safetyLimiter_.process(outL, isStereoMain ? outR : nullptr, numSamples, auxL, auxR);

    // Standalone metronome & WAV quick-recorder tap
    auto& bridge = suite::StandaloneAudioBridge::instance();
    bridge.mixMetronomeIfEnabled(outL, isStereoMain ? outR : nullptr, numSamples, hostSampleRate_);
    const float* tapPtrs[2] = { outL, isStereoMain ? outR : outL };
    bridge.tapAudioBlock(tapPtrs, 2, numSamples);

    // Zero-allocation streaming MIDI Out framing (fixes 100% SysEx drop bug!)
    midiMessages.clear();
    uint8_t outByte = 0;
    while (board_.popMidiOutByte(outByte))
        midiOutFramer_.pushByteToMidiBuffer(outByte, 0, midiMessages);

    const uint8_t activeCh = static_cast<uint8_t>(activeSlot_.load(std::memory_order_relaxed) & 0x03);
    for (const auto meta : midiMessages) {
        if (meta.numBytes == 3) {
            const uint8_t st = meta.data[0];
            if ((st & 0xF0u) != 0xB0u) continue;
            const uint8_t ch = st & 0x0Fu;
            const int ccNum = meta.data[1] & 0x7F;
            const int ccVal = meta.data[2] & 0x7F;
            if (ccNum == 32) {
                midiOutBank_[ch] = static_cast<uint8_t>(ccVal & 0x07);
                continue;
            }
            if (ch != activeCh) continue;
            size_t i = 0;
            while (i < kSynthCcParams.size()) {
                if (kSynthCcParams[i].cc == ccNum) {
                    lastSynthCcVal_[i].store(ccVal, std::memory_order_relaxed);
                    synthCcSentMask_.fetch_or(1u << static_cast<uint32_t>(i), std::memory_order_relaxed);
                    if (!MidiCcMapping::isLockedEntry(synthCcEntries_[i])) {
                        if (auto* p = apvts_.getParameter(kSynthCcParams[i].id)) {
                            const float norm = p->convertTo0to1(static_cast<float>(ccVal));
                            if (std::abs(p->getValue() - norm) > 1e-4f)
                                p->setValueNotifyingHost(norm);
                        }
                    }
                    break;
                }
                ++i;
            }
            continue;
        }
        if (meta.numBytes == 2) {
            const uint8_t st = meta.data[0];
            if ((st & 0xF0u) != 0xC0u || (st & 0x0Fu) != activeCh) continue;
            const int newBank = std::clamp(static_cast<int>(midiOutBank_[activeCh] & 0x07u), 0, 7);
            const int newProg = meta.data[1] & 0x7F;
            currentBank_.store(newBank, std::memory_order_relaxed);
            currentProgram_.store(newProg, std::memory_order_relaxed);
            const auto& banks = bundledBanks();
            const uint8_t* matchedFrame = nullptr;
            if (newBank < static_cast<int>(banks.size())) {
                const uint8_t* cand = bundledPatchFrame(banks[static_cast<size_t>(newBank)], static_cast<size_t>(newProg));
                if (cand != nullptr && board_.matchesFlashProgramSyx(newBank, newProg, cand))
                    matchedFrame = cand;
            }
            if (matchedFrame != nullptr) {
                activeBundledBank_.store(newBank, std::memory_order_relaxed);
                syncSynthCcParamsFromFrameLocked(matchedFrame, true);
            }
            if (matchedFrame == nullptr) {
                activeBundledBank_.store(-1, std::memory_order_relaxed);
                resetSynthCcTrackingToApvtsLocked();
            }
            patchDirty_.store(false, std::memory_order_relaxed);
            hostProgramNotifyPending_.store(true, std::memory_order_relaxed);
        }
    }

    if (toastFramesRemaining_ > 0) {
        toastFramesRemaining_ -= numSamples;
        if (toastFramesRemaining_ <= 0) {
            toastFramesRemaining_ = 0;
            statusToastBuf_[0] = '\0';
        }
    }

    const auto t1 = std::chrono::steady_clock::now();
    const double blockUs = (static_cast<double>(numSamples) / hostSampleRate_) * 1e6;
    const double spentUs = std::chrono::duration<double, std::micro>(t1 - t0).count();
    const float instantPct = (blockUs > 1.0) ? static_cast<float>(std::clamp(spentUs / blockUs * 100.0, 0.0, 100.0)) : 0.0f;
    lastCpuPct_ = 0.85f * lastCpuPct_ + 0.15f * instantPct;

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
        btnDownAtomic_[i].store(false, std::memory_order_relaxed);
        buttonPendingRelease_[i] = false;
    }
}

void OpenNl3Processor::setToastLocked(const juce::String& msg) {
    copyCString(statusToastBuf_, msg.toRawUTF8());
    toastFramesRemaining_ = static_cast<int>(hostSampleRate_ * 4.0);
}

void OpenNl3Processor::publishSnapshotLocked() {
    UiStatePod next;
    board_.captureSnapshotPod(next.hw);
    copyCString(next.romFilename, loadedRomName_.toRawUTF8());
    copyCString(next.statusToast, statusToastBuf_);
    next.masterLevel = masterLevel_;
    next.arpRate     = arpRate_;
    next.glideRate   = glideRate_;
    next.unisonAmt   = unisonAmt_;
    next.pitchStick  = pitchStick_;
    next.modWheel    = modWheel_;
    next.auditionOn  = auditionDown_;
    next.heldNotes   = heldNotes_;
    next.peakL       = std::max(next.hw.outputPeakL, safetyLimiter_.peakL());
    next.peakR       = std::max(next.hw.outputPeakR, safetyLimiter_.peakR());
    next.limiterGrDb = safetyLimiter_.gainReductionDb();
    next.clipped     = safetyLimiter_.clipped();
    next.cpuLoadPct  = lastCpuPct_;
    next.currentBank = currentBank_.load(std::memory_order_relaxed);
    next.currentProgram = currentProgram_.load(std::memory_order_relaxed);
    next.activeSlot  = activeSlot_.load(std::memory_order_relaxed);
    snapPodBuf_.publish(next);
}

OpenNl3Processor::UiState OpenNl3Processor::getUiState() const {
    const auto pod = snapPodBuf_.read();
    UiState out;
    out.hw.romLoaded      = pod.hw.romLoaded;
    out.hw.booted         = pod.hw.booted;
    out.hw.romVersion     = pod.hw.romVersion;
    out.hw.lcdRow0        = pod.hw.lcdRow0;
    out.hw.lcdRow1        = pod.hw.lcdRow1;
    out.hw.lcdRaw0        = pod.hw.lcdRaw0;
    out.hw.lcdRaw1        = pod.hw.lcdRaw1;
    out.hw.lcdCgram       = pod.hw.lcdCgram;
    out.hw.lcdCursorOn    = pod.hw.lcdCursorOn;
    out.hw.lcdBlinkOn     = pod.hw.lcdBlinkOn;
    out.hw.lcdCursorAddr  = pod.hw.lcdCursorAddr;
    out.hw.lcdContrast    = pod.hw.lcdContrast;
    out.hw.sevenSegRaw    = pod.hw.sevenSegRaw;
    out.hw.sevenSegChars  = pod.hw.sevenSegChars;
    out.hw.sevenSegDots   = pod.hw.sevenSegDots;
    out.hw.ledBytes       = pod.hw.ledBytes;
    out.hw.ledWords       = pod.hw.ledWords;
    out.hw.ledBlink       = pod.hw.ledBlink;
    out.hw.blinkPhase     = pod.hw.blinkPhase;
    out.hw.dacMeters      = pod.hw.dacMeters;
    out.hw.dspActivity    = pod.hw.dspActivity;
    out.hw.outputPeakL    = pod.hw.outputPeakL;
    out.hw.outputPeakR    = pod.hw.outputPeakR;
    out.hw.cpuPc          = pod.hw.cpuPc;
    out.hw.cpuInsns       = pod.hw.cpuInsns;
    out.hw.dspInsns       = pod.hw.dspInsns;
    out.hw.cpuIllegal     = pod.hw.cpuIllegal;
    out.hw.dspUnknown     = pod.hw.dspUnknown;
    out.hw.allDspsRunning = pod.hw.allDspsRunning;
    out.hw.midiRxCount    = pod.hw.midiRxCount;
    out.hw.midiTxCount    = pod.hw.midiTxCount;
    out.hw.scopeL         = pod.hw.scopeL;
    out.hw.scopeR         = pod.hw.scopeR;

    out.romFilename    = juce::String(pod.romFilename);
    out.statusToast    = juce::String(pod.statusToast);
    out.masterLevel    = pod.masterLevel;
    out.arpRate        = pod.arpRate;
    out.glideRate      = pod.glideRate;
    out.unisonAmt      = pod.unisonAmt;
    out.pitchStick     = pod.pitchStick;
    out.modWheel       = pod.modWheel;
    out.auditionOn     = pod.auditionOn;
    out.heldNotes      = pod.heldNotes;
    out.peakL          = pod.peakL;
    out.peakR          = pod.peakR;
    out.limiterGrDb    = pod.limiterGrDb;
    out.clipped        = pod.clipped;
    out.cpuLoadPct     = pod.cpuLoadPct;
    out.currentBank    = pod.currentBank;
    out.currentProgram = pod.currentProgram;
    out.activeSlot     = pod.activeSlot;
    return out;
}

bool OpenNl3Processor::isPanelButtonDown(int hwBtnId) const {
    if (hwBtnId < 0 || hwBtnId >= 80) return false;
    return btnDownAtomic_[static_cast<size_t>(hwBtnId)].load(std::memory_order_relaxed);
}

void OpenNl3Processor::getStateInformation(juce::MemoryBlock& destData) {
    juce::ValueTree state("OpenNL3State");
    std::vector<uint8_t> userFlash(nl3::Nl3Board::kFlashSize - 0x50000u, 0xFFu);
    std::vector<uint8_t> liveSram(nl3::Nl3Board::kSramSize, 0u);
    {
        std::lock_guard<std::mutex> lk(boardMutex_);
        state.setProperty("version", 3, nullptr);
        state.setProperty("synthCcMask", static_cast<int>(currentSynthCcEditMaskLocked()), nullptr);
        state.setProperty("romPath", loadedRomPath_, nullptr);
        state.setProperty("masterLevel", std::clamp(MidiCcMapping::valueForEntry(ccMaster_), 0.0f, 1.0f), nullptr);
        state.setProperty("arpRate", std::clamp(MidiCcMapping::valueForEntry(ccArp_), 0.0f, 1.0f), nullptr);
        state.setProperty("glideRate", std::clamp(MidiCcMapping::valueForEntry(ccGlide_), 0.0f, 1.0f), nullptr);
        state.setProperty("unisonAmt", std::clamp(MidiCcMapping::valueForEntry(ccUnison_), 0.0f, 1.0f), nullptr);
        const int bank = currentBank_.load(std::memory_order_relaxed);
        const int bundledIdx = activeBundledBank_.load(std::memory_order_relaxed);
        const auto& banks = bundledBanks();
        const juce::String activeBankId = (bundledIdx >= 0 && bundledIdx < static_cast<int>(banks.size()))
            ? juce::String(banks[static_cast<size_t>(bundledIdx)].id)
            : ("flash_bank_" + juce::String(bank + 1));
        const int savedSlot = std::clamp(static_cast<int>(std::lround(MidiCcMapping::valueForEntry(ccSlot_))), 0, 3);
        state.setProperty("program", currentProgram_.load(std::memory_order_relaxed), nullptr);
        state.setProperty("bank", bank, nullptr);
        state.setProperty("activeBankId", activeBankId, nullptr);
        state.setProperty("activeSlot", savedSlot, nullptr);
        state.setProperty("editorWidth", savedEditorW_.load(std::memory_order_relaxed), nullptr);
        state.setProperty("editorHeight", savedEditorH_.load(std::memory_order_relaxed), nullptr);
        board_.copyUserFlashTo(userFlash);
        board_.copySramTo(liveSram);
    }

    auto compressBytes = [](const std::vector<uint8_t>& src) {
        juce::MemoryOutputStream mos;
        {
            juce::GZIPCompressorOutputStream gz(mos, 5);
            if (!src.empty()) gz.write(src.data(), src.size());
        }
        return juce::var(mos.getData(), mos.getDataSize());
    };

    state.setProperty("userFlashGz", compressBytes(userFlash), nullptr);
    state.setProperty("sramGz", compressBytes(liveSram), nullptr);
    state.addChild(apvts_.copyState(), -1, nullptr);
    midiCc_.writeState(state);
    if (auto abXml = abSlots_.toXml())
        state.addChild(juce::ValueTree::fromXml(*abXml), -1, nullptr);
    if (auto extXml = extSettings_.toXml())
        state.addChild(juce::ValueTree::fromXml(*extXml), -1, nullptr);

    juce::MemoryOutputStream mos(destData, false);
    state.writeToStream(mos);
}

void OpenNl3Processor::setStateInformation(const void* data, int sizeInBytes) {
    if (lastSession_.shouldIgnoreIncomingState())
        return;
    if (data != nullptr && (sizeInBytes == static_cast<int>(kNl3SyxFrameSize)
                            || sizeInBytes == static_cast<int>(kNl3SyxFrameSize) + 1)
        && isValidNl3PatchFrame(static_cast<const uint8_t*>(data), kNl3SyxFrameSize)) {
        auto suppress = lastSession_.suppressMarkingDirty();
        const auto* bytes = static_cast<const uint8_t*>(data);
        std::lock_guard<std::mutex> lk(boardMutex_);
        flushCommandsLocked();
        if (board_.rom.valid && board_.booted) {
            releaseTrackedNotesLocked(-1);
            activeBundledBank_.store(-1, std::memory_order_relaxed);
            std::array<uint8_t, kNl3SyxFrameSize> cleanFrame{};
            std::memcpy(cleanFrame.data(), bytes, kNl3SyxFrameSize);
            const uint8_t extStack = cleanFrame[38];
            cleanFrame[38] = 0u;
            queueNl3FrameLocked(board_, cleanFrame.data(), true);
            syncSynthCcParamsFromFrameLocked(cleanFrame.data(), true);
            if (extStack >= 16u && extStack <= 24u) {
                // Native 261-byte Program SysEx only allocates 4 bits (0..15) for Chord_count, whereas OS v1.20
                // SRAM ($133F6C + 218 * slot) supports 1..24 stacked voices via ROM tables $12F7F2 and $127546.
                const uint32_t slot = static_cast<uint32_t>(activeSlot_.load(std::memory_order_relaxed) & 0x03);
                const uint8_t chordOnMsg[3] = { static_cast<uint8_t>(0xB0u | slot), 112u, 127u };
                board_.pushMidiMessage(chordOnMsg, 3);
                board_.drainMidiIn(20, 15);
                const uint32_t slotBase = 0x00133F6Cu + 218u * slot;
                const int32_t detScale = static_cast<int32_t>(board_.read8(0x00134580u + slot)) + 5;
                const uint32_t voiceGain = board_.read32(0x00127546u + 4u * (extStack - 1u));
                board_.write8(slotBase, extStack);
                uint32_t idx = 0;
                while (idx < 24u) {
                    board_.write8(slotBase + 1u + idx, 0u);
                    int16_t baseDet = 0;
                    if (idx < extStack)
                        baseDet = static_cast<int16_t>(board_.read16(0x0012F7F2u + 2u * idx));
                    const int16_t scaledDet = static_cast<int16_t>((static_cast<int32_t>(baseDet) * detScale) / 5);
                    board_.write16(slotBase + 0x4Au + 2u * idx, static_cast<uint16_t>(baseDet));
                    board_.write16(slotBase + 0x1Au + 2u * idx, static_cast<uint16_t>(scaledDet));
                    board_.write32(slotBase + 0x7Au + 4u * idx, (idx < extStack) ? voiceGain : 0u);
                    ++idx;
                }
            }
        }
        publishSnapshotLocked();
        return;
    }
    auto state = juce::ValueTree::readFromData(data, static_cast<size_t>(sizeInBytes));
    if (!state.isValid() || !state.hasType("OpenNL3State")) return;
    stateRestored_ = true;

    bool extRestored = false;
    int restoredLat = 0;
    {
        auto suppress = lastSession_.suppressMarkingDirty();

        const auto savedPath = state.getProperty("romPath").toString();
        if (savedPath.isNotEmpty() && savedPath != loadedRomPath_) {
            juce::File f(savedPath);
            if (f.existsAsFile())
                loadRomFromFile(f, false, false);
        }

        auto decompressProp = [&](const char* prop) -> std::vector<uint8_t> {
            std::vector<uint8_t> vec;
            if (const auto* mb = state.getProperty(prop).getBinaryData()) {
                juce::MemoryInputStream mis(mb->getData(), mb->getSize(), false);
                juce::GZIPDecompressorInputStream gz(mis);
                juce::MemoryBlock raw;
                gz.readIntoMemoryBlock(raw);
                if (raw.getSize() > 0) {
                    vec.resize(raw.getSize());
                    std::memcpy(vec.data(), raw.getData(), raw.getSize());
                }
            }
            return vec;
        };

        const auto flashVec = decompressProp("userFlashGz");
        const auto sramVec  = decompressProp("sramGz");

        std::lock_guard<std::mutex> lk(boardMutex_);
        flushCommandsLocked();
        const bool prevLock = extSettings_.rt.lockMasterSection;
        const float prevMasterDb = extSettings_.rt.masterVolumeDb;
        const int prevLimiterMode = extSettings_.rt.limiterMode;
        const float prevCeilingDb = extSettings_.rt.limiterCeilingDb;
        const auto* masterRaw = apvts_.getRawParameterValue("masterLevel");
        const float prevMasterLevel = masterRaw != nullptr ? masterRaw->load() : masterLevel_;

        const int stateVersion = static_cast<int>(state.getProperty("version", 1));
        const auto apvtsTree = state.getChildWithName(apvts_.state.getType());
        const bool hasApvts = apvtsTree.isValid();
        if (hasApvts)
            apvts_.replaceState(apvtsTree.createCopy());
        // replaceState skips a bool whose raw value, such as 0.6, already snaps to the saved value.
        for (auto* param : getParameters())
            if (param->isBoolean())
                param->setValue(param->getValue() < 0.5f ? 0.0f : 1.0f);
        midiCc_.restoreState(state);

        // Thread-safe restoration under boardMutex_, always applied even when userFlashGz is absent!
        const float restoredMaster = hasApvts
            ? std::clamp(MidiCcMapping::valueForEntry(ccMaster_), 0.0f, 1.0f)
            : std::clamp(float(state.getProperty("masterLevel", 0.90f)), 0.0f, 1.0f);
        masterLevel_ = prevLock ? prevMasterLevel : restoredMaster;
        arpRate_     = hasApvts ? std::clamp(MidiCcMapping::valueForEntry(ccArp_), 0.0f, 1.0f)
                                : std::clamp(float(state.getProperty("arpRate", 0.38f)), 0.0f, 1.0f);
        glideRate_   = hasApvts ? std::clamp(MidiCcMapping::valueForEntry(ccGlide_), 0.0f, 1.0f)
                                : std::clamp(float(state.getProperty("glideRate", 0.16f)), 0.0f, 1.0f);
        unisonAmt_   = hasApvts ? std::clamp(MidiCcMapping::valueForEntry(ccUnison_), 0.0f, 1.0f)
                                : std::clamp(float(state.getProperty("unisonAmt", 0.25f)), 0.0f, 1.0f);
        pitchStick_  = hasApvts ? std::clamp(MidiCcMapping::valueForEntry(ccPitch_), -1.0f, 1.0f) : 0.0f;
        modWheel_    = hasApvts ? std::clamp(MidiCcMapping::valueForEntry(ccMod_), 0.0f, 1.0f) : 0.0f;
        const float restoredAt = hasApvts ? std::clamp(MidiCcMapping::valueForEntry(ccAt_), 0.0f, 1.0f) : 0.0f;

        const int prevProg = currentProgram_.load(std::memory_order_relaxed);
        const int prevBank = currentBank_.load(std::memory_order_relaxed);
        const int prevBundled = activeBundledBank_.load(std::memory_order_relaxed);
        const int prog = std::clamp(int(state.getProperty("program", 0)), 0, 127);
        const int bank = std::clamp(int(state.getProperty("bank", 0)), 0, 7);
        const int slot = hasApvts && !state.hasProperty("activeSlot")
            ? std::clamp(static_cast<int>(std::lround(MidiCcMapping::valueForEntry(ccSlot_))), 0, 3)
            : std::clamp(int(state.getProperty("activeSlot", 0)), 0, 3);
        const auto activeBankId = state.getProperty("activeBankId").toString();
        int nextBundled = -1;
        if (activeBankId.startsWith("bundled_")) {
            const auto& banks = bundledBanks();
            for (size_t i = 0; i < banks.size(); ++i) {
                if (activeBankId == banks[i].id) {
                    nextBundled = static_cast<int>(i);
                    break;
                }
            }
        }
        currentProgram_.store(prog, std::memory_order_relaxed);
        currentBank_.store(bank, std::memory_order_relaxed);
        activeSlot_.store(slot, std::memory_order_relaxed);
        activeBundledBank_.store(nextBundled, std::memory_order_relaxed);

        // Overwriting all 256 KB of live MC68331 SRAM onto a freshly booted board (whose PC/SP,
        // heap, and 6 DSPs are in a different state) corrupts the OS and silences/crashes the DSPs.
        // Only reboot when user Flash actually changed (or the board is not yet booted).
        (void)sramVec;
        const bool flashEmpty = flashVec.empty() || std::all_of(flashVec.begin(), flashVec.end(),
                                                                [](uint8_t b) { return b == 0xFFu; });
        bool rebooted = false;
        bool bootOk = board_.booted;
        if (flashEmpty && board_.isUserFlashEmpty()) {
            releaseTrackedNotesLocked(-1);
            const auto& initBanks = bundledBanks();
            std::for_each(initBanks.begin(), initBanks.end(), [this, bi = 0](const auto& b) mutable {
                if (b.data != nullptr && b.size > 0) {
                    board_.installFlashProgramBank(bi,
                                                   reinterpret_cast<const uint8_t*>(b.data),
                                                   static_cast<size_t>(b.size));
                }
                ++bi;
            });
            midiOutBank_.fill(0);
            rebooted = true;
            if (board_.rom.valid) {
                board_.reset(false);
                bootOk = board_.boot(6000);
            }
            if (!board_.rom.valid)
                bootOk = false;
        }
        if (!flashEmpty) {
            const bool flashChanged = !board_.booted || (flashVec != board_.getUserFlash());
            if (flashChanged) {
                releaseTrackedNotesLocked(-1);
                board_.setUserFlash(flashVec);
                midiOutBank_.fill(0);
                rebooted = true;
                if (board_.rom.valid) {
                    board_.reset(false);
                    bootOk = board_.boot(6000);
                }
                if (!board_.rom.valid)
                    bootOk = false;
            }
        }

        auto apvtsSynthVal = [&](size_t idx) noexcept {
            return std::clamp(static_cast<int>(std::lround(MidiCcMapping::valueForEntry(synthCcEntries_[idx]))), 0, 127);
        };
        bool allSynthAtDefault = true;
        size_t di = 0;
        while (di < kSynthCcParams.size()) {
            if (apvtsSynthVal(di) != kSynthCcParams[di].defVal)
                allSynthAtDefault = false;
            ++di;
        }

        bool flashProgSent = false;
        if (board_.rom.valid && bootOk) {
            if (nextBundled >= 0) {
                const bool syncLegacyDefaults = (stateVersion < 3 && allSynthAtDefault);
                queueBundledPatchLocked(nextBundled, prog, true, syncLegacyDefaults);
            }
            if (nextBundled < 0 && board_.isUserFlashEmpty() && (rebooted || prevBundled >= 0))
                board_.triggerInitSound(false);
            if (nextBundled < 0 && !board_.isUserFlashEmpty() && (rebooted || prevBundled >= 0 || bank != prevBank || prog != prevProg)) {
                const uint8_t bsel[3] = { static_cast<uint8_t>(0xB0u | (slot & 0x03)), 32u, static_cast<uint8_t>(bank) };
                const uint8_t pchg[2] = { static_cast<uint8_t>(0xC0u | (slot & 0x03)), static_cast<uint8_t>(prog) };
                board_.pushMidiMessage(bsel, 3);
                board_.pushMidiMessage(pchg, 2);
                flashProgSent = true;
            }
        }

        if (stateVersion < 3) {
            synthCcSentMask_ = 0;
            if (nextBundled < 0 || !allSynthAtDefault || !(board_.rom.valid && bootOk)) {
                size_t si = 0;
                while (si < kSynthCcParams.size()) {
                    lastSynthCcVal_[si] = apvtsSynthVal(si);
                    ++si;
                }
            }
        }
        if (stateVersion >= 3) {
            if (flashProgSent && board_.rom.valid && bootOk)
                board_.drainMidiIn(100, 60);
            const bool hasMask = state.hasProperty("synthCcMask");
            const uint32_t savedMask = hasMask ? static_cast<uint32_t>(static_cast<int>(state.getProperty("synthCcMask"))) : 0xFFFFFu;
            const uint8_t ch = static_cast<uint8_t>(slot & 0x03);
            uint32_t newMask = 0;
            bool pushedAnyCc = false;
            size_t si = 0;
            while (si < kSynthCcParams.size()) {
                const int v = apvtsSynthVal(si);
                const uint32_t bit = (1u << static_cast<uint32_t>(si));
                const bool sendForBundled = (nextBundled >= 0) && (v != lastSynthCcVal_[si] || (hasMask && (savedMask & bit) != 0));
                const bool sendForFlash = (nextBundled < 0) && hasMask && (savedMask & bit) != 0;
                if (sendForBundled || sendForFlash) {
                    newMask |= bit;
                    if (board_.rom.valid && bootOk) {
                        const uint8_t ccMsg[3] = { static_cast<uint8_t>(0xB0u | ch),
                                                   static_cast<uint8_t>(kSynthCcParams[si].cc),
                                                   static_cast<uint8_t>(v) };
                        board_.pushMidiMessage(ccMsg, 3);
                        pushedAnyCc = true;
                    }
                }
                lastSynthCcVal_[si] = v;
                ++si;
            }
            synthCcSentMask_ = newMask;
            if (pushedAnyCc && board_.rom.valid && bootOk)
                board_.drainMidiIn(100, 30);
        }

        board_.setMasterLevel(masterLevel_);
        board_.setArpRate(arpRate_);
        board_.setGlideRate(glideRate_);
        board_.setUnisonAmt(unisonAmt_);
        board_.setPitchStick(pitchStick_);
        board_.setModWheel(modWheel_);
        board_.setAftertouch(restoredAt);

        if (!hasApvts || prevLock)
            setParamSynced(apvts_, "masterLevel", masterLevel_);
        if (!hasApvts) {
            setParamSynced(apvts_, "arpRate", arpRate_);
            setParamSynced(apvts_, "glideRate", glideRate_);
            setParamSynced(apvts_, "unisonAmt", unisonAmt_);
        }
        setParamSynced(apvts_, "activeSlot", static_cast<float>(slot));
        lastApvtsMaster_ = masterLevel_;
        lastApvtsArp_    = arpRate_;
        lastApvtsGlide_  = glideRate_;
        lastApvtsUnison_ = unisonAmt_;
        lastApvtsPitch_  = pitchStick_;
        lastApvtsMod_    = modWheel_;
        lastApvtsAt_     = restoredAt;
        lastApvtsSlot_   = slot;
        if (auto abTree = state.getChildWithName("OpenAMAbCompare"); abTree.isValid()) {
            if (auto abXml = abTree.createXml())
                abSlots_.fromXml(abXml.get());
        }
        if (auto extTree = state.getChildWithName("OpenAMExtendedSettings"); extTree.isValid()) {
            if (auto extXml = extTree.createXml()) {
                suite::ExtendedSettings restored;
                restored.fromXml(extXml.get());
                if (prevLock) {
                    restored.rt.lockMasterSection = true;
                    restored.rt.masterVolumeDb = prevMasterDb;
                    restored.rt.limiterMode = prevLimiterMode;
                    restored.rt.limiterCeilingDb = prevCeilingDb;
                }
                extSettings_ = restored;
                rtSettings_.publish(extSettings_.rt);
                const auto mode = suite::SafetyLimiter::effectiveMode(extSettings_.rt.limiterMode, extSettings_.rt.zeroLatencyMode);
                safetyLimiter_.setMode(mode);
                safetyLimiter_.setCeilingDb(extSettings_.rt.limiterCeilingDb);
                safetyLimiter_.setMasterVolumeDb(extSettings_.rt.masterVolumeDb);
                restoredLat = suite::SafetyLimiter::latencyForMode(mode);
                extRestored = true;
                board_.setTurboMidi(extSettings_.rt.turboMidi);
                board_.setMulticoreEnabled(extSettings_.rt.multicoreEnabled);
            }
        }
        if (state.hasProperty("editorWidth"))
            savedEditorW_.store(int(state.getProperty("editorWidth")), std::memory_order_relaxed);
        if (state.hasProperty("editorHeight"))
            savedEditorH_.store(int(state.getProperty("editorHeight")), std::memory_order_relaxed);

        publishSnapshotLocked();
    }
    if (extRestored)
        setLatencySamples(restoredLat);

    lastSavedBlock_ = capturePatchStateBlock();
    lastSession_.onExternalStateRestored();
}

void OpenNl3Processor::applyExtendedSettings(const suite::ExtendedSettings& next) {
    extSettings_ = next;
    rtSettings_.publish(extSettings_.rt);
    const auto mode = suite::SafetyLimiter::effectiveMode(extSettings_.rt.limiterMode, extSettings_.rt.zeroLatencyMode);
    safetyLimiter_.setMode(mode);
    safetyLimiter_.setCeilingDb(extSettings_.rt.limiterCeilingDb);
    safetyLimiter_.setMasterVolumeDb(extSettings_.rt.masterVolumeDb);
    setLatencySamples(suite::SafetyLimiter::latencyForMode(mode));
    {
        std::lock_guard<std::mutex> lk(boardMutex_);
        board_.setTurboMidi(extSettings_.rt.turboMidi);
        board_.setMulticoreEnabled(extSettings_.rt.multicoreEnabled);
    }
    lastSession_.markDirty();
}

void OpenNl3Processor::rebuildPatchManagerBanks() {
    std::vector<suite::BankRecord> banks;
    int nextBankIdx = 0;

    const auto& bundled = bundledBanks();
    for (size_t bi = 0; bi < bundled.size(); ++bi) {
        const auto& def = bundled[bi];
        suite::BankRecord br;
        br.id = def.id;
        br.name = def.name;
        br.kind = suite::BankKind::Factory;
        br.readOnly = true;
        br.originalIndex = nextBankIdx++;
        br.patches.reserve(kNl3SyxProgramsPerBank);

        for (size_t p = 0; p < kNl3SyxProgramsPerBank; ++p) {
            const uint8_t* frame = bundledPatchFrame(def, p);
            if (frame == nullptr) break;
            suite::PatchRecord pr;
            pr.uri = br.id + ":" + juce::String(static_cast<int>(p));
            pr.bankId = br.id;
            pr.bankIndex = static_cast<int>(bi);
            pr.slotIndex = static_cast<int>(p);
            pr.name = readNl3PatchName(frame);
            pr.stdCategory = suite::mapNativeCategoryToStandard({}, pr.name);
            pr.readOnly = true;
            pr.contentHash = suite::fnv1a64(frame, kNl3SyxFrameSize);
            br.patches.push_back(std::move(pr));
        }
        banks.push_back(std::move(br));
    }

    // 8 Hardware Flash Banks (B1..B8 x 128 programs = 1024 hardware slots)
    std::array<std::array<std::string, 128>, 8> flashNames;
    {
        std::lock_guard<std::mutex> lk(boardMutex_);
        int b = 0;
        while (b < 8) {
            int p = 0;
            while (p < 128) {
                flashNames[static_cast<size_t>(b)][static_cast<size_t>(p)] = board_.readFlashProgramName(b, p);
                ++p;
            }
            ++b;
        }
    }
    for (int b = 0; b < 8; ++b) {
        suite::BankRecord br;
        br.id = "flash_bank_" + juce::String(b + 1);
        br.name = "Hardware Bank " + juce::String(b + 1);
        br.kind = suite::BankKind::HardwareRom;
        br.readOnly = true;
        br.originalIndex = nextBankIdx++;

        int p = 0;
        while (p < 128) {
            const auto& fn = flashNames[static_cast<size_t>(b)][static_cast<size_t>(p)];
            const juce::String flashName(fn);
            juce::String dispName = juce::String::formatted("B%d-%03d Program %03d", b + 1, p + 1, p + 1);
            juce::String stdCat("Init/Other");
            if (flashName.isNotEmpty()) {
                dispName = juce::String::formatted("B%d-%03d ", b + 1, p + 1) + flashName;
                stdCat = suite::mapNativeCategoryToStandard({}, flashName);
            }
            suite::PatchRecord pr;
            pr.uri = br.id + ":" + juce::String(p);
            pr.bankId = br.id;
            pr.bankIndex = b;
            pr.slotIndex = p;
            pr.name = std::move(dispName);
            pr.stdCategory = std::move(stdCat);
            pr.readOnly = true;
            pr.contentHash = suite::fnv1a64(pr.uri.toRawUTF8(), pr.uri.getNumBytesAsUTF8());
            br.patches.push_back(std::move(pr));
            ++p;
        }
        banks.push_back(std::move(br));
    }

    auto scanFolder = [&](const juce::String& bankId, const juce::String& bankName,
                          const juce::File& folder, bool recursive = true, bool readOnly = false,
                          bool skipIfEmpty = false) {
        const auto files = suite::PatchBankManager::collectPatchFiles(
            folder, ".nl3patch;.syx;.mid", patchManager_.zipCacheDirectory(), recursive);
        if (skipIfEmpty && files.empty())
            return;
        const int bankIdx = static_cast<int>(banks.size());
        suite::BankRecord ub;
        ub.id = bankId;
        ub.name = bankName;
        ub.kind = suite::BankKind::User;
        ub.readOnly = readOnly;
        ub.originalIndex = bankIdx;
        ub.folderPath = folder;
        int slot = 0;
        for (const auto& f : files) {
            if (f.getFileName().startsWith("._"))
                continue;
            juce::MemoryBlock mb;
            if (!f.loadFileAsData(mb))
                continue;
            if (f.hasFileExtension(".syx") || f.hasFileExtension(".mid")) {
                const auto frames = extractNl3SyxFrames(static_cast<const uint8_t*>(mb.getData()), mb.getSize());
                if (!frames.empty()) {
                    for (size_t fi = 0; fi < frames.size(); ++fi) {
                        const auto& frame = frames[fi];
                        suite::PatchRecord pr;
                        pr.uri = "file:" + f.getFullPathName() + "#" + juce::String(static_cast<int>(fi));
                        pr.bankId = bankId;
                        pr.bankIndex = bankIdx;
                        pr.slotIndex = slot++;
                        const auto pName = readNl3PatchName(frame.data());
                        pr.name = pName.isNotEmpty() ? pName : f.getFileNameWithoutExtension();
                        pr.stdCategory = suite::mapNativeCategoryToStandard({}, pr.name);
                        pr.readOnly = readOnly;
                        pr.sourceFile = f;
                        pr.contentHash = suite::fnv1a64(frame.data(), kNl3SyxFrameSize);
                        ub.patches.push_back(std::move(pr));
                    }
                    continue;
                }
            }
            suite::PatchRecord pr;
            pr.uri = "file:" + f.getFullPathName();
            pr.bankId = bankId;
            pr.bankIndex = bankIdx;
            pr.slotIndex = slot++;
            pr.name = f.getFileNameWithoutExtension();
            pr.stdCategory = suite::mapNativeCategoryToStandard({}, pr.name);
            pr.readOnly = readOnly;
            pr.sourceFile = f;
            pr.contentHash = suite::fnv1a64(mb.getData(), mb.getSize());
            ub.patches.push_back(std::move(pr));
        }
        banks.push_back(std::move(ub));
    };

    scanFolder("user_default", "User Patches", userBanksRoot_.getChildFile("User Patches"));

    if (userBanksRoot_.isDirectory()) {
        // Non-recursive root scan picks up loose files/.zips without double-counting subfolders.
        scanFolder("user_root", "UserBanks Root", userBanksRoot_, false, false, true);
        juce::Array<juce::File> dirs;
        userBanksRoot_.findChildFiles(dirs, juce::File::findDirectories, false);
        dirs.sort();
        for (const auto& d : dirs) {
            if (d.getFileName() == "User Patches") continue;
            scanFolder("user_" + d.getFileName(), d.getFileName(), d);
        }
    }

    for (const auto& src : patchManager_.externalSources()) {
        if (!src.enabled) continue;
        const juce::File target(src.path);
        if (!target.exists()) continue;
        scanFolder("ext_" + src.id, target.getFileNameWithoutExtension(), target, true, true);
    }

    patchManager_.setBanks(std::move(banks));
}

bool OpenNl3Processor::loadPatchRecord(const suite::PatchRecord& rec) {
    if (rec.bankId.startsWith("bundled_")) {
        int bankIdx = -1;
        const auto& banks = bundledBanks();
        for (size_t i = 0; i < banks.size(); ++i) {
            if (rec.bankId == banks[i].id) {
                bankIdx = static_cast<int>(i);
                break;
            }
        }
        if (bankIdx < 0 || rec.slotIndex < 0
            || bundledPatchFrame(banks[static_cast<size_t>(bankIdx)], static_cast<size_t>(rec.slotIndex)) == nullptr)
            return false;
        {
            std::lock_guard<std::mutex> lk(boardMutex_);
            flushCommandsLocked();
            if (!board_.rom.valid) {
                setToastLocked("Load Lead 3 ROM before importing .syx");
                publishSnapshotLocked();
                return false;
            }
            if (!queueBundledPatchLocked(bankIdx, rec.slotIndex, true))
                return false;
            activeBundledBank_.store(bankIdx, std::memory_order_relaxed);
            currentProgram_.store(rec.slotIndex, std::memory_order_relaxed);
            setToastLocked("Streaming SysEx: " + rec.name + " (" + juce::String(kNl3SyxFrameSize) + " bytes)");
            publishSnapshotLocked();
        }
        patchDirty_.store(false, std::memory_order_relaxed);
        updateHostDisplay(ChangeDetails().withProgramChanged(true).withNonParameterStateChanged(true));
        lastSession_.markDirty();
        if (wrapperType != wrapperType_Undefined)
            patchManager_.recordRecent(rec.uri);
        return true;
    }
    if (rec.bankId.startsWith("flash_bank_")) {
        selectBankAndProgram(rec.bankIndex, rec.slotIndex);
        if (wrapperType != wrapperType_Undefined)
            patchManager_.recordRecent(rec.uri);
        return true;
    }
    if (!rec.sourceFile.existsAsFile()) return false;
    if (rec.sourceFile.hasFileExtension(".syx") || rec.sourceFile.hasFileExtension(".mid")) {
        bool ok = false;
        if (rec.uri.contains("#")) {
            juce::MemoryBlock mb;
            if (rec.sourceFile.loadFileAsData(mb)) {
                const auto frames = extractNl3SyxFrames(static_cast<const uint8_t*>(mb.getData()), mb.getSize());
                const int frameIdx = rec.uri.fromLastOccurrenceOf("#", false, false).getIntValue();
                if (frameIdx >= 0 && static_cast<size_t>(frameIdx) < frames.size()) {
                    {
                        std::lock_guard<std::mutex> lk(boardMutex_);
                        flushCommandsLocked();
                        if (!board_.rom.valid) {
                            setToastLocked("Load Lead 3 ROM before importing .syx");
                            publishSnapshotLocked();
                            return false;
                        }
                        queueNl3FrameLocked(board_, frames[static_cast<size_t>(frameIdx)].data(), false);
                        activeBundledBank_.store(-1, std::memory_order_relaxed);
                        syncSynthCcParamsFromFrameLocked(frames[static_cast<size_t>(frameIdx)].data(), true);
                        setToastLocked("Streaming SysEx: " + rec.name + " (" + juce::String(kNl3SyxFrameSize) + " bytes)");
                        publishSnapshotLocked();
                    }
                    patchDirty_.store(false, std::memory_order_relaxed);
                    updateHostDisplay(ChangeDetails().withProgramChanged(true).withNonParameterStateChanged(true));
                    lastSession_.markDirty();
                    ok = true;
                }
            }
        } else {
            ok = importSysexFromFile(rec.sourceFile);
        }
        if (ok && wrapperType != wrapperType_Undefined)
            patchManager_.recordRecent(rec.uri);
        return ok;
    }
    juce::MemoryBlock mb;
    if (!rec.sourceFile.loadFileAsData(mb)) return false;
    applyPatchStateBlock(mb);
    patchDirty_.store(false, std::memory_order_relaxed);
    if (wrapperType != wrapperType_Undefined)
        patchManager_.recordRecent(rec.uri);
    lastSession_.markDirty();
    return true;
}

bool OpenNl3Processor::saveCurrentPatchToUserBank(const juce::String& name, const juce::String& bankId) {
    const auto clean = name.trim().retainCharacters("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 _-");
    if (clean.isEmpty()) return false;
    juce::File folder = userBanksRoot_.getChildFile("User Patches");
    for (const auto& b : patchManager_.banks()) {
        if (b.id == bankId && !b.readOnly && b.folderPath != juce::File()) {
            folder = b.folderPath;
            break;
        }
    }
    if (!folder.createDirectory()) return false;
    const auto out = folder.getChildFile(clean + ".nl3patch");
    const auto mb = capturePatchStateBlock();
    if (!out.replaceWithData(mb.getData(), mb.getSize())) return false;
    lastSavedBlock_ = mb;
    patchDirty_.store(false, std::memory_order_relaxed);
    rebuildPatchManagerBanks();
    return true;
}

void OpenNl3Processor::revertToSavedPatch() {
    if (lastSavedBlock_.getSize() > 0) {
        applyPatchStateBlock(lastSavedBlock_);
        patchDirty_.store(false, std::memory_order_relaxed);
    }
}

void OpenNl3Processor::mutateCurrentPatch(float amount) {
    const float amt = std::clamp(amount, 0.05f, 1.0f);
    suite::PatchBankManager::mutateApvtsParameters(
        apvts_, amt,
        [this](const juce::String& id) { return midiCc_.isLocked(id); },
        [](const juce::String& id) {
            return id == "masterLevel" || id == "pitchStick" || id == "modWheel" || id == "aftertouch"
                || id == "activeSlot" || id.startsWith("openam_unison_");
        },
        static_cast<uint32_t>(juce::Time::getMillisecondCounter()));
    patchDirty_.store(true, std::memory_order_relaxed);
    lastSession_.markDirty();
}

void OpenNl3Processor::copyPatchToClipboard() {
    clipboardBlock_ = capturePatchStateBlock();
}

bool OpenNl3Processor::pastePatchFromClipboard() {
    if (clipboardBlock_.getSize() == 0) return false;
    applyPatchStateBlock(clipboardBlock_, true);
    patchDirty_.store(true, std::memory_order_relaxed);
    lastSession_.markDirty();
    return true;
}

bool OpenNl3Processor::importPatchFile(const juce::File& file) {
    if (!file.existsAsFile()) return false;
    const auto ext = file.getFileExtension().toLowerCase();
    if (ext == ".syx" || ext == ".mid") return importSysexFromFile(file);
    if (ext == ".nl3patch") {
        juce::MemoryBlock mb;
        if (!file.loadFileAsData(mb)) return false;
        applyPatchStateBlock(mb, true);
        return true;
    }
    if (ext == ".zip" || ext == ".exe" || ext == ".bin")
        return loadRomFromFile(file, true);
    return false;
}

bool OpenNl3Processor::exportPatchPackZip(const juce::File& destZip) {
    std::vector<juce::File> files;
    if (userBanksRoot_.isDirectory()) {
        juce::Array<juce::File> found;
        userBanksRoot_.findChildFiles(found, juce::File::findFiles, true, "*.nl3patch;*.syx");
        for (const auto& f : found) files.push_back(f);
    }
    if (files.empty()) {
        const auto tmp = juce::File::getSpecialLocation(juce::File::tempDirectory)
                             .getChildFile("OpenAM-NL3-HW-" + juce::String(juce::Time::currentTimeMillis()) + ".syx");
        if (exportSysexDump(tmp)) {
            files.push_back(tmp);
            const bool ok = suite::PatchBankManager::exportFilesToZip(destZip, files);
            tmp.deleteFile();
            return ok;
        }
        return false;
    }
    return suite::PatchBankManager::exportFilesToZip(destZip, files);
}

bool OpenNl3Processor::createUserPatchBank(const juce::String& name) {
    const auto clean = name.trim().retainCharacters("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 _-");
    if (clean.isEmpty() || !userBanksRoot_.createDirectory()) return false;
    if (!userBanksRoot_.getChildFile(clean).createDirectory()) return false;
    rebuildPatchManagerBanks();
    return true;
}

bool OpenNl3Processor::renameUserPatchBank(const juce::String& bankId, const juce::String& newName) {
    const auto clean = newName.trim().retainCharacters("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 _-");
    if (clean.isEmpty() || bankId.startsWith("flash_bank_") || bankId == "user_default") return false;
    for (const auto& b : patchManager_.banks()) {
        if (b.id != bankId || b.readOnly || !b.folderPath.isDirectory()) continue;
        const auto target = b.folderPath.getSiblingFile(clean);
        if (target.exists() || !b.folderPath.moveFileTo(target)) return false;
        rebuildPatchManagerBanks();
        return true;
    }
    return false;
}

bool OpenNl3Processor::duplicateUserPatchBank(const juce::String& bankId) {
    if (bankId.startsWith("flash_bank_")) return false;
    for (const auto& b : patchManager_.banks()) {
        if (b.id != bankId || !b.folderPath.isDirectory()) continue;
        if (!userBanksRoot_.createDirectory()) return false;
        const auto target = userBanksRoot_.getNonexistentChildFile(b.name + " Copy", "");
        if (!b.folderPath.copyDirectoryTo(target)) return false;
        rebuildPatchManagerBanks();
        return true;
    }
    return false;
}

bool OpenNl3Processor::deleteUserPatchBank(const juce::String& bankId) {
    if (bankId.startsWith("flash_bank_") || bankId == "user_default") return false;
    for (const auto& b : patchManager_.banks()) {
        if (b.id != bankId || b.readOnly || !b.folderPath.isDirectory()) continue;
        if (!b.folderPath.deleteRecursively()) return false;
        rebuildPatchManagerBanks();
        return true;
    }
    return false;
}

juce::MemoryBlock OpenNl3Processor::capturePatchStateBlock() {
    juce::ValueTree t("NL3Patch");
    t.setProperty("version", 3, nullptr);
    t.setProperty("synthCcMask", static_cast<int>(currentSynthCcEditMaskLocked()), nullptr);
    t.setProperty("masterLevel", std::clamp(MidiCcMapping::valueForEntry(ccMaster_), 0.0f, 1.0f), nullptr);
    t.setProperty("arpRate", std::clamp(MidiCcMapping::valueForEntry(ccArp_), 0.0f, 1.0f), nullptr);
    t.setProperty("glideRate", std::clamp(MidiCcMapping::valueForEntry(ccGlide_), 0.0f, 1.0f), nullptr);
    t.setProperty("unisonAmt", std::clamp(MidiCcMapping::valueForEntry(ccUnison_), 0.0f, 1.0f), nullptr);
    t.setProperty("activeBundledBank", activeBundledBank_.load(std::memory_order_relaxed), nullptr);
    t.setProperty("bank", currentBank_.load(std::memory_order_relaxed), nullptr);
    t.setProperty("program", currentProgram_.load(std::memory_order_relaxed), nullptr);
    t.setProperty("activeSlot", std::clamp(static_cast<int>(std::lround(MidiCcMapping::valueForEntry(ccSlot_))), 0, 3), nullptr);
    t.addChild(apvts_.copyState(), -1, nullptr);
    juce::MemoryBlock mb;
    juce::MemoryOutputStream mos(mb, false);
    t.writeToStream(mos);
    return mb;
}

void OpenNl3Processor::applyPatchStateBlock(const juce::MemoryBlock& mb, bool preserveLocked) {
    if (mb.getSize() == 0) return;
    auto t = juce::ValueTree::readFromData(mb.getData(), mb.getSize());
    if (!t.isValid()) return;
    std::lock_guard<std::mutex> lk(boardMutex_);
    flushCommandsLocked();
    std::vector<std::pair<juce::RangedAudioParameter*, float>> preserved;
    const bool keepMaster = preserveLocked && (extSettings_.rt.lockMasterSection || midiCc_.isLocked("masterLevel"));
    const bool keepArp = preserveLocked && midiCc_.isLocked("arpRate");
    const bool keepGlide = preserveLocked && midiCc_.isLocked("glideRate");
    const bool keepUnison = preserveLocked && midiCc_.isLocked("unisonAmt");
    const bool keepSlot = preserveLocked && midiCc_.isLocked("activeSlot");
    const float prevMaster = masterLevel_;
    const float prevArp = arpRate_;
    const float prevGlide = glideRate_;
    const float prevUnison = unisonAmt_;
    const int prevSlot = activeSlot_.load(std::memory_order_relaxed);
    if (preserveLocked) {
        const bool lockMaster = extSettings_.rt.lockMasterSection;
        for (auto* p : getParameters()) {
            if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(p)) {
                const auto id = ranged->getParameterID();
                if (midiCc_.isLocked(id) || (lockMaster && id == "masterLevel"))
                    preserved.emplace_back(ranged, ranged->getValue());
            }
        }
    }
    if (auto apvtsTree = t.getChildWithName(apvts_.state.getType()); apvtsTree.isValid())
        apvts_.replaceState(apvtsTree.createCopy());
    std::for_each(preserved.begin(), preserved.end(), [](const auto& kv) {
        kv.first->setValueNotifyingHost(kv.second);
    });
    masterLevel_ = keepMaster ? prevMaster : std::clamp(float(t.getProperty("masterLevel", 0.90f)), 0.0f, 1.0f);
    arpRate_     = keepArp    ? prevArp    : std::clamp(float(t.getProperty("arpRate", 0.38f)), 0.0f, 1.0f);
    glideRate_   = keepGlide  ? prevGlide  : std::clamp(float(t.getProperty("glideRate", 0.16f)), 0.0f, 1.0f);
    unisonAmt_   = keepUnison ? prevUnison : std::clamp(float(t.getProperty("unisonAmt", 0.25f)), 0.0f, 1.0f);
    board_.setMasterLevel(masterLevel_);
    board_.setArpRate(arpRate_);
    board_.setGlideRate(glideRate_);
    board_.setUnisonAmt(unisonAmt_);
    setParamSynced(apvts_, "masterLevel", masterLevel_);
    setParamSynced(apvts_, "arpRate", arpRate_);
    setParamSynced(apvts_, "glideRate", glideRate_);
    setParamSynced(apvts_, "unisonAmt", unisonAmt_);
    lastApvtsMaster_ = masterLevel_;
    lastApvtsArp_    = arpRate_;
    lastApvtsGlide_  = glideRate_;
    lastApvtsUnison_ = unisonAmt_;

    const int wantSlot = keepSlot ? prevSlot : std::clamp(int(t.getProperty("activeSlot", prevSlot)), 0, 3);
    for (int s = 0; s < 4; ++s) {
        const int sb = slotButtonForIndex(s);
        board_.setButton(sb, false);
        btnDownAtomic_[static_cast<size_t>(sb)].store(false, std::memory_order_relaxed);
        buttonHoldSamples_[static_cast<size_t>(sb)] = 0;
        buttonPendingRelease_[static_cast<size_t>(sb)] = false;
    }
    if (wantSlot != activeSlot_.load(std::memory_order_relaxed)) {
        activeSlot_.store(wantSlot, std::memory_order_relaxed);
        if (board_.rom.valid && board_.booted) {
            const int btn = slotButtonForIndex(wantSlot);
            board_.setButton(btn, true);
            board_.drainMidiIn(0, 35);
            board_.setButton(btn, false);
            board_.drainMidiIn(0, 20);
        }
    }
    setParamSynced(apvts_, "activeSlot", static_cast<float>(wantSlot));
    lastApvtsSlot_ = wantSlot;

    const int curBundled = activeBundledBank_.load(std::memory_order_relaxed);
    const int curBank = currentBank_.load(std::memory_order_relaxed);
    const int curProg = currentProgram_.load(std::memory_order_relaxed);
    const int wantBundled = t.hasProperty("activeBundledBank") ? int(t.getProperty("activeBundledBank")) : curBundled;
    const int wantBank = std::clamp(int(t.getProperty("bank", curBank)), 0, 7);
    const int wantProg = std::clamp(int(t.getProperty("program", curProg)), 0, 127);
    if (wantBundled != curBundled || wantBank != curBank || wantProg != curProg) {
        activeBundledBank_.store(wantBundled, std::memory_order_relaxed);
        currentBank_.store(wantBank, std::memory_order_relaxed);
        currentProgram_.store(wantProg, std::memory_order_relaxed);
        if (board_.rom.valid && board_.booted) {
            if (wantBundled >= 0 && wantBundled < static_cast<int>(bundledBanks().size())) {
                queueBundledPatchLocked(wantBundled, wantProg, true, false);
            } else {
                const uint8_t ch = static_cast<uint8_t>(wantSlot & 0x03);
                const uint8_t bankLsb[3] = { static_cast<uint8_t>(0xB0u | ch), 32u, static_cast<uint8_t>(wantBank & 0x07) };
                const uint8_t pc[2]      = { static_cast<uint8_t>(0xC0u | ch), static_cast<uint8_t>(wantProg & 0x7F) };
                board_.pushMidiMessage(bankLsb, 3);
                board_.pushMidiMessage(pc, 2);
                board_.drainMidiIn(120, 40);
            }
        }
    }

    if (static_cast<int>(t.getProperty("version", 1)) >= 3) {
        const bool hasMask = t.hasProperty("synthCcMask");
        const uint32_t savedMask = hasMask ? static_cast<uint32_t>(static_cast<int>(t.getProperty("synthCcMask"))) : 0xFFFFFu;
        const uint8_t ch = static_cast<uint8_t>(activeSlot_.load(std::memory_order_relaxed) & 0x03);
        bool pushedAnyCc = false;
        size_t si = 0;
        while (si < kSynthCcParams.size()) {
            const int v = std::clamp(static_cast<int>(std::lround(MidiCcMapping::valueForEntry(synthCcEntries_[si]))), 0, 127);
            const uint32_t bit = (1u << static_cast<uint32_t>(si));
            if (v != lastSynthCcVal_[si].load(std::memory_order_relaxed) || (hasMask && (savedMask & bit) != 0)) {
                synthCcSentMask_.fetch_or(bit, std::memory_order_relaxed);
                if (board_.rom.valid && board_.booted) {
                    const uint8_t ccMsg[3] = { static_cast<uint8_t>(0xB0u | ch),
                                               static_cast<uint8_t>(kSynthCcParams[si].cc),
                                               static_cast<uint8_t>(v) };
                    board_.pushMidiMessage(ccMsg, 3);
                    pushedAnyCc = true;
                }
            }
            lastSynthCcVal_[si].store(v, std::memory_order_relaxed);
            ++si;
        }
        if (pushedAnyCc && board_.rom.valid && board_.booted)
            board_.drainMidiIn(100, 30);
    }
    publishSnapshotLocked();
}

bool OpenNl3Processor::performUndo() {
    juce::MemoryBlock state;
    if (!undo_.undo(state)) return false;
    applyPatchStateBlock(state);
    lastSession_.markDirty();
    return true;
}

bool OpenNl3Processor::performRedo() {
    juce::MemoryBlock state;
    if (!undo_.redo(state)) return false;
    applyPatchStateBlock(state);
    lastSession_.markDirty();
    return true;
}

bool OpenNl3Processor::canUndo() const { return undo_.canUndo(); }
bool OpenNl3Processor::canRedo() const { return undo_.canRedo(); }

void OpenNl3Processor::selectAbSlot(int slot) {
    abSlots_.selectSlot(
        slot,
        [this]() { return capturePatchStateBlock(); },
        [this](const juce::MemoryBlock& mb) { applyPatchStateBlock(mb); });
    lastSession_.markDirty();
}

void OpenNl3Processor::copyActiveAbSlot() {
    abSlots_.copyActiveToOther([this]() { return capturePatchStateBlock(); });
    lastSession_.markDirty();
}

juce::File OpenNl3Processor::renderPreviewWav() {
    constexpr int kRate = 48000;
    constexpr int kFrames = kRate * 2;
    juce::AudioBuffer<float> buf(2, kFrames);
    buf.clear();
    {
        std::lock_guard<std::mutex> lk(boardMutex_);
        if (board_.rom.valid) {
            const uint8_t on[3] = { 0x90, 60, 100 };
            const uint8_t off[3] = { 0x80, 60, 0 };
            board_.pushMidiMessage(on, 3);
            board_.processAudio(buf.getWritePointer(0), buf.getWritePointer(1), kRate);
            board_.pushMidiMessage(off, 3);
            board_.processAudio(buf.getWritePointer(0) + kRate, buf.getWritePointer(1) + kRate, kRate);
        }
    }
    auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("OpenAM-NL3-HW");
    dir.createDirectory();
    auto file = dir.getNonexistentChildFile("OpenAM-NL3-HW-preview", ".wav", false);
    if (file.existsAsFile())
        file.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> os(file.createOutputStream());
    if (!os) return {};
    if (auto writer = wav.createWriterFor(
            os, juce::AudioFormatWriterOptions().withSampleRate(kRate).withNumChannels(2).withBitsPerSample(24))) {
        writer->writeFromAudioSampleBuffer(buf, 0, kFrames);
        return file;
    }
    return {};
}

juce::File OpenNl3Processor::renderArpMidiClip() {
    juce::MidiFile mf;
    mf.setTicksPerQuarterNote(480);
    juce::MidiMessageSequence seq;
    static constexpr int kArp[8] = { 48, 55, 58, 62, 67, 62, 58, 55 };
    for (int i = 0; i < 8; ++i) {
        const double t0 = static_cast<double>(i * 240);
        seq.addEvent(juce::MidiMessage::noteOn(1, kArp[i], static_cast<juce::uint8>(100)), t0);
        seq.addEvent(juce::MidiMessage::noteOff(1, kArp[i], static_cast<juce::uint8>(0)), t0 + 180.0);
    }
    seq.updateMatchedPairs();
    mf.addTrack(seq);
    auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("OpenAM-NL3-HW");
    dir.createDirectory();
    auto file = dir.getNonexistentChildFile("OpenAM-NL3-HW-arp", ".mid", false);
    juce::FileOutputStream fos(file);
    if (!fos.openedOk()) return {};
    fos.setPosition(0);
    fos.truncate();
    mf.writeTo(fos);
    return file;
}

juce::AudioProcessorEditor* OpenNl3Processor::createEditor() {
    return new OpenNl3Editor(*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() {
    return new OpenNl3Processor();
}
