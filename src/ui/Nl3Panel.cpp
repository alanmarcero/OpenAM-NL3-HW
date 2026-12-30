#include "ui/Nl3Panel.h"

#include <algorithm>
#include <cmath>

namespace nl3ui {

namespace {
constexpr float kEncCapR    = 16.2f;
constexpr float kEncRingR   = 22.8f;
constexpr float kDialR      = 31.5f;

constexpr int kFirstMidiNote = 36; // C2
constexpr int kNumKeys       = 49; // C2..C6 (4 octaves + top C)
constexpr int kNumWhiteKeys  = 29;

bool isBlackKey(int midiNote) {
    const int m = midiNote % 12;
    return m == 1 || m == 3 || m == 6 || m == 8 || m == 10;
}

void drawPanelCaption(juce::Graphics& g, const juce::String& text,
                      juce::Rectangle<float> rect, float fontPx,
                      uint32_t colorHex, Face face = Face::ArchivoSemi,
                      juce::Justification just = juce::Justification::centred,
                      float tracking = 0.0f) {
    g.setColour(juce::Colour(colorHex));
    g.setFont(makeFont(face, fontPx, tracking));
    g.drawText(text, rect, just, false);
}

void drawDestWindowLabels(juce::Graphics& g, float cx, float cy,
                          const char* lTop, const char* lMid, const char* lBot,
                          const char* rTop, const char* rMid, const char* rBot,
                          float leftW = 36.0f, float rightW = 42.0f) {
    const float ys[3] = { cy - 12.5f, cy, cy + 12.5f };
    const char* lefts[3]  = { lTop, lMid, lBot };
    const char* rights[3] = { rTop, rMid, rBot };
    for (int i = 0; i < 3; ++i) {
        drawPanelCaption(g, lefts[i],  { cx - 16.0f - leftW, ys[i] - 5.5f, leftW, 11.0f },
                         8.1f, Palette::kInkWhite, Face::ArchivoCond, juce::Justification::centredRight);
        drawPanelCaption(g, rights[i], { cx + 16.0f,         ys[i] - 5.5f, rightW, 11.0f },
                         8.1f, Palette::kInkWhite, Face::ArchivoCond, juce::Justification::centredLeft);
    }
}

} // namespace

Nl3Panel::Nl3Panel(OpenNl3Processor& processor) : processor_(processor) {
    setOpaque(true);
    buildLayout();
    refreshState();
    startTimerHz(30);
}

Nl3Panel::~Nl3Panel() {
    stopTimer();
    releaseActiveDrag(false);
    releaseLatchedShift(false);
    releaseLatchedMorph();
}

void Nl3Panel::setInspectorVisible(bool show) {
    if (showInspector_ == show) return;
    showInspector_ = show;
    buildLayout();
    if (onLayoutChanged) onLayoutChanged();
    repaint();
}

void Nl3Panel::refreshState() {
    if (injectedState_) return;
    auto next = processor_.getUiState();
    auto computeUniHash = [&]() -> uint64_t {
        uint64_t h = 14695981039346656037ULL;
        const char* ids[] = {
            "openam_unison_on", "openam_unison_model", "openam_unison_voices",
            "openam_unison_detune", "openam_unison_spread", "openam_unison_body", "openam_unison_vintage"
        };
        for (const char* id : ids) {
            if (const auto* raw = processor_.apvts().getRawParameterValue(id)) {
                h ^= static_cast<uint64_t>(std::lround(raw->load() * 100.0f));
                h *= 1099511628211ULL;
            }
        }
        h ^= static_cast<uint64_t>(processor_.midiCc().revision());
        h *= 1099511628211ULL;
        return h;
    };
    const uint64_t nextUniHash = computeUniHash();
    auto changed = [&]() -> bool {
        if (!hasPaintedInitialState_ || nextUniHash != lastUnisonUiHash_) return true;
        const auto& a = state_;
        const auto& b = next;
        if (a.hw.romLoaded != b.hw.romLoaded || a.hw.booted != b.hw.booted
            || a.hw.allDspsRunning != b.hw.allDspsRunning
            || a.auditionOn != b.auditionOn
            || a.statusToast != b.statusToast
            || a.hw.lcdRaw0 != b.hw.lcdRaw0 || a.hw.lcdRaw1 != b.hw.lcdRaw1
            || a.hw.sevenSegRaw != b.hw.sevenSegRaw
            || a.hw.ledBytes != b.hw.ledBytes || a.hw.ledBlink != b.hw.ledBlink
            || a.heldNotes != b.heldNotes)
            return true;
        if (std::abs(a.masterLevel - b.masterLevel) > 1e-4f
            || std::abs(a.arpRate - b.arpRate) > 1e-4f
            || std::abs(a.glideRate - b.glideRate) > 1e-4f
            || std::abs(a.unisonAmt - b.unisonAmt) > 1e-4f
            || std::abs(a.pitchStick - b.pitchStick) > 1e-4f
            || std::abs(a.modWheel - b.modWheel) > 1e-4f)
            return true;
        if (std::abs(a.hw.outputPeakL - b.hw.outputPeakL) > 0.002f
            || std::abs(a.hw.outputPeakR - b.hw.outputPeakR) > 0.002f
            || (a.hw.outputPeakL > 0.0005f) != (b.hw.outputPeakL > 0.0005f)
            || (a.hw.outputPeakR > 0.0005f) != (b.hw.outputPeakR > 0.0005f))
            return true;
        for (size_t i = 0; i < 6; ++i) {
            if ((a.hw.dspActivity[i] > 0.002f) != (b.hw.dspActivity[i] > 0.002f))
                return true;
            if (showInspector_ && std::abs(a.hw.dspActivity[i] - b.hw.dspActivity[i]) > 0.004f)
                return true;
        }
        // Only repaint for waveform scope when audio is actually present
        if (b.hw.outputPeakL > 0.0005f || b.hw.outputPeakR > 0.0005f) {
            for (size_t i = 0; i < b.hw.scopeL.size(); i += 8) {
                if (std::abs(a.hw.scopeL[i] - b.hw.scopeL[i]) > 0.003f
                    || std::abs(a.hw.scopeR[i] - b.hw.scopeR[i]) > 0.003f)
                    return true;
            }
        }
        if (showInspector_) {
            if (a.hw.cpuPc != b.hw.cpuPc || a.hw.midiRxCount != b.hw.midiRxCount
                || a.hw.midiTxCount != b.hw.midiTxCount
                || a.hw.cpuIllegal != b.hw.cpuIllegal || a.hw.dspUnknown != b.hw.dspUnknown)
                return true;
            for (size_t i = 0; i < 4; ++i) {
                if (std::abs(a.hw.dacMeters[i] - b.hw.dacMeters[i]) > 0.004f)
                    return true;
            }
        }
        return false;
    };
    if (!changed()) return;
    state_ = std::move(next);
    lastUnisonUiHash_ = nextUniHash;
    hasPaintedInitialState_ = true;
    repaint();
}

void Nl3Panel::timerCallback() {
    refreshState();
}

bool Nl3Panel::releaseActiveDrag(bool deferShiftRelease) {
    const bool hadDrag = (dragKind_ != DragKind::None) || (activeNote_ >= 0);
    if (activeGestureParamId_.isNotEmpty()) {
        processor_.uiEndParamGesture(activeGestureParamId_);
        activeGestureParamId_.clear();
    }
    if (dragKind_ == DragKind::PitchStick) {
        processor_.setPitchStick(0.0f);
        state_.pitchStick = 0.0f;
    }
    if (dragKind_ == DragKind::Button && dragIndex_ >= 0 && dragIndex_ < int(buttons_.size())) {
        processor_.setPanelButton(buttons_[size_t(dragIndex_)].hwBtnId, false);
        if (deferShiftRelease && shiftLatched_) releaseLatchedShift(true);
    }
    if (dragKind_ == DragKind::Encoder && deferShiftRelease && shiftLatched_) {
        releaseLatchedShift(true);
    }
    if (activeNote_ >= 0) {
        processor_.sendVirtualNote(activeNote_, false, 0);
        activeNote_ = -1;
    }
    dragKind_ = DragKind::None;
    dragIndex_ = -1;
    return hadDrag;
}

void Nl3Panel::releaseLatchedMorph() {
    if (latchedMorphBtnId_ < 0) return;
    processor_.setPanelButton(latchedMorphBtnId_, false);
    latchedMorphBtnId_ = -1;
}

void Nl3Panel::releaseLatchedShift(bool deferAfterCombo) {
    if (!shiftLatched_) return;
    shiftLatched_ = false;
    if (deferAfterCombo) {
        processor_.releaseShiftAfterCombo();
        return;
    }
    processor_.setPanelButton(nl3::hw::BTN_SHIFT, false);
}

void Nl3Panel::buildLayout() {
    encoders_.clear();
    pots_.clear();
    buttons_.clear();
    triWindows_.clear();
    statusLeds_.clear();
    utilBtns_.clear();
    staticBgDirty_ = true;

    topBarRect_    = { 0.0f, 0.0f, float(kLogicalW), 42.0f };
    topScopeRect_  = { 556.0f, 7.0f, 196.0f, 28.0f };
    topMeterLRect_ = { 778.0f, 10.0f, 178.0f, 9.0f };
    topMeterRRect_ = { 778.0f, 23.0f, 178.0f, 9.0f };

    // Right-aligned dark studio utility bar buttons
    struct UDef { const char* lbl; float w; };
    static constexpr UDef kUtilDefs[7] = {
        { "Load ROM",    78.0f },
        { "Import .syx", 82.0f },
        { "Init Sound",  78.0f },
        { "Init FM",     64.0f },
        { "Audition",    72.0f },
        { "Panic",       56.0f },
        { "Silicon",     66.0f }
    };
    float ux = float(kLogicalW) - 16.0f;
    for (int i = 6; i >= 0; --i) {
        ux -= kUtilDefs[i].w;
        utilBtns_.push_back({ kUtilDefs[i].lbl, i, { ux, 9.0f, kUtilDefs[i].w, 24.0f } });
        ux -= 6.0f;
    }

    auto addEnc = [&](const char* label, int encId, uint16_t ringBase,
                      RingColorMode mode, float x, float y, const char* paramId = nullptr) {
        encoders_.push_back({ label, encId, ringBase, mode, { x, y }, -0.6f, 0, paramId });
    };

    auto addBtn = [&](const char* label, const char* shiftSub, int btnId,
                      uint16_t ledId, float x, float y, float w, float h = 21.0f,
                      LedColor ledCol = LedColor::Red,
                      ButtonStyle style = ButtonStyle::Standard,
                      bool onDarkSlate = false,
                      bool latchable = false,
                      bool isMorphBtn = false) {
        buttons_.push_back({
            label, shiftSub, btnId, ledId, ledCol, style,
            onDarkSlate, latchable, isMorphBtn, { x, y, w, h }
        });
    };

    auto addLed = [&](uint16_t ledId, float x, float y, float r = 2.8f,
                      LedColor col = LedColor::Red, int morphBtnId = -1) {
        statusLeds_.push_back({ ledId, x, y, r, col, morphBtnId });
    };

    // =========================================================================
    // UPPER TIER LEFT: PERFORMANCE BAND (x: 42..736, y: 66..268)
    // =========================================================================
    pots_.push_back({ "MASTER", 0, 20.5f, true,  { 106.0f, 126.0f } });
    pots_.push_back({ "Rate",   1, 16.0f, false, { 364.0f, 122.0f } });
    pots_.push_back({ "Rate",   2, 16.0f, false, { 534.0f, 122.0f } });
    pots_.push_back({ "Detune", 3, 16.0f, false, { 696.0f, 122.0f } });

    // Col 1: MIDI In LED + ACTIVE DEVICE (BTN 63) + 5-LED OCTAVE SHIFT (BTN 58 / 34)
    addLed(nl3::hw::LED_MIDI_IN,    186.0f, 120.0f, 3.1f, LedColor::Red);

    addBtn("ACT", "", nl3::hw::BTN_ACTIVE_DEV, 0xFFFFu, 55.0f, 196.0f, 24.0f, 52.0f,
           LedColor::Green, ButtonStyle::Standard, true);
    addLed(nl3::hw::LED_ACT_PSTICK, 88.0f, 204.0f, 2.7f, LedColor::Green);
    addLed(nl3::hw::LED_ACT_SPEDAL, 88.0f, 222.0f, 2.7f, LedColor::Green);
    addLed(nl3::hw::LED_ACT_WHEEL,  88.0f, 240.0f, 2.7f, LedColor::Green);

    static constexpr uint16_t kOctLeds[5] = {
        nl3::hw::LED_OCT_M2, nl3::hw::LED_OCT_M1, nl3::hw::LED_OCT_0,
        nl3::hw::LED_OCT_P1, nl3::hw::LED_OCT_P2
    };
    for (int i = 0; i < 5; ++i) {
        addLed(kOctLeds[i], 148.0f + float(i) * 17.0f, 199.0f, 2.6f, LedColor::Green);
    }
    addBtn("OCT-", "", nl3::hw::BTN_OCT_DOWN, 0xFFFFu, 141.0f, 227.0f, 39.0f, 21.0f, LedColor::Green, ButtonStyle::Standard, true);
    addBtn("OCT+", "", nl3::hw::BTN_OCT_UP,   0xFFFFu, 184.0f, 227.0f, 39.0f, 21.0f, LedColor::Green, ButtonStyle::Standard, true);

    // Col 2: VIBRATO (BTN 60 -> Wheel 0x279 / A.Touch 0x281, Shift=Edit)
    addLed(nl3::hw::LED_VIB_WHEEL, 254.0f, 166.0f, 2.8f, LedColor::Red);
    addLed(nl3::hw::LED_VIB_AT,    254.0f, 190.0f, 2.8f, LedColor::Red);
    addBtn("VIB", "Edit", nl3::hw::BTN_VIBRATO, 0xFFFFu, 252.0f, 218.0f, 52.0f, 21.0f);

    // Col 3: ARPEGGIO (BTN 75 -> Run 0x27B, Clock 0x278 via Shift+Rate, Shift=Edit)
    addLed(nl3::hw::LED_ARP_CLOCK, 342.0f, 166.0f, 2.8f, LedColor::Red);
    addLed(nl3::hw::LED_ARP_RUN,   342.0f, 190.0f, 2.8f, LedColor::Red);
    addBtn("RUN", "Edit", nl3::hw::BTN_ARP_RUN, 0xFFFFu, 338.0f, 218.0f, 52.0f, 21.0f);

    // Col 4: KEYBOARD (Chord Mem BTN 52 / LED 0x282 + KB Hold BTN 38 / LED 0x289)
    addBtn("CHORD", "Stack", nl3::hw::BTN_CHORD_MEM, nl3::hw::LED_CHORD_MEM, 424.0f, 134.0f, 52.0f, 21.0f);
    addBtn("HOLD",  "Panic", nl3::hw::BTN_KB_HOLD,   nl3::hw::LED_KB_HOLD,   424.0f, 218.0f, 52.0f, 21.0f);

    // Col 5: GLIDE (BTN 53 -> On 0x292 / Auto 0x28A)
    addLed(nl3::hw::LED_GLIDE_ON,   512.0f, 166.0f, 2.8f, LedColor::Red);
    addLed(nl3::hw::LED_GLIDE_AUTO, 512.0f, 190.0f, 2.8f, LedColor::Red);
    addBtn("GLIDE", "", nl3::hw::BTN_GLIDE, 0xFFFFu, 508.0f, 218.0f, 52.0f, 21.0f);

    // Col 6: VOICE MODE (Mono BTN 61 / 0x293 + Lo 0x29D / Hi 0x283 + Legato BTN 54 / 0x27D)
    addBtn("MONO", "", nl3::hw::BTN_MONO, nl3::hw::LED_MONO, 590.0f, 134.0f, 52.0f, 21.0f);
    addLed(nl3::hw::LED_MONO_LO, 602.0f, 176.0f, 2.6f, LedColor::Red);
    addLed(nl3::hw::LED_MONO_HI, 630.0f, 176.0f, 2.6f, LedColor::Red);
    addBtn("LEGATO", "", nl3::hw::BTN_LEGATO, nl3::hw::LED_LEGATO, 590.0f, 218.0f, 52.0f, 21.0f);

    // Col 7: UNISON (BTN 62 / LED 0x29B)
    addBtn("UNISON", "", nl3::hw::BTN_UNISON, nl3::hw::LED_UNISON, 670.0f, 218.0f, 52.0f, 21.0f);

    // =========================================================================
    // UPPER TIER CENTER: DARK SLATE DISPLAY / PROGRAM / SLOTS / 4-WAY NAV (x: 746..1276)
    // =========================================================================
    lcdBezelRect_ = { 828.0f, 78.0f, 246.0f, 102.0f };
    dialCenter_   = { 1142.0f, 215.0f };

    addBtn("STORE", "",    nl3::hw::BTN_STORE,     nl3::hw::LED_STORE,     758.0f,  96.0f, 58.0f, 23.0f, LedColor::Red, ButtonStyle::StoreRed, true);
    addBtn("PERF",  "New", nl3::hw::BTN_PERF_MODE, nl3::hw::LED_PERF_MODE, 758.0f, 152.0f, 58.0f, 21.0f, LedColor::Red, ButtonStyle::Standard, true);
    addBtn("SPLIT", "Set", nl3::hw::BTN_KB_SPLIT,  nl3::hw::LED_KB_SPLIT,  758.0f, 216.0f, 58.0f, 21.0f, LedColor::Red, ButtonStyle::Standard, true);

    addBtn("SLOT A", "", nl3::hw::BTN_SLOT_A, nl3::hw::LED_SLOT_A,  828.0f, 216.0f, 56.0f, 23.0f, LedColor::Red, ButtonStyle::Slot, true);
    addBtn("SLOT B", "", nl3::hw::BTN_SLOT_B, nl3::hw::LED_SLOT_B,  891.0f, 216.0f, 56.0f, 23.0f, LedColor::Red, ButtonStyle::Slot, true);
    addBtn("SLOT C", "", nl3::hw::BTN_SLOT_C, nl3::hw::LED_SLOT_C,  954.0f, 216.0f, 56.0f, 23.0f, LedColor::Red, ButtonStyle::Slot, true);
    addBtn("SLOT D", "", nl3::hw::BTN_SLOT_D, nl3::hw::LED_SLOT_D, 1017.0f, 216.0f, 57.0f, 23.0f, LedColor::Red, ButtonStyle::Slot, true);

    // Authentic 4-way Hardware Navigator diamond directly above the Rotary Dial
    addBtn("^", "", nl3::hw::BTN_NAV_UP,    0xFFFFu, 1124.0f,  90.0f, 36.0f, 17.0f, LedColor::Red, ButtonStyle::Standard, true);
    addBtn("<", "", nl3::hw::BTN_NAV_LEFT,  0xFFFFu, 1089.0f, 110.0f, 33.0f, 19.0f, LedColor::Red, ButtonStyle::Standard, true);
    addBtn(">", "", nl3::hw::BTN_NAV_RIGHT, 0xFFFFu, 1162.0f, 110.0f, 33.0f, 19.0f, LedColor::Red, ButtonStyle::Standard, true);
    addBtn("v", "", nl3::hw::BTN_NAV_DOWN,  0xFFFFu, 1124.0f, 132.0f, 36.0f, 17.0f, LedColor::Red, ButtonStyle::Standard, true);

    // 4 System / Sound / MIDI / Clock menu buttons with real hardware LEDs on their left
    addBtn("CLOCK", "",        nl3::hw::BTN_CLOCK_MENU, 0xFFFFu, 1214.0f,  84.0f, 52.0f, 21.0f, LedColor::Red, ButtonStyle::Standard, true);
    addBtn("MIDI",  "Dump",    nl3::hw::BTN_MIDI_MENU,  0xFFFFu, 1214.0f, 128.0f, 52.0f, 21.0f, LedColor::Red, ButtonStyle::Standard, true);
    addBtn("SYNTH", "FM Init", nl3::hw::BTN_SYNTH_MENU, 0xFFFFu, 1214.0f, 172.0f, 52.0f, 21.0f, LedColor::Red, ButtonStyle::Standard, true);
    addBtn("SOUND", "Init",    nl3::hw::BTN_SOUND_MENU, 0xFFFFu, 1214.0f, 216.0f, 52.0f, 21.0f, LedColor::Red, ButtonStyle::Standard, true);
    addLed(nl3::hw::LED_CLOCK_MENU, 1205.0f,  94.5f, 2.7f, LedColor::Red);
    addLed(nl3::hw::LED_MIDI_MENU,  1205.0f, 138.5f, 2.7f, LedColor::Red);
    addLed(nl3::hw::LED_SYNTH_MENU, 1205.0f, 182.5f, 2.7f, LedColor::Red);
    addLed(nl3::hw::LED_SOUND_MENU, 1205.0f, 226.5f, 2.7f, LedColor::Red);

    // =========================================================================
    // LOWER TIER FAR LEFT: MORPH ASSIGN + MONITOR/COPY + RED SHIFT POCKET (x: 42..166)
    // =========================================================================
    addBtn("VEL",     "Clear", nl3::hw::BTN_MORPH_VEL,   0xFFFFu, 78.0f, 324.0f, 74.0f, 21.0f, LedColor::Green, ButtonStyle::Standard, true, true, true);
    addBtn("KBD",     "Clear", nl3::hw::BTN_MORPH_KB,    0xFFFFu, 78.0f, 378.0f, 74.0f, 21.0f, LedColor::Green, ButtonStyle::Standard, true, true, true);
    addBtn("A.T.",    "Clear", nl3::hw::BTN_MORPH_AT,    0xFFFFu, 78.0f, 432.0f, 74.0f, 21.0f, LedColor::Green, ButtonStyle::Standard, true, true, true);
    addBtn("WHL",     "Clear", nl3::hw::BTN_MORPH_WHEEL, 0xFFFFu, 78.0f, 486.0f, 74.0f, 21.0f, LedColor::Green, ButtonStyle::Standard, true, true, true);
    addBtn("MON/CPY", "Paste", nl3::hw::BTN_MONITOR,     0xFFFFu, 60.0f, 540.0f, 88.0f, 21.0f, LedColor::Red,   ButtonStyle::Standard, true);

    addLed(nl3::hw::LED_MORPH_VEL,   60.0f, 334.5f, 3.2f, LedColor::Green, nl3::hw::BTN_MORPH_VEL);
    addLed(nl3::hw::LED_MORPH_KB,    60.0f, 388.5f, 3.2f, LedColor::Green, nl3::hw::BTN_MORPH_KB);
    addLed(nl3::hw::LED_MORPH_AT,    60.0f, 442.5f, 3.2f, LedColor::Green, nl3::hw::BTN_MORPH_AT);
    addLed(nl3::hw::LED_MORPH_WHEEL, 60.0f, 496.5f, 3.2f, LedColor::Green, nl3::hw::BTN_MORPH_WHEEL);

    addBtn("SHIFT", "", nl3::hw::BTN_SHIFT, 0xFFFFu, 84.0f, 630.0f, 40.0f, 68.0f, LedColor::Amber, ButtonStyle::ShiftGrey, false, true, false);

    // =========================================================================
    // LOWER TIER COL 1: LFO 1 / LFO 2 / MOD ENV (x: 178..614)
    // =========================================================================
    // LFO 1
    addEnc("Rate",   nl3::hw::ENC_LFO1_RATE, 0x000, RingColorMode::AllRed,    234.0f, 354.0f, "lfo1Rate");
    addEnc("Amount", nl3::hw::ENC_LFO1_AMT,  0x0C0, RingColorMode::ZeroGreen, 560.0f, 354.0f, "lfo1Amt");
    triWindows_.push_back({ nl3::hw::GRP_LFO1_WAVE, { 326.0f, 342.0f } });
    triWindows_.push_back({ nl3::hw::GRP_LFO1_DEST, { 446.0f, 346.0f } });
    addBtn("WAVE", "", nl3::hw::BTN_LFO1_WAVE, 0xFFFFu, 300.0f, 374.0f, 52.0f, 20.0f);
    addBtn("DEST", "", nl3::hw::BTN_LFO1_DEST, 0xFFFFu, 420.0f, 374.0f, 52.0f, 20.0f);
    addLed(nl3::hw::LED_LFO1_CLK,  214.0f, 412.0f, 2.5f, LedColor::Red);
    addLed(nl3::hw::LED_LFO1_ENV,  302.0f, 412.0f, 2.5f, LedColor::Red);
    addLed(nl3::hw::LED_LFO1_KBS,  342.0f, 412.0f, 2.5f, LedColor::Red);
    addLed(nl3::hw::LED_LFO1_D1,   436.0f, 316.0f, 2.6f, LedColor::Green);
    addLed(nl3::hw::LED_LFO1_D2,   456.0f, 316.0f, 2.6f, LedColor::Green);
    addLed(nl3::hw::LED_LFO1_MONO, 428.0f, 412.0f, 2.5f, LedColor::Red);
    addLed(nl3::hw::LED_LFO1_INV,  540.0f, 412.0f, 2.5f, LedColor::Red);

    // LFO 2
    addEnc("Rate",   nl3::hw::ENC_LFO2_RATE, 0x030, RingColorMode::AllRed,    234.0f, 503.0f, "lfo2Rate");
    addEnc("Amount", nl3::hw::ENC_LFO2_AMT,  0x0F0, RingColorMode::ZeroGreen, 560.0f, 503.0f, "lfo2Amt");
    triWindows_.push_back({ nl3::hw::GRP_LFO2_WAVE, { 326.0f, 491.0f } });
    triWindows_.push_back({ nl3::hw::GRP_LFO2_DEST, { 446.0f, 495.0f } });
    addBtn("WAVE", "", nl3::hw::BTN_LFO2_WAVE, 0xFFFFu, 300.0f, 523.0f, 52.0f, 20.0f);
    addBtn("DEST", "", nl3::hw::BTN_LFO2_DEST, 0xFFFFu, 420.0f, 523.0f, 52.0f, 20.0f);
    addLed(nl3::hw::LED_LFO2_CLK,  214.0f, 561.0f, 2.5f, LedColor::Red);
    addLed(nl3::hw::LED_LFO2_ENV,  302.0f, 561.0f, 2.5f, LedColor::Red);
    addLed(nl3::hw::LED_LFO2_KBS,  342.0f, 561.0f, 2.5f, LedColor::Red);
    addLed(nl3::hw::LED_LFO2_D1,   436.0f, 465.0f, 2.6f, LedColor::Green);
    addLed(nl3::hw::LED_LFO2_D2,   456.0f, 465.0f, 2.6f, LedColor::Green);
    addLed(nl3::hw::LED_LFO2_MONO, 428.0f, 561.0f, 2.5f, LedColor::Red);
    addLed(nl3::hw::LED_LFO2_INV,  540.0f, 561.0f, 2.5f, LedColor::Red);

    // MOD ENV
    addEnc("Attack", nl3::hw::ENC_MOD_ENV_ATK, 0x060, RingColorMode::AllRed,    234.0f, 652.0f);
    addEnc("Decay",  nl3::hw::ENC_MOD_ENV_DCY, 0x090, RingColorMode::AllRed,    336.0f, 652.0f);
    addEnc("Amount", nl3::hw::ENC_MOD_ENV_AMT, 0x120, RingColorMode::ZeroGreen, 560.0f, 652.0f);
    triWindows_.push_back({ nl3::hw::GRP_MOD_ENV_DEST, { 446.0f, 644.0f } });
    addBtn("DEST", "", nl3::hw::BTN_MOD_ENV_DEST, 0xFFFFu, 420.0f, 672.0f, 52.0f, 20.0f);
    addLed(nl3::hw::LED_MOD_EXP, 222.0f, 710.0f, 2.5f, LedColor::Red);
    addLed(nl3::hw::LED_MOD_REL, 318.0f, 710.0f, 2.5f, LedColor::Red);
    addLed(nl3::hw::LED_MOD_D1,  436.0f, 614.0f, 2.6f, LedColor::Green);
    addLed(nl3::hw::LED_MOD_D2,  456.0f, 614.0f, 2.6f, LedColor::Green);
    addLed(nl3::hw::LED_MOD_REP, 424.0f, 710.0f, 2.5f, LedColor::Red);
    addLed(nl3::hw::LED_MOD_INV, 540.0f, 710.0f, 2.5f, LedColor::Red);

    // =========================================================================
    // LOWER TIER COL 2: OSC 1 & OSC 2 + 3-DIGIT PITCH 7-SEG + OSC MOD / MIX (x: 626..968)
    // =========================================================================
    sevenSegRect_ = { 776.0f, 319.0f, 94.0f, 42.0f };

    // OSC 1
    triWindows_.push_back({ nl3::hw::GRP_OSC1_WAVE, { 676.0f, 344.0f } });
    addBtn("WAVE", "", nl3::hw::BTN_OSC1_WAVE, 0xFFFFu, 648.0f, 384.0f, 56.0f, 20.0f);
    addLed(nl3::hw::LED_OSC1_SYNC, 648.0f, 417.0f, 2.6f, LedColor::Red);
    addEnc("Shape1", nl3::hw::ENC_OSC1_SHAPE, 0x150, RingColorMode::ZeroGreen, 676.0f, 522.0f, "osc1Shape");

    // OSC 2 (with real Partial No. / KBT Off button BTN 18!)
    addBtn("PART", "", nl3::hw::BTN_OSC2_PARTIAL, nl3::hw::LED_OSC2_PARTIAL, 735.0f, 336.0f, 33.0f, 22.0f, LedColor::Green);
    addLed(nl3::hw::LED_OSC2_KBT_OFF, 751.5f, 370.0f, 2.6f, LedColor::Red);

    triWindows_.push_back({ nl3::hw::GRP_OSC2_WAVE, { 918.0f, 344.0f } });
    addBtn("WAVE", "", nl3::hw::BTN_OSC2_WAVE, 0xFFFFu, 890.0f, 384.0f, 56.0f, 20.0f);
    addLed(nl3::hw::LED_OSC2_SYNC, 890.0f, 417.0f, 2.6f, LedColor::Red);
    addEnc("Coarse", nl3::hw::ENC_OSC_COARSE, 0x1B0, RingColorMode::CenterGreen, 818.0f, 428.0f);
    addEnc("Fine",   nl3::hw::ENC_OSC_FINE,   0x1E0, RingColorMode::CenterGreen, 818.0f, 530.0f);
    addEnc("Shape2", nl3::hw::ENC_OSC2_SHAPE, 0x210, RingColorMode::ZeroGreen,   918.0f, 522.0f, "osc2Shape");

    // Osc Mod (with real 2x3 triangular green LED window 0x1D0!) + Osc Mix
    addEnc("Modulation", nl3::hw::ENC_OSC_MOD, 0x180, RingColorMode::ZeroGreen, 676.0f, 662.0f, "oscMod");
    triWindows_.push_back({ nl3::hw::GRP_OSC_MOD, { 784.0f, 650.0f } });
    addBtn("MODE", "", nl3::hw::BTN_OSC_MOD_TYPE, 0xFFFFu, 758.0f, 684.0f, 52.0f, 20.0f);
    addEnc("Osc Mix", nl3::hw::ENC_OSC_MIX, 0x240, RingColorMode::AllRed, 908.0f, 662.0f, "oscMix");
    addLed(nl3::hw::LED_OSC_NOISE3, 888.0f, 709.0f, 2.5f, LedColor::Red);

    // =========================================================================
    // LOWER TIER COL 3: AMP ENV + OUTPUT OVER MULTI-FILTER (x: 980..1554)
    // =========================================================================
    addEnc("Attack",  nl3::hw::ENC_AMP_ATK, 0x010, RingColorMode::AllRed, 1044.0f, 354.0f, "ampAtk");
    addLed(nl3::hw::LED_AMP_EXP, 1032.0f, 412.0f, 2.5f, LedColor::Red);
    addEnc("Decay",   nl3::hw::ENC_AMP_DCY, 0x0A0, RingColorMode::AllRed, 1150.0f, 354.0f, "ampDcy");
    addEnc("Sustain", nl3::hw::ENC_AMP_SUS, 0x130, RingColorMode::AllRed, 1256.0f, 354.0f, "ampSus");
    addEnc("Release", nl3::hw::ENC_AMP_REL, 0x1C0, RingColorMode::AllRed, 1362.0f, 354.0f, "ampRel");
    addEnc("Level",   nl3::hw::ENC_GAIN,    0x220, RingColorMode::AllRed, 1494.0f, 354.0f);

    // Filter Envelope row (with real vertical VELOCITY button BTN 11 / LED 0x235!)
    addEnc("Attack",  nl3::hw::ENC_FLT_ATK,     0x040, RingColorMode::AllRed,    1044.0f, 500.0f, "fltAtk");
    addLed(nl3::hw::LED_FLT_EXP, 1032.0f, 558.0f, 2.5f, LedColor::Red);
    addEnc("Decay",   nl3::hw::ENC_FLT_DCY,     0x0D0, RingColorMode::AllRed,    1140.0f, 500.0f, "fltDcy");
    addEnc("Sustain", nl3::hw::ENC_FLT_SUS,     0x160, RingColorMode::AllRed,    1236.0f, 500.0f, "fltSus");
    addEnc("Release", nl3::hw::ENC_FLT_REL,     0x1F0, RingColorMode::AllRed,    1332.0f, 500.0f, "fltRel");
    addBtn("VEL", "", nl3::hw::BTN_FLT_VEL,     nl3::hw::LED_FLT_VEL, 1398.0f, 492.0f, 28.0f, 38.0f, LedColor::Green);
    addEnc("EnvAmt",  nl3::hw::ENC_FLT_ENV_AMT, 0x250, RingColorMode::ZeroGreen, 1494.0f, 500.0f, "fltEnvAmt");
    addLed(nl3::hw::LED_FLT_INV, 1474.0f, 558.0f, 2.5f, LedColor::Red);

    // Single Filter & Multi Filter row (with real 24/12/6dB LEDs + BOTH 2x3 windows + real KBT BTN 19!)
    addEnc("Frequency1", nl3::hw::ENC_FLT1_FREQ, 0x070, RingColorMode::AllRed, 1034.0f, 650.0f, "flt1Freq");

    addLed(nl3::hw::LED_FLT_SLOPE_24, 1104.0f, 618.0f, 2.7f, LedColor::Red);
    addLed(nl3::hw::LED_FLT_SLOPE_12, 1104.0f, 634.0f, 2.7f, LedColor::Red);
    addLed(nl3::hw::LED_FLT_SLOPE_6,  1104.0f, 650.0f, 2.7f, LedColor::Red);
    addBtn("SLOPE", "", nl3::hw::BTN_FLT_SLOPE, 0xFFFFu, 1096.0f, 676.0f, 46.0f, 20.0f);

    triWindows_.push_back({ nl3::hw::GRP_FLT_TYPE, { 1194.0f, 634.0f } });
    addBtn("TYPE", "", nl3::hw::BTN_FLT_TYPE, 0xFFFFu, 1170.0f, 676.0f, 48.0f, 20.0f);

    addEnc("Resonance", nl3::hw::ENC_FLT_RES, 0x100, RingColorMode::AllRed, 1290.0f, 650.0f, "fltRes");
    addBtn("KBT", "", nl3::hw::BTN_FLT_KB_TRK, nl3::hw::LED_FLT_KB_TRK, 1342.0f, 628.0f, 28.0f, 42.0f, LedColor::Green);
    addLed(nl3::hw::LED_FLT_OSC2_BYP, 1356.0f, 684.0f, 2.5f, LedColor::Red);

    addEnc("Freq2/Dist", nl3::hw::ENC_FLT2_FREQ, 0x190, RingColorMode::AllRed, 1418.0f, 650.0f, "flt2Freq");
    triWindows_.push_back({ nl3::hw::GRP_FLT_MULTI, { 1504.0f, 634.0f } });
    addBtn("MULTI", "", nl3::hw::BTN_FLT_MULTI, 0xFFFFu, 1480.0f, 676.0f, 48.0f, 20.0f);
    addLed(nl3::hw::LED_FLT2_ENV, 1484.0f, 709.0f, 2.5f, LedColor::Red);

    // =========================================================================
    // BOTTOM KEYBOARD & LEFT-HAND PERFORMANCE CHEEK
    // Staggered horizontal beechwood U-saddle Pitch Stick + Slim Stone Mod Wheel
    // =========================================================================
    addBtn("UNISON", "", kBtnUnisonEnsOn,    0xFFFFu, 1344.0f, 178.0f, 70.0f, 21.0f, LedColor::Red,   ButtonStyle::Standard, false, true, false);
    addBtn("ANALOG", "", kBtnUnisonEnsModel, 0xFFFFu, 1454.0f, 178.0f, 94.0f, 21.0f, LedColor::Green, ButtonStyle::Standard, false, true, false);
    pots_.push_back({ "Voices", 4, 13.5f, false, { 1372.0f, 229.0f } });
    pots_.push_back({ "Detune", 5, 13.5f, false, { 1445.0f, 229.0f } });
    pots_.push_back({ "Spread", 6, 13.5f, false, { 1518.0f, 229.0f } });

    pitchStickRect_ = {  56.0f, 774.0f,  96.0f,  36.0f };
    modWheelRect_   = { 190.0f, 795.0f,  24.0f, 126.0f };
    keybedRect_     = { 250.0f, 755.0f, 1320.0f, 191.0f };

    // Collapsible Silicon Hardware Inspector drawer
    inspectorRect_  = { 18.0f, 972.0f, float(kLogicalW) - 36.0f, 112.0f };
}

void Nl3Panel::resized() {}

float Nl3Panel::getPotValue(int potId) const {
    if (potId == 0) return state_.masterLevel;
    if (potId == 1) return state_.arpRate;
    if (potId == 2) return state_.glideRate;
    if (potId == 3) return state_.unisonAmt;
    static constexpr const char* kUniIds[3] = {
        "openam_unison_voices", "openam_unison_detune", "openam_unison_spread"
    };
    if (potId >= 4 && potId <= 6) {
        if (auto* p = processor_.apvts().getParameter(kUniIds[potId - 4]))
            return std::clamp(p->convertTo0to1(processor_.midiCc().valueFor(kUniIds[potId - 4])), 0.0f, 1.0f);
    }
    return 0.5f;
}

void Nl3Panel::setPotValue(int potId, float v) {
    const float clamped = std::clamp(v, 0.0f, 1.0f);
    if (potId == 0) { processor_.setMasterLevel(clamped); state_.masterLevel = clamped; return; }
    if (potId == 1) { processor_.setArpRate(clamped);     state_.arpRate = clamped;     return; }
    if (potId == 2) { processor_.setGlideRate(clamped);   state_.glideRate = clamped;   return; }
    if (potId == 3) { processor_.setUnisonAmt(clamped);   state_.unisonAmt = clamped;   return; }
    static constexpr const char* kUniIds[3] = {
        "openam_unison_voices", "openam_unison_detune", "openam_unison_spread"
    };
    if (potId >= 4 && potId <= 6) {
        if (auto* p = processor_.apvts().getParameter(kUniIds[potId - 4]))
            p->setValueNotifyingHost(clamped);
    }
}

void Nl3Panel::showUnisonModelMenu() {
    auto* modelP = dynamic_cast<juce::RangedAudioParameter*>(processor_.apvts().getParameter("openam_unison_model"));
    auto* bodyP  = dynamic_cast<juce::RangedAudioParameter*>(processor_.apvts().getParameter("openam_unison_body"));
    auto* vintP  = dynamic_cast<juce::RangedAudioParameter*>(processor_.apvts().getParameter("openam_unison_vintage"));
    if (modelP == nullptr) return;

    const int curModel = std::clamp(int(std::lround(processor_.apvts().getRawParameterValue("openam_unison_model")->load())), 0, 2);
    const bool bodyOn = bodyP == nullptr || processor_.apvts().getRawParameterValue("openam_unison_body")->load() >= 0.5f;
    const bool vintOn = vintP == nullptr || processor_.apvts().getRawParameterValue("openam_unison_vintage")->load() >= 0.5f;

    juce::PopupMenu menu;
    menu.addSectionHeader("Unison Circuit Model");
    menu.addItem(1, "Classic Digital", true, curModel == 0);
    menu.addItem(2, "Analog Ensemble (60% Detune)", true, curModel == 1);
    menu.addItem(3, "Analog Ensemble (Full Detune)", true, curModel == 2);
    menu.addSeparator();
    menu.addSectionHeader("Analog Character");
    menu.addItem(4, "Center Body Anchor (ZDF Low Split)", curModel > 0 && bodyP != nullptr, bodyOn);
    menu.addItem(5, "Vintage Card Drift & Trim", curModel > 0 && vintP != nullptr, vintOn);
    menu.addSeparator();
    menu.addItem(6, "Lock / MIDI CC...");

    juce::Rectangle<int> targetArea;
    for (const auto& btn : buttons_) {
        if (btn.hwBtnId == kBtnUnisonEnsModel) {
            targetArea = localAreaToGlobal(btn.bounds.toNearestInt());
            break;
        }
    }
    auto opts = juce::PopupMenu::Options()
        .withParentComponent(getTopLevelComponent())
        .withTargetComponent(this);
    if (!targetArea.isEmpty())
        opts = opts.withTargetScreenArea(targetArea);

    juce::Component::SafePointer<Nl3Panel> safeThis(this);
    menu.showMenuAsync(opts,
        [safeThis, modelP, bodyP, vintP, bodyOn, vintOn, targetArea](int choice) {
            if (safeThis == nullptr || choice <= 0) return;
            if (choice == 6) {
                safeThis->processor_.midiCc().showMenu(
                    std::vector<juce::String>{ "openam_unison_model", "openam_unison_body", "openam_unison_vintage" },
                    *safeThis, targetArea);
                return;
            }
            if (choice >= 1 && choice <= 3) {
                modelP->beginChangeGesture();
                modelP->setValueNotifyingHost(modelP->convertTo0to1(float(choice - 1)));
                modelP->endChangeGesture();
            } else if (choice == 4 && bodyP != nullptr) {
                bodyP->beginChangeGesture();
                bodyP->setValueNotifyingHost(bodyOn ? 0.0f : 1.0f);
                bodyP->endChangeGesture();
            } else if (choice == 5 && vintP != nullptr) {
                vintP->beginChangeGesture();
                vintP->setValueNotifyingHost(vintOn ? 0.0f : 1.0f);
                vintP->endChangeGesture();
            }
            safeThis->repaint();
        });
}

void Nl3Panel::openRomPicker() {
    fileChooser_ = std::make_unique<juce::FileChooser>(
        "Select Lead 3 OS ROM (.zip / .exe / .bin)",
        juce::File::getSpecialLocation(juce::File::userHomeDirectory).getChildFile("Downloads"),
        "*.zip;*.exe;*.bin");
    juce::Component::SafePointer<Nl3Panel> safeThis(this);
    fileChooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [safeThis](const juce::FileChooser& fc) {
            if (safeThis == nullptr) return;
            const auto f = fc.getResult();
            if (!f.existsAsFile()) return;
            safeThis->processor_.loadRomFromFile(f, true);
            safeThis->refreshState();
        });
}

void Nl3Panel::openSysexPicker() {
    fileChooser_ = std::make_unique<juce::FileChooser>(
        "Import Lead 3 Patch / Bank SysEx (.syx)",
        juce::File::getSpecialLocation(juce::File::userDocumentsDirectory),
        "*.syx;*.mid");
    juce::Component::SafePointer<Nl3Panel> safeThis(this);
    fileChooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [safeThis](const juce::FileChooser& fc) {
            if (safeThis == nullptr) return;
            const auto f = fc.getResult();
            if (!f.existsAsFile()) return;
            safeThis->processor_.importSysexFromFile(f);
            safeThis->refreshState();
        });
}

int Nl3Panel::hitTestKeybed(juce::Point<float> pos) const {
    if (!keybedRect_.contains(pos)) return -1;

    const float wkW = keybedRect_.getWidth() / float(kNumWhiteKeys);
    const float bkW = wkW * 0.62f;
    const float bkH = keybedRect_.getHeight() * 0.61f;

    int whiteIdx = 0;
    for (int i = 0; i < kNumKeys; ++i) {
        const int note = kFirstMidiNote + i;
        if (!isBlackKey(note)) {
            ++whiteIdx;
            continue;
        }
        const float bx = keybedRect_.getX() + float(whiteIdx) * wkW - bkW * 0.5f;
        if (juce::Rectangle<float>(bx, keybedRect_.getY(), bkW, bkH).contains(pos)) return note;
    }

    whiteIdx = 0;
    for (int i = 0; i < kNumKeys; ++i) {
        const int note = kFirstMidiNote + i;
        if (isBlackKey(note)) continue;
        const float wx = keybedRect_.getX() + float(whiteIdx) * wkW;
        if (juce::Rectangle<float>(wx, keybedRect_.getY(), wkW, keybedRect_.getHeight()).contains(pos)) return note;
        ++whiteIdx;
    }
    return -1;
}

int Nl3Panel::velocityForKeyPos(int midiNote, juce::Point<float> pos) const {
    const float keyH = isBlackKey(midiNote) ? (keybedRect_.getHeight() * 0.61f) : keybedRect_.getHeight();
    const float frac = std::clamp((pos.y - keybedRect_.getY()) / std::max(1.0f, keyH), 0.0f, 1.0f);
    return juce::roundToInt(58.0f + frac * 66.0f);
}

Nl3Panel::HoverState Nl3Panel::hitTestHover(juce::Point<float> pos) const {
    HoverState next;
    const auto utilIt = std::find_if(utilBtns_.begin(), utilBtns_.end(),
                                     [&](const UtilBtn& btn) { return btn.bounds.contains(pos); });
    if (utilIt != utilBtns_.end()) {
        next.util = int(utilIt - utilBtns_.begin());
        return next;
    }
    if (pos.getDistanceFrom(dialCenter_) <= kDialR + 6.0f) {
        next.dial = true;
        return next;
    }
    const auto encIt = std::find_if(encoders_.begin(), encoders_.end(),
                                    [&](const EncoderCtrl& enc) {
                                        return pos.getDistanceFrom(enc.center) <= kEncRingR + 6.0f;
                                    });
    if (encIt != encoders_.end()) {
        next.enc = int(encIt - encoders_.begin());
        return next;
    }
    const auto potIt = std::find_if(pots_.begin(), pots_.end(),
                                    [&](const PotCtrl& pot) {
                                        return pos.getDistanceFrom(pot.center) <= pot.radius + 7.0f;
                                    });
    if (potIt != pots_.end()) {
        next.pot = int(potIt - pots_.begin());
        return next;
    }
    const auto btnIt = std::find_if(buttons_.begin(), buttons_.end(),
                                    [&](const ButtonCtrl& btn) { return btn.bounds.contains(pos); });
    if (btnIt != buttons_.end()) {
        next.btn = int(btnIt - buttons_.begin());
    }
    return next;
}

void Nl3Panel::mouseMove(const juce::MouseEvent& e) {
    const HoverState next = hitTestHover(e.position);
    if (next == hover_) return;
    hover_ = next;
    if (onHoverInfo) {
        static constexpr const char* kPotParamIds[7] = {
            "masterLevel", "arpRate", "glideRate", "unisonAmt",
            "openam_unison_voices", "openam_unison_detune", "openam_unison_spread"
        };
        if (hover_.pot >= 0 && hover_.pot < int(pots_.size())) {
            const auto& pot = pots_[size_t(hover_.pot)];
            const int pid = std::clamp(pot.potId, 0, 6);
            const juce::String id(kPotParamIds[pid]);
            const float norm = getPotValue(pid);
            juce::String valStr = juce::String(juce::roundToInt(norm * 100.0f)) + "%";
            if (pid == 1) valStr = juce::String(juce::roundToInt(30.0f + norm * 210.0f)) + " BPM";
            if (pid == 4) valStr = juce::String(juce::roundToInt(2.0f + norm * 10.0f)) + " voices";
            if (pid == 5) valStr = juce::String(norm * 50.0f, 1) + " ct";
            onHoverInfo(pot.label, valStr, processor_.midiCc().assignment(id),
                        processor_.midiCc().isLocked(id), processor_.midiCc().isLearning(id),
                        "Drag to adjust, Shift fine, double-click reset, right-click for Lock/CC");
        } else if (hover_.enc >= 0 && hover_.enc < int(encoders_.size())) {
            const auto& enc = encoders_[size_t(hover_.enc)];
            if (enc.paramId != nullptr) {
                const juce::String id(enc.paramId);
                auto* param = processor_.apvts().getParameter(id);
                const juce::String valStr = param != nullptr
                    ? param->getText(param->convertTo0to1(processor_.midiCc().valueFor(id)), 32)
                    : juce::String("LED Ring Encoder");
                onHoverInfo(param != nullptr ? param->getName(64) : enc.label, valStr,
                            processor_.midiCc().assignment(id), processor_.midiCc().isLocked(id),
                            processor_.midiCc().isLearning(id),
                            "Drag or scroll encoder (Shift fine); right-click for MIDI Learn / Lock / CC");
            }
            if (enc.paramId == nullptr) {
                onHoverInfo(enc.label, "LED Ring Encoder", -1, false, false,
                            "Drag or scroll to adjust Lead 3 infinite encoder (Shift fine)");
            }
        } else if (hover_.btn >= 0 && hover_.btn < int(buttons_.size())) {
            const auto& b = buttons_[size_t(hover_.btn)];
            const char* desc = "Lead 3 front-panel hardware switch";
            const char* btnParamId = nullptr;
            if (b.hwBtnId == kBtnUnisonEnsOn) {
                desc = "Toggle multi-voice Analog Unison Ensemble stage; right-click for MIDI Learn / Lock / CC";
                btnParamId = "openam_unison_on";
            }
            if (b.hwBtnId == kBtnUnisonEnsModel)
                desc = "Click to cycle Classic / Analog 60% / Analog Full; right-click for Body & Vintage menu";
            if (b.hwBtnId == nl3::hw::BTN_SLOT_A || b.hwBtnId == nl3::hw::BTN_SLOT_B
                || b.hwBtnId == nl3::hw::BTN_SLOT_C || b.hwBtnId == nl3::hw::BTN_SLOT_D) {
                desc = "Select active slot (A-D); right-click for MIDI Learn / Lock / CC";
                btnParamId = "activeSlot";
            }
            const int cc = btnParamId != nullptr ? processor_.midiCc().assignment(btnParamId) : -1;
            const bool locked = btnParamId != nullptr && processor_.midiCc().isLocked(btnParamId);
            const bool learning = btnParamId != nullptr && processor_.midiCc().isLearning(btnParamId);
            onHoverInfo(b.label, b.shiftSub.isNotEmpty() ? ("Shift: " + b.shiftSub) : "", cc, locked, learning, desc);
        } else if (hover_.util >= 0 && hover_.util < int(utilBtns_.size())) {
            const auto& ub = utilBtns_[size_t(hover_.util)];
            const char* desc = ub.id == 0 ? "Load Lead 3 OS v1.20 firmware image (.exe, .bin, or .zip)"
                             : ub.id == 1 ? "Import Lead 3 SysEx patch or MIDI dump (.syx / .mid)"
                             : ub.id == 2 ? "Initialize basic sawtooth sound (Shift + Sound)"
                             : ub.id == 3 ? "Initialize FM sound (Shift + Synth)"
                             : ub.id == 4 ? "Toggle C minor 9th audition chord"
                             : ub.id == 5 ? "All Notes Off (MIDI Panic)"
                                          : "Toggle Silicon Hardware Inspector (MC68331 + 6x DSP56362)";
            onHoverInfo(ub.label, "", -1, false, false, desc);
        } else if (hover_.dial) {
            onHoverInfo("Program / Data Dial", "Rotary", -1, false, false, "Drag or scroll to step programs / menu values");
        } else {
            onHoverInfo({}, {}, -1, false, false, {});
        }
    }
    repaint();
}

void Nl3Panel::mouseExit(const juce::MouseEvent&) {
    const HoverState cleared;
    if (hover_ == cleared) return;
    hover_ = cleared;
    if (onHoverInfo) onHoverInfo({}, {}, -1, false, false, {});
    repaint();
}

void Nl3Panel::mouseDoubleClick(const juce::MouseEvent& e) {
    if (e.mods.isPopupMenu() || e.mods.isRightButtonDown() || e.mods.isMiddleButtonDown() || e.mods.isAltDown()) return;
    releaseActiveDrag(false);
    const auto p = e.position;
    static constexpr float kPotDefaults[7] = { 0.90f, 0.38f, 0.16f, 0.25f, 0.20f, 0.28f, 0.75f };
    static constexpr const char* kPotParamIds[7] = {
        "masterLevel", "arpRate", "glideRate", "unisonAmt",
        "openam_unison_voices", "openam_unison_detune", "openam_unison_spread"
    };
    for (const auto& pot : pots_) {
        if (p.getDistanceFrom(pot.center) > pot.radius + 7.0f) continue;
        const int pid = std::clamp(pot.potId, 0, 6);
        processor_.midiCc().clearOverride(kPotParamIds[pid]);
        processor_.uiBeginParamGesture(kPotParamIds[pid]);
        setPotValue(pid, kPotDefaults[pid]);
        processor_.uiEndParamGesture(kPotParamIds[pid]);
        repaint();
        return;
    }
    if (modWheelRect_.expanded(10.0f, 6.0f).contains(p)) {
        processor_.midiCc().clearOverride("modWheel");
        processor_.uiBeginParamGesture("modWheel");
        processor_.setModWheel(0.0f);
        processor_.uiEndParamGesture("modWheel");
        state_.modWheel = 0.0f;
        repaint();
    }
}

void Nl3Panel::mouseDown(const juce::MouseEvent& e) {
    const auto p = e.position;
    static constexpr const char* kPotParamIds[7] = {
        "masterLevel", "arpRate", "glideRate", "unisonAmt",
        "openam_unison_voices", "openam_unison_detune", "openam_unison_spread"
    };
    if (e.mods.isPopupMenu() || e.mods.isAltDown()) {
        for (const auto& pot : pots_) {
            if (p.getDistanceFrom(pot.center) <= pot.radius + 7.0f) {
                const auto potArea = juce::Rectangle<float>(pot.radius * 2.0f, pot.radius * 2.0f).withCentre(pot.center);
                processor_.midiCc().showMenu(kPotParamIds[std::clamp(pot.potId, 0, 6)], *this,
                                             localAreaToGlobal(potArea).toNearestInt());
                return;
            }
        }
        for (const auto& enc : encoders_) {
            if (enc.paramId != nullptr && p.getDistanceFrom(enc.center) <= kEncRingR + 6.0f) {
                const auto encArea = juce::Rectangle<float>(kEncRingR * 2.0f, kEncRingR * 2.0f).withCentre(enc.center);
                processor_.midiCc().showMenu(enc.paramId, *this, localAreaToGlobal(encArea).toNearestInt());
                return;
            }
        }
        for (const auto& btn : buttons_) {
            if (!btn.bounds.contains(p)) continue;
            if (btn.hwBtnId == kBtnUnisonEnsModel) {
                showUnisonModelMenu();
                return;
            }
            if (btn.hwBtnId == kBtnUnisonEnsOn) {
                processor_.midiCc().showMenu("openam_unison_on", *this, localAreaToGlobal(btn.bounds).toNearestInt());
                return;
            }
            if (btn.hwBtnId == nl3::hw::BTN_SLOT_A || btn.hwBtnId == nl3::hw::BTN_SLOT_B
                || btn.hwBtnId == nl3::hw::BTN_SLOT_C || btn.hwBtnId == nl3::hw::BTN_SLOT_D) {
                processor_.midiCc().showMenu("activeSlot", *this, localAreaToGlobal(btn.bounds).toNearestInt());
                return;
            }
        }
        if (pitchStickRect_.expanded(6.0f).contains(p)) {
            processor_.midiCc().showMenu("pitchStick", *this, localAreaToGlobal(pitchStickRect_).toNearestInt());
            return;
        }
        if (modWheelRect_.expanded(10.0f, 6.0f).contains(p)) {
            processor_.midiCc().showMenu("modWheel", *this, localAreaToGlobal(modWheelRect_).toNearestInt());
            return;
        }
        return;
    }
    if (e.mods.isRightButtonDown() || e.mods.isMiddleButtonDown()) return;
    const bool clearedPriorDrag = releaseActiveDrag(false);
    dragLastX_ = p.x;
    dragLastY_ = p.y;
    dragAccum_ = 0.0f;

    for (const auto& ub : utilBtns_) {
        if (!ub.bounds.contains(p)) continue;
        if (ub.id == 0) openRomPicker();
        if (ub.id == 1) openSysexPicker();
        if (ub.id == 2) processor_.triggerInitSound(false);
        if (ub.id == 3) processor_.triggerInitSound(true);
        if (ub.id == 4) processor_.triggerAuditionChord(!state_.auditionOn);
        if (ub.id == 5) processor_.sendAllNotesOff();
        if (ub.id == 6) setInspectorVisible(!showInspector_);
        return;
    }

    for (size_t i = 0; i < encoders_.size(); ++i) {
        if (p.getDistanceFrom(encoders_[i].center) <= kEncRingR + 6.0f) {
            dragKind_ = DragKind::Encoder;
            dragIndex_ = int(i);
            return;
        }
    }

    if (p.getDistanceFrom(dialCenter_) <= kDialR + 6.0f) {
        dragKind_ = DragKind::Dial;
        return;
    }

    for (size_t i = 0; i < pots_.size(); ++i) {
        if (p.getDistanceFrom(pots_[i].center) <= pots_[i].radius + 7.0f) {
            dragKind_ = DragKind::Pot;
            dragIndex_ = int(i);
            activeGestureParamId_ = kPotParamIds[std::clamp(pots_[i].potId, 0, 6)];
            processor_.uiBeginParamGesture(activeGestureParamId_);
            return;
        }
    }

    if (pitchStickRect_.expanded(6.0f).contains(p)) {
        dragKind_ = DragKind::PitchStick;
        const float norm = std::clamp(((p.x - pitchStickRect_.getCentreX()) / (pitchStickRect_.getWidth() * 0.36f)), -1.0f, 1.0f);
        processor_.setPitchStick(norm);
        state_.pitchStick = norm;
        repaint();
        return;
    }

    if (modWheelRect_.expanded(10.0f, 6.0f).contains(p)) {
        dragKind_ = DragKind::ModWheel;
        activeGestureParamId_ = "modWheel";
        processor_.uiBeginParamGesture(activeGestureParamId_);
        const float norm = 1.0f - std::clamp((p.y - modWheelRect_.getY() - 16.0f) / (modWheelRect_.getHeight() - 32.0f), 0.0f, 1.0f);
        processor_.setModWheel(norm);
        state_.modWheel = norm;
        repaint();
        return;
    }

    for (size_t i = 0; i < buttons_.size(); ++i) {
        const auto& btn = buttons_[i];
        if (!btn.bounds.contains(p)) continue;

        if (btn.hwBtnId == kBtnUnisonEnsOn) {
            if (auto* param = processor_.apvts().getParameter("openam_unison_on")) {
                const bool on = processor_.apvts().getRawParameterValue("openam_unison_on")->load() >= 0.5f;
                param->beginChangeGesture();
                param->setValueNotifyingHost(on ? 0.0f : 1.0f);
                param->endChangeGesture();
            }
            repaint();
            return;
        }
        if (btn.hwBtnId == kBtnUnisonEnsModel) {
            if (auto* param = dynamic_cast<juce::RangedAudioParameter*>(processor_.apvts().getParameter("openam_unison_model"))) {
                const int cur = std::clamp(int(std::lround(processor_.apvts().getRawParameterValue("openam_unison_model")->load())), 0, 2);
                param->beginChangeGesture();
                param->setValueNotifyingHost(param->convertTo0to1(float((cur + 1) % 3)));
                param->endChangeGesture();
            }
            repaint();
            return;
        }

        if (btn.hwBtnId == nl3::hw::BTN_SHIFT) {
            shiftLatched_ = !shiftLatched_;
            processor_.setPanelButton(nl3::hw::BTN_SHIFT, shiftLatched_);
            repaint();
            return;
        }

        // Shift + Morph button performs a momentary hardware Clear Morph Group combo!
        if (btn.isMorphBtn && !shiftLatched_) {
            const bool wasThisLatched = (latchedMorphBtnId_ == btn.hwBtnId);
            releaseLatchedMorph();
            if (!wasThisLatched) {
                latchedMorphBtnId_ = btn.hwBtnId;
                processor_.setPanelButton(btn.hwBtnId, true);
            }
            repaint();
            return;
        }

        if (btn.isMorphBtn && shiftLatched_) {
            releaseLatchedMorph();
        }

        dragKind_ = DragKind::Button;
        dragIndex_ = int(i);
        processor_.setPanelButton(btn.hwBtnId, true);
        repaint();
        return;
    }

    const int note = hitTestKeybed(p);
    if (note >= 0) {
        dragKind_ = DragKind::Keybed;
        activeNote_ = note;
        processor_.sendVirtualNote(note, true, velocityForKeyPos(note, p));
        repaint();
        return;
    }
    if (clearedPriorDrag) repaint();
}

void Nl3Panel::mouseDrag(const juce::MouseEvent& e) {
    const auto p = e.position;
    const float dy = dragLastY_ - p.y;
    const float dx = p.x - dragLastX_;
    dragLastX_ = p.x;
    dragLastY_ = p.y;
    const bool fine = e.mods.isShiftDown() || e.mods.isCommandDown();

    if (dragKind_ == DragKind::Encoder && dragIndex_ >= 0 && dragIndex_ < int(encoders_.size())) {
        const float pxPerStep = fine ? 5.5f : 1.8f;
        dragAccum_ += dy;
        const int steps = static_cast<int>(std::trunc(dragAccum_ / pxPerStep));
        if (steps == 0) return;
        dragAccum_ -= float(steps) * pxPerStep;
        auto& enc = encoders_[size_t(dragIndex_)];
        const int stepDir = (steps > 0) ? 1 : -1;
        // OS v1.20 quadrature decoder ($1220A0): 1 step per transition, 1 extra transition on reversal
        const int transitions = steps + ((enc.lastDir != 0 && stepDir != enc.lastDir) ? stepDir : 0);
        enc.lastDir = stepDir;
        enc.visualAngle += float(steps) * 0.14f;
        processor_.turnEncoder(enc.hwEncId, transitions);
        repaint();
        return;
    }

    if (dragKind_ == DragKind::Dial) {
        const float pxPerStep = fine ? 14.0f : 7.0f;
        dragAccum_ += (dy + dx * 0.5f);
        const int steps = static_cast<int>(std::trunc(dragAccum_ / pxPerStep));
        if (steps == 0) return;
        dragAccum_ -= float(steps) * pxPerStep;
        dialAngle_ += float(steps) * 0.22f;
        processor_.turnDial(steps);
        repaint();
        return;
    }

    if (dragKind_ == DragKind::Pot && dragIndex_ >= 0 && dragIndex_ < int(pots_.size())) {
        const float sens = fine ? 0.002f : 0.006f;
        const int potId = pots_[size_t(dragIndex_)].potId;
        setPotValue(potId, getPotValue(potId) + dy * sens);
        repaint();
        return;
    }

    if (dragKind_ == DragKind::PitchStick) {
        const float scale = fine ? 2.5f : 1.0f;
        const float norm = std::clamp(((p.x - pitchStickRect_.getCentreX()) / (pitchStickRect_.getWidth() * 0.36f * scale)), -1.0f, 1.0f);
        processor_.setPitchStick(norm);
        state_.pitchStick = norm;
        repaint();
        return;
    }

    if (dragKind_ == DragKind::ModWheel) {
        const float norm = 1.0f - std::clamp((p.y - modWheelRect_.getY() - 16.0f) / (modWheelRect_.getHeight() - 32.0f), 0.0f, 1.0f);
        processor_.setModWheel(norm);
        state_.modWheel = norm;
        repaint();
        return;
    }

    if (dragKind_ == DragKind::Keybed) {
        const int note = hitTestKeybed(p);
        if (note == activeNote_) return;
        if (activeNote_ >= 0) processor_.sendVirtualNote(activeNote_, false, 0);
        activeNote_ = note;
        if (activeNote_ >= 0) processor_.sendVirtualNote(activeNote_, true, velocityForKeyPos(activeNote_, p));
        repaint();
    }
}

void Nl3Panel::mouseUp(const juce::MouseEvent& e) {
    if (e.mods.isRightButtonDown() && !e.mods.isLeftButtonDown())
        return;
    if (releaseActiveDrag(true)) repaint();
}

void Nl3Panel::mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) {
    if (!scrollWheelEnabled_ || dragKind_ != DragKind::None) return;
    const auto p = e.position;
    int dir = 0;
    if (wheel.deltaY > 0.0f) dir = 1;
    if (wheel.deltaY < 0.0f) dir = -1;
    if (dir == 0) return;

    for (size_t i = 0; i < encoders_.size(); ++i) {
        if (p.getDistanceFrom(encoders_[i].center) > kEncRingR + 6.0f) continue;
        auto& enc = encoders_[i];
        const int transitions = dir + ((enc.lastDir != 0 && dir != enc.lastDir) ? dir : 0);
        enc.lastDir = dir;
        enc.visualAngle += float(dir) * 0.20f;
        processor_.turnEncoder(enc.hwEncId, transitions);
        repaint();
        return;
    }
    if (p.getDistanceFrom(dialCenter_) <= kDialR + 6.0f) {
        dialAngle_ += float(dir) * 0.30f;
        processor_.turnDial(dir);
        repaint();
        return;
    }
    for (size_t i = 0; i < pots_.size(); ++i) {
        if (p.getDistanceFrom(pots_[i].center) > pots_[i].radius + 7.0f) continue;
        const float step = (pots_[i].potId == 4) ? 0.10f : 0.05f;
        setPotValue(pots_[i].potId, getPotValue(pots_[i].potId) + float(dir) * step);
        repaint();
        return;
    }
    if (modWheelRect_.expanded(10.0f, 6.0f).contains(p)) {
        const float next = std::clamp(state_.modWheel + float(dir) * 0.05f, 0.0f, 1.0f);
        processor_.uiBeginParamGesture("modWheel");
        processor_.setModWheel(next);
        processor_.uiEndParamGesture("modWheel");
        state_.modWheel = next;
        repaint();
    }
}

bool Nl3Panel::isInterestedInFileDrag(const juce::StringArray& files) {
    for (const auto& f : files) {
        const auto lo = f.toLowerCase();
        if (lo.endsWith(".zip") || lo.endsWith(".exe") || lo.endsWith(".bin") || lo.endsWith(".syx")) {
            return true;
        }
    }
    return false;
}

void Nl3Panel::fileDragEnter(const juce::StringArray&, int, int) { dragHoverFile_ = true; repaint(); }
void Nl3Panel::fileDragExit(const juce::StringArray&) { dragHoverFile_ = false; repaint(); }
void Nl3Panel::filesDropped(const juce::StringArray& files, int, int) {
    dragHoverFile_ = false;
    for (const auto& path : files) {
        const juce::File f(path);
        if (path.toLowerCase().endsWith(".syx")) {
            processor_.importSysexFromFile(f);
            continue;
        }
        processor_.loadRomFromFile(f, true);
    }
    refreshState();
}

void Nl3Panel::ensureStaticBackground(float physicalScale) {
    // Quantize Retina/HiDPI scale to 0.25x steps (1.0x..2.5x) so static text & vectors stay razor-sharp
    const float qScale = std::clamp(std::round(physicalScale * 4.0f) * 0.25f, 1.0f, 2.5f);
    const int targetW = juce::roundToInt(float(kLogicalW) * qScale);
    const int targetH = juce::roundToInt(float(kLogicalHBase) * qScale);

    if (!staticBgDirty_ && staticBg_.getWidth() == targetW && staticBg_.getHeight() == targetH
        && std::fabs(staticBgScale_ - qScale) < 0.01f) {
        return;
    }

    staticBg_ = juce::Image(juce::Image::ARGB, targetW, targetH, true);
    juce::Graphics g(staticBg_);
    g.addTransform(juce::AffineTransform::scale(qScale));
    paintStaticFaceplate(g);
    staticBgScale_ = qScale;
    staticBgDirty_ = false;
}

void Nl3Panel::paintStaticFaceplate(juce::Graphics& g) {
    const float deckY = topBarRect_.getBottom();
    const float cheekH = float(kLogicalHBase) - deckY - 10.0f;

    // 1. Satin mahogany wooden end cheeks flanking the entire synthesizer & keybed
    drawWoodEndCheek(g, { 0.0f, deckY, 26.0f, cheekH }, true);
    drawWoodEndCheek(g, { float(kLogicalW) - 26.0f, deckY, 26.0f, cheekH }, false);

    // 2. Iconic Signal Red powder-coated metal body (faceplate + left-hand performance cheek)
    drawPowderCoatedRed(g, { 26.0f, deckY, float(kLogicalW) - 52.0f, 702.0f });
    drawPowderCoatedRed(g, { 26.0f, 744.0f, 222.0f, 206.0f });

    // 3. Rear-edge jack silkscreen legends along the top red lip
    struct Jack { float x; const char* label; };
    static constexpr Jack kJacks[10] = {
        { 106.0f, "HEADPHONES" }, { 230.0f, "OUT A" }, { 348.0f, "OUT B (MONO)" },
        { 470.0f, "OUT C" }, { 574.0f, "OUT D" }, { 762.0f, "MIDI IN" },
        { 878.0f, "MIDI OUT" }, { 998.0f, "MIDI THRU" }, { 1180.0f, "CONTROL PEDAL" },
        { 1390.0f, "SUSTAIN PEDAL" }
    };
    for (const auto& j : kJacks) {
        g.setColour(juce::Colour(Palette::kInkWhite).withAlpha(0.50f));
        g.drawLine(j.x, deckY + 2.0f, j.x, deckY + 7.0f, 1.1f);
        drawPanelCaption(g, j.label, { j.x - 56.0f, deckY + 7.5f, 112.0f, 13.0f },
                         9.0f, Palette::kInkWhite, Face::ArchivoCond, juce::Justification::centred, 0.02f);
    }

    // Corner recessed Phillips chassis screws
    drawChassisScrew(g, 35.0f, 54.0f, 5.0f);
    drawChassisScrew(g, float(kLogicalW) - 35.0f, 54.0f, 5.0f);
    drawChassisScrew(g, 35.0f, 732.0f, 5.0f);
    drawChassisScrew(g, float(kLogicalW) - 35.0f, 732.0f, 5.0f);

    // 4. Upper-Left Steel Blue-Grey Performance Band (x: 42..736, y: 66..268)
    {
        const juce::Rectangle<float> perfBand(42.0f, 66.0f, 694.0f, 202.0f);
        g.setColour(juce::Colour(Palette::kSlateBorder));
        g.fillRoundedRectangle(perfBand.expanded(2.0f), 9.0f);
        juce::ColourGradient grad(juce::Colour(Palette::kModuleGreyHi), perfBand.getX(), perfBand.getY(),
                                  juce::Colour(Palette::kModuleGreyLo), perfBand.getX(), perfBand.getBottom(), false);
        g.setGradientFill(grad);
        g.fillRoundedRectangle(perfBand, 7.5f);
        shadeSurface(g, perfBand, false);

        // Dark vertical column dividers
        static constexpr float kDivX[6] = { 234.0f, 319.0f, 407.0f, 491.0f, 575.0f, 655.0f };
        g.setColour(juce::Colour(Palette::kSlateMid));
        for (float dx : kDivX) {
            g.fillRect(dx, 68.0f, 2.5f, 198.0f);
        }

        // Column 1: MASTER LEVEL + MIDI IN + ACTIVE DEVICE + OCTAVE SHIFT
        drawPanelCaption(g, "MASTER LEVEL", { 46.0f, 72.0f, 132.0f, 15.0f }, 10.2f, Palette::kInkWhite, Face::Michroma);
        drawPanelCaption(g, "MIDI IN", { 160.0f, 131.0f, 52.0f, 12.0f }, 8.5f, Palette::kInkWhite, Face::ArchivoCond);

        const juce::Rectangle<float> actBox(49.0f, 174.0f, 82.0f, 86.0f);
        g.setColour(juce::Colour(Palette::kSlateDeep));
        g.fillRoundedRectangle(actBox, 5.0f);
        g.setColour(juce::Colour(Palette::kAmber).withAlpha(0.85f));
        g.drawRoundedRectangle(actBox, 5.0f, 1.3f);
        drawPanelCaption(g, "ACTIVE DEV", { 51.0f, 177.0f, 78.0f, 12.0f }, 7.8f, Palette::kAmber, Face::Michroma);
        drawPanelCaption(g, "P.Stick", { 95.0f, 198.0f, 34.0f, 12.0f }, 8.0f, Palette::kInkWhite, Face::ArchivoCond, juce::Justification::centredLeft);
        drawPanelCaption(g, "S.Pedal", { 95.0f, 216.0f, 34.0f, 12.0f }, 8.0f, Palette::kInkWhite, Face::ArchivoCond, juce::Justification::centredLeft);
        drawPanelCaption(g, "Wheel",   { 95.0f, 234.0f, 34.0f, 12.0f }, 8.0f, Palette::kInkShiftSlate, Face::ArchivoCond, juce::Justification::centredLeft);

        const juce::Rectangle<float> octBox(136.0f, 174.0f, 92.0f, 86.0f);
        g.setColour(juce::Colour(Palette::kSlateDeep));
        g.fillRoundedRectangle(octBox, 5.0f);
        g.setColour(juce::Colour(Palette::kAmber).withAlpha(0.85f));
        g.drawRoundedRectangle(octBox, 5.0f, 1.3f);
        drawPanelCaption(g, "OCTAVE", { 138.0f, 177.0f, 88.0f, 12.0f }, 8.4f, Palette::kAmber, Face::Michroma);
        static constexpr const char* kOctLbls[5] = { "-2", "-1", "0", "+1", "+2" };
        for (int i = 0; i < 5; ++i) {
            const float lx = 148.0f + float(i) * 17.0f;
            drawPanelCaption(g, kOctLbls[i], { lx - 9.0f, 206.0f, 18.0f, 11.0f }, 7.8f, Palette::kInkMuted, Face::ArchivoCond);
        }

        // Amber header bars across columns 2..7
        struct PerfCol { float x; float w; const char* title; };
        static constexpr PerfCol kCols[6] = {
            { 240.0f, 75.0f, "VIBRATO" },
            { 325.0f, 78.0f, "ARPEGGIO" },
            { 413.0f, 74.0f, "KEYBOARD" },
            { 497.0f, 74.0f, "GLIDE" },
            { 581.0f, 70.0f, "VOICE" },
            { 661.0f, 70.0f, "UNISON" }
        };
        for (const auto& col : kCols) {
            drawAmberSubBar(g, { col.x, 72.0f, col.w, 17.0f }, col.title);
        }

        drawVibratoIcon(g, { 278.0f, 122.0f });
        drawPanelCaption(g, "Wheel",   { 262.0f, 160.0f, 48.0f, 12.0f }, 8.6f, Palette::kInkWhite, Face::ArchivoCond, juce::Justification::centredLeft);
        drawPanelCaption(g, "A.Touch", { 262.0f, 184.0f, 48.0f, 12.0f }, 8.6f, Palette::kInkWhite, Face::ArchivoCond, juce::Justification::centredLeft);

        drawPanelCaption(g, "Clock", { 350.0f, 160.0f, 44.0f, 12.0f }, 8.6f, Palette::kInkShiftGrey, Face::ArchivoCond, juce::Justification::centredLeft);
        drawPanelCaption(g, "Run",   { 350.0f, 184.0f, 44.0f, 12.0f }, 8.6f, Palette::kInkWhite,     Face::ArchivoCond, juce::Justification::centredLeft);

        drawPanelCaption(g, "On",   { 520.0f, 160.0f, 44.0f, 12.0f }, 8.6f, Palette::kInkWhite, Face::ArchivoCond, juce::Justification::centredLeft);
        drawPanelCaption(g, "Auto", { 520.0f, 184.0f, 44.0f, 12.0f }, 8.6f, Palette::kInkWhite, Face::ArchivoCond, juce::Justification::centredLeft);

        drawPanelCaption(g, "Lo", { 590.0f, 182.0f, 24.0f, 11.0f }, 8.2f, Palette::kInkShiftGrey, Face::ArchivoCond);
        drawPanelCaption(g, "Hi", { 618.0f, 182.0f, 24.0f, 11.0f }, 8.2f, Palette::kInkShiftGrey, Face::ArchivoCond);
    }

    // 5. Upper-Center Dark Navy-Slate Program & Display Module (x: 746..1276, y: 66..268)
    {
        const juce::Rectangle<float> progBox(746.0f, 66.0f, 530.0f, 202.0f);
        g.setColour(juce::Colour(Palette::kSlateBorder));
        g.fillRoundedRectangle(progBox.expanded(2.0f), 9.0f);
        juce::ColourGradient grad(juce::Colour(Palette::kSlateHi), progBox.getX(), progBox.getY(),
                                  juce::Colour(Palette::kSlateDeep), progBox.getX(), progBox.getBottom(), false);
        g.setGradientFill(grad);
        g.fillRoundedRectangle(progBox, 7.5f);
        shadeSurface(g, progBox, false);

        drawPanelCaption(g, "NAVIGATOR", { 1088.0f, 72.0f, 108.0f, 13.0f },
                         8.8f, Palette::kAmber, Face::ArchivoSemi, juce::Justification::centred, 0.05f);
        drawPanelCaption(g, "DATA", { 1124.0f, 113.0f, 36.0f, 13.0f },
                         7.6f, Palette::kInkShiftSlate, Face::ArchivoCond);
        drawPanelCaption(g, "PROGRAM / DATA", { 1088.0f, 159.0f, 108.0f, 12.0f },
                         8.4f, Palette::kAmber, Face::ArchivoSemi, juce::Justification::centred, 0.04f);
        drawPanelCaption(g, "SLOTS", { 828.0f, 187.0f, 246.0f, 13.0f },
                         8.8f, Palette::kInkShiftSlate, Face::Michroma, juce::Justification::centred, 0.08f);
    }

    // 6. Upper-Right Signal Red Brand Expanse + ANALOG UNISON Module (x: 1330..1560)
    {
        drawPanelCaption(g, "OPENAM", { 1330.0f, 66.0f, 230.0f, 13.0f }, 9.4f,
                         Palette::kInkWhite, Face::Michroma, juce::Justification::centred, 0.28f);

        const juce::Rectangle<float> titleRect(1330.0f, 79.0f, 230.0f, 32.0f);
        g.setFont(makeFont(Face::JostSemi, 27.5f, 0.04f));
        g.setColour(juce::Colours::black.withAlpha(0.34f));
        g.drawText("LEAD 3", titleRect.translated(1.4f, 1.8f), juce::Justification::centred, false);
        g.setColour(juce::Colour(0xFFF6F8FAu));
        g.drawText("LEAD 3", titleRect, juce::Justification::centred, false);

        const juce::Rectangle<float> emuBadge(1338.0f, 114.0f, 214.0f, 20.0f);
        g.setColour(juce::Colour(0xFF140C0Eu).withAlpha(0.50f));
        g.fillRoundedRectangle(emuBadge, 4.0f);
        g.setColour(juce::Colour(0xFFF6F8FAu).withAlpha(0.74f));
        g.drawRoundedRectangle(emuBadge.reduced(0.6f), 4.0f, 1.0f);
        drawPanelCaption(g, "OpenAM-NL3-HW  |  HARDWARE", emuBadge, 9.2f, Palette::kInkWhite, Face::JostMed,
                         juce::Justification::centred, 0.07f);

        drawModuleFrame(g, { 1330.0f, 142.0f, 230.0f, 126.0f }, "ANALOG UNISON", 142.0f);
    }

    // 7. Authentic Black Horizontal Fold Seam dividing Upper and Lower Tiers
    g.setColour(juce::Colour(0xFF10080Au));
    g.fillRect(26.0f, 274.0f, float(kLogicalW) - 52.0f, 4.5f);
    g.setColour(juce::Colours::white.withAlpha(0.14f));
    g.fillRect(26.0f, 278.5f, float(kLogicalW) - 52.0f, 1.2f);

    // 8. Lower Dark Lexan Surround stepping around the iconic Lower-Left Red SHIFT Pocket
    {
        juce::Path surround;
        constexpr float r = 8.5f;
        constexpr float xL = 38.0f;
        constexpr float xShiftR = 170.0f;
        constexpr float xR = 1564.0f;
        constexpr float yTop = 282.0f;
        constexpr float yPocketTop = 590.0f;
        constexpr float yBot = 742.0f;

        surround.startNewSubPath(xL + r, yTop);
        surround.lineTo(xR - r, yTop);
        surround.quadraticTo(xR, yTop, xR, yTop + r);
        surround.lineTo(xR, yBot - r);
        surround.quadraticTo(xR, yBot, xR - r, yBot);
        surround.lineTo(xShiftR + r, yBot);
        surround.quadraticTo(xShiftR, yBot, xShiftR, yBot - r);
        surround.lineTo(xShiftR, yPocketTop + r);
        surround.quadraticTo(xShiftR, yPocketTop, xShiftR - r, yPocketTop);
        surround.lineTo(xL + r, yPocketTop);
        surround.quadraticTo(xL, yPocketTop, xL, yPocketTop - r);
        surround.lineTo(xL, yTop + r);
        surround.quadraticTo(xL, yTop, xL + r, yTop);
        surround.closeSubPath();

        g.setColour(juce::Colour(Palette::kSlateBorder));
        g.strokePath(surround, juce::PathStrokeType(3.0f));
        juce::ColourGradient botSlate(juce::Colour(Palette::kSlateHi), xL, yTop,
                                      juce::Colour(Palette::kSlateDeep), xL, yBot, false);
        g.setGradientFill(botSlate);
        g.fillPath(surround);
    }

    // 9. Lower-Left MORPH ASSIGN Framed Container + Red Pocket SHIFT Captions
    {
        const juce::Rectangle<float> morphBox(44.0f, 288.0f, 120.0f, 294.0f);
        g.setColour(juce::Colour(Palette::kSlateDeep));
        g.fillRoundedRectangle(morphBox, 8.0f);
        g.setColour(juce::Colour(Palette::kAmber));
        g.drawRoundedRectangle(morphBox.reduced(1.2f), 8.0f, 2.2f);
        drawPanelCaption(g, "MORPH", { 46.0f, 293.0f, 116.0f, 13.0f }, 9.8f, Palette::kAmber, Face::Michroma);
        drawPanelCaption(g, "ASSIGN", { 46.0f, 306.0f, 116.0f, 13.0f }, 9.2f, Palette::kAmber, Face::Michroma);

        drawPanelCaption(g, "SHIFT", { 44.0f, 608.0f, 120.0f, 16.0f }, 11.2f, Palette::kInkWhite, Face::Michroma);
        drawPanelCaption(g, "LATCH / ALT", { 44.0f, 706.0f, 120.0f, 13.0f }, 8.6f, 0xFFFFD8C8u, Face::ArchivoCond);
    }

    // 10. Sound-Engine Steel-Grey Modules Framed in Warm Ochre-Gold
    drawModuleFrame(g, { 178.0f, 288.0f, 436.0f, 142.0f }, "LFO 1", 84.0f);
    drawModuleFrame(g, { 178.0f, 437.0f, 436.0f, 142.0f }, "LFO 2", 84.0f);
    drawModuleFrame(g, { 178.0f, 586.0f, 436.0f, 142.0f }, "MOD ENV", 112.0f);

    // Unified OSC 1 / OSC 2 / Osc Mod / Osc Mix module
    drawModuleFrame(g, { 626.0f, 288.0f, 342.0f, 440.0f }, "OSC 1", 78.0f);
    g.setColour(juce::Colour(Palette::kAmber));
    g.fillRect(726.0f, 288.0f, 2.4f, 314.0f);
    {
        juce::Path tab;
        tab.startNewSubPath(727.0f, 304.5f);
        tab.lineTo(727.0f, 288.0f);
        tab.lineTo(811.0f, 288.0f);
        tab.lineTo(805.5f, 304.5f);
        tab.closeSubPath();
        g.setColour(juce::Colour(Palette::kAmber));
        g.fillPath(tab);
        drawPanelCaption(g, "OSC 2", { 733.0f, 288.5f, 70.0f, 16.0f }, 10.6f,
                         Palette::kInkShiftGrey, Face::Michroma, juce::Justification::centredLeft);
    }
    drawAmberSubBar(g, { 632.0f, 602.0f, 212.0f, 16.0f }, "Osc Mod");
    drawAmberSubBar(g, { 852.0f, 602.0f, 110.0f, 16.0f }, "Osc Mix");
    g.setColour(juce::Colour(Palette::kAmber));
    g.fillRect(847.0f, 602.0f, 2.4f, 124.0f);

    drawModuleFrame(g, { 980.0f,  288.0f, 444.0f, 142.0f }, "AMP ENV", 110.0f);
    drawModuleFrame(g, { 1434.0f, 288.0f, 120.0f, 142.0f }, "OUTPUT",  92.0f);
    drawModuleFrame(g, { 980.0f,  437.0f, 574.0f, 291.0f }, "FILTER",  92.0f);

    // 11. Static Vector Silkscreen Icons & Legends inside Modules
    drawLfoWaveIcons(g, { 326.0f, 342.0f });
    drawLfoWaveIcons(g, { 326.0f, 491.0f });
    drawOscWaveIcons(g, { 676.0f, 344.0f });
    drawOscWaveIcons(g, { 918.0f, 344.0f });
    drawMultiFilterIcons(g, { 1504.0f, 634.0f });

    // Destination legends flanking all 3 Dest 2x3 windows + 1/2 indicators + Shift legends
    drawDestWindowLabels(g, 446.0f, 346.0f, "SHAPE", "FILTER", "OSC", "OSCMOD", "OSCMIX", "AMP");
    drawDestWindowLabels(g, 446.0f, 495.0f, "SHAPE", "FILTER", "OSC", "OSCMOD", "RES",    "PAN");
    drawDestWindowLabels(g, 446.0f, 644.0f, "SHAPE", "FILTER", "OSC", "OSCMOD", "OSCMIX", "LFO1");

    static constexpr float kDestRowY[3] = { 304.0f, 453.0f, 602.0f };
    for (float dy : kDestRowY) {
        drawPanelCaption(g, "1", { 430.0f, dy, 12.0f, 10.0f }, 8.0f, Palette::kInkWhite, Face::ArchivoSemi);
        drawPanelCaption(g, "2", { 450.0f, dy, 12.0f, 10.0f }, 8.0f, Palette::kInkWhite, Face::ArchivoSemi);
    }

    // LFO 1 / LFO 2 / MOD ENV Shift silkscreen labels beside their real hardware LEDs
    drawPanelCaption(g, "Clock",  { 221.0f, 406.0f, 36.0f, 12.0f }, 8.2f, Palette::kInkShiftGrey, Face::ArchivoCond, juce::Justification::centredLeft);
    drawPanelCaption(g, "Env",    { 309.0f, 406.0f, 24.0f, 12.0f }, 8.2f, Palette::kInkShiftGrey, Face::ArchivoCond, juce::Justification::centredLeft);
    drawPanelCaption(g, "KBS",    { 349.0f, 406.0f, 28.0f, 12.0f }, 8.2f, Palette::kInkShiftGrey, Face::ArchivoCond, juce::Justification::centredLeft);
    drawPanelCaption(g, "Mono",   { 435.0f, 406.0f, 36.0f, 12.0f }, 8.2f, Palette::kInkShiftGrey, Face::ArchivoCond, juce::Justification::centredLeft);
    drawPanelCaption(g, "Invert", { 547.0f, 406.0f, 38.0f, 12.0f }, 8.2f, Palette::kInkShiftGrey, Face::ArchivoCond, juce::Justification::centredLeft);

    drawPanelCaption(g, "Clock",  { 221.0f, 555.0f, 36.0f, 12.0f }, 8.2f, Palette::kInkShiftGrey, Face::ArchivoCond, juce::Justification::centredLeft);
    drawPanelCaption(g, "Env",    { 309.0f, 555.0f, 24.0f, 12.0f }, 8.2f, Palette::kInkShiftGrey, Face::ArchivoCond, juce::Justification::centredLeft);
    drawPanelCaption(g, "KBS",    { 349.0f, 555.0f, 28.0f, 12.0f }, 8.2f, Palette::kInkShiftGrey, Face::ArchivoCond, juce::Justification::centredLeft);
    drawPanelCaption(g, "Mono",   { 435.0f, 555.0f, 36.0f, 12.0f }, 8.2f, Palette::kInkShiftGrey, Face::ArchivoCond, juce::Justification::centredLeft);
    drawPanelCaption(g, "Invert", { 547.0f, 555.0f, 38.0f, 12.0f }, 8.2f, Palette::kInkShiftGrey, Face::ArchivoCond, juce::Justification::centredLeft);

    drawExpCurveIcon(g, { 237.0f, 710.0f });
    drawPanelCaption(g, "Release", { 325.0f, 704.0f, 44.0f, 12.0f }, 8.2f, Palette::kInkShiftGrey, Face::ArchivoCond, juce::Justification::centredLeft);
    drawPanelCaption(g, "Repeat",  { 431.0f, 704.0f, 42.0f, 12.0f }, 8.2f, Palette::kInkShiftGrey, Face::ArchivoCond, juce::Justification::centredLeft);
    drawPanelCaption(g, "Invert",  { 547.0f, 704.0f, 38.0f, 12.0f }, 8.2f, Palette::kInkShiftGrey, Face::ArchivoCond, juce::Justification::centredLeft);

    // OSC 1 & 2 pills, labels, and Noise Filter icons
    drawPanelCaption(g, "Sync", { 655.0f, 411.0f, 26.0f, 12.0f }, 8.2f, Palette::kInkShiftGrey, Face::ArchivoCond, juce::Justification::centredLeft);
    drawDarkPill(g, { 684.0f, 410.0f, 26.0f, 13.0f }, "FM");
    drawDarkPill(g, { 653.0f, 567.0f, 46.0f, 13.0f }, "FM Amt");

    drawPanelCaption(g, "Sync", { 897.0f, 411.0f, 26.0f, 12.0f }, 8.2f, Palette::kInkShiftGrey, Face::ArchivoCond, juce::Justification::centredLeft);
    drawDarkPill(g, { 926.0f, 410.0f, 26.0f, 13.0f }, "FM");
    drawDarkPill(g, { 895.0f, 567.0f, 46.0f, 13.0f }, "FM Amt");

    drawPanelCaption(g, "KBT Off", { 730.0f, 376.0f, 41.0f, 11.0f }, 7.6f, Palette::kInkShiftGrey, Face::ArchivoCond);
    drawPanelCaption(g, "Pitch",   { 776.0f, 305.0f, 94.0f, 13.0f }, 9.4f, Palette::kInkWhite,     Face::ArchivoSemi);
    drawDarkPill(g, { 773.0f, 365.0f, 45.0f, 14.0f }, "Carrier");
    drawDarkPill(g, { 822.0f, 365.0f, 54.0f, 14.0f }, "Modulator");
    drawNoiseFilterIcons(g, { 818.0f, 530.0f }, kEncRingR + 3.5f);
    drawPanelCaption(g, "NoiseSel", { 792.0f, 570.0f, 52.0f, 11.0f }, 8.0f, Palette::kInkShiftGrey, Face::ArchivoCond);

    // Authentic radial calibration scale numbers around calibrated encoders (270-deg sweep -135..+135)
    constexpr float kScaleR = kEncRingR + 12.5f;
    const std::initializer_list<std::pair<float, const char*>> kLfoRateScale = {
        { -135.0f, "34s" }, { -96.0f, "6s" }, { -58.0f, "2s" }, { -19.0f, "2Hz" },
        { 19.0f, "8Hz" }, { 58.0f, "30Hz" }, { 96.0f, "100" }, { 135.0f, "540" }
    };
    const std::initializer_list<std::pair<float, const char*>> kEnvTimeScale = {
        { -135.0f, "0" }, { -96.0f, "5m" }, { -58.0f, "50m" }, { -19.0f, ".3s" },
        { 19.0f, "1.5" }, { 58.0f, "5s" }, { 96.0f, "15s" }, { 135.0f, "45s" }
    };
    const std::initializer_list<std::pair<float, const char*>> kZeroToTenScale = {
        { -135.0f, "0" }, { -96.0f, "2" }, { -58.0f, "4" }, { 0.0f, "5" },
        { 58.0f, "6" }, { 96.0f, "8" }, { 135.0f, "10" }
    };
    const std::initializer_list<std::pair<float, const char*>> kFreqScale = {
        { -135.0f, "12" }, { -96.0f, "45" }, { -58.0f, "120" }, { -19.0f, "300" },
        { 19.0f, "800" }, { 58.0f, "2k" }, { 96.0f, "6k" }, { 135.0f, "20k" }
    };

    drawEncoderScale(g, { 234.0f, 354.0f }, kScaleR, kLfoRateScale);
    drawEncoderScale(g, { 560.0f, 354.0f }, kScaleR, kZeroToTenScale);
    drawEncoderScale(g, { 234.0f, 503.0f }, kScaleR, kLfoRateScale);
    drawEncoderScale(g, { 560.0f, 503.0f }, kScaleR, kZeroToTenScale);
    drawEncoderScale(g, { 234.0f, 652.0f }, kScaleR, kEnvTimeScale);
    drawEncoderScale(g, { 336.0f, 652.0f }, kScaleR, kEnvTimeScale);
    drawEncoderScale(g, { 560.0f, 652.0f }, kScaleR, kZeroToTenScale);
    drawEncoderScale(g, { 676.0f, 662.0f }, kScaleR, kZeroToTenScale);

    drawEncoderScale(g, { 1044.0f, 354.0f }, kScaleR, kEnvTimeScale);
    drawEncoderScale(g, { 1150.0f, 354.0f }, kScaleR, kEnvTimeScale);
    drawEncoderScale(g, { 1256.0f, 354.0f }, kScaleR, kZeroToTenScale);
    drawEncoderScale(g, { 1362.0f, 354.0f }, kScaleR, kEnvTimeScale);
    drawEncoderScale(g, { 1494.0f, 354.0f }, kScaleR, kZeroToTenScale);

    drawEncoderScale(g, { 1044.0f, 500.0f }, kScaleR, kEnvTimeScale);
    drawEncoderScale(g, { 1140.0f, 500.0f }, kScaleR, kEnvTimeScale);
    drawEncoderScale(g, { 1236.0f, 500.0f }, kScaleR, kZeroToTenScale);
    drawEncoderScale(g, { 1332.0f, 500.0f }, kScaleR, kEnvTimeScale);
    drawEncoderScale(g, { 1494.0f, 500.0f }, kScaleR, kZeroToTenScale);

    drawEncoderScale(g, { 1034.0f, 650.0f }, kScaleR, kFreqScale);
    drawEncoderScale(g, { 1290.0f, 650.0f }, kScaleR, kZeroToTenScale);
    drawEncoderScale(g, { 1418.0f, 650.0f }, kScaleR, kFreqScale);

    // Osc Mod 2x3 legends + Osc Mix captions & Noise3 Shift label
    drawDestWindowLabels(g, 784.0f, 650.0f, "FILT", "DIST", "DM", "FM", "DFM", "RM", 28.0f, 28.0f);
    drawPanelCaption(g, "Osc1",   { 856.0f, 684.0f, 28.0f, 11.0f }, 8.0f, Palette::kInkWhite, Face::ArchivoCond);
    drawPanelCaption(g, "Osc2",   { 932.0f, 684.0f, 28.0f, 11.0f }, 8.0f, Palette::kInkWhite, Face::ArchivoCond);
    drawPanelCaption(g, "Noise3", { 895.0f, 703.0f, 44.0f, 12.0f }, 8.2f, Palette::kInkShiftGrey, Face::ArchivoCond, juce::Justification::centredLeft);

    // AMP ENV & FILTER ADSR silhouettes, Exp icons, Invert icon, and Single/Multi Filter bars
    drawAdsrIcon(g, { 1202.0f, 300.0f }, false);
    drawExpCurveIcon(g, { 1047.0f, 412.0f });
    drawAdsrIcon(g, { 1202.0f, 449.0f }, false);
    drawExpCurveIcon(g, { 1047.0f, 558.0f });
    drawPanelCaption(g, "Velocity", { 1384.0f, 533.0f, 56.0f, 12.0f }, 8.3f, Palette::kInkWhite, Face::ArchivoCond);
    drawAdsrIcon(g, { 1498.0f, 558.0f }, true);

    drawFilterCutoffIcon(g, { 996.0f, 608.0f });
    drawFilterResIcon(g,    { 1254.0f, 608.0f });

    drawAmberSubBar(g, { 1094.0f, 580.0f, 146.0f, 16.0f }, "Single Filter");
    drawPanelCaption(g, "24dB", { 1112.0f, 612.0f, 32.0f, 12.0f }, 8.1f, Palette::kInkWhite, Face::ArchivoCond, juce::Justification::centredLeft);
    drawPanelCaption(g, "12dB", { 1112.0f, 628.0f, 32.0f, 12.0f }, 8.1f, Palette::kInkWhite, Face::ArchivoCond, juce::Justification::centredLeft);
    drawPanelCaption(g, "6dB",  { 1112.0f, 644.0f, 32.0f, 12.0f }, 8.1f, Palette::kInkWhite, Face::ArchivoCond, juce::Justification::centredLeft);
    drawDestWindowLabels(g, 1194.0f, 634.0f, "BP", "HP", "LP", "BR", "CLS", "DST", 22.0f, 26.0f);

    drawPanelCaption(g, "Osc2Byp", { 1331.0f, 693.0f, 50.0f, 11.0f }, 7.8f, Palette::kInkShiftGrey, Face::ArchivoCond);

    drawAmberSubBar(g, { 1384.0f, 580.0f, 164.0f, 16.0f }, "Multi Filter");
    drawPanelCaption(g, "Filt.Env", { 1491.0f, 703.0f, 48.0f, 12.0f }, 8.2f, Palette::kInkShiftGrey, Face::ArchivoCond, juce::Justification::centredLeft);

    // Subtle silkscreen tagline right-aligned on dark bottom lip
    drawPanelCaption(g, "ADVANCED SUBTRACTIVE SYNTHESIZER", { 1190.0f, 728.5f, 364.0f, 13.0f },
                     8.6f, Palette::kInkWhite, Face::Michroma, juce::Justification::centredRight, 0.14f);

    // 12. Left-Hand Cheek Overlay: Dark Slate Lexan + Iconic Diagonal Red Corner Slash
    {
        juce::Path cheekLexan;
        constexpr float x0 = 36.0f;
        constexpr float x1 = 242.0f;
        constexpr float y0 = 746.0f;
        constexpr float yDiagLeft = 892.0f;
        constexpr float yDiagRight = 938.0f;
        constexpr float r = 7.0f;

        cheekLexan.startNewSubPath(x0 + r, y0);
        cheekLexan.lineTo(x1 - r, y0);
        cheekLexan.quadraticTo(x1, y0, x1, y0 + r);
        cheekLexan.lineTo(x1, yDiagRight - r);
        cheekLexan.quadraticTo(x1, yDiagRight, x1 - r, yDiagRight - 1.5f);
        cheekLexan.lineTo(x0 + r, yDiagLeft + 1.5f);
        cheekLexan.quadraticTo(x0, yDiagLeft, x0, yDiagLeft - r);
        cheekLexan.lineTo(x0, y0 + r);
        cheekLexan.quadraticTo(x0, y0, x0 + r, y0);
        cheekLexan.closeSubPath();

        g.setColour(juce::Colour(Palette::kSlateBorder));
        g.strokePath(cheekLexan, juce::PathStrokeType(2.2f));
        juce::ColourGradient cheekGrad(juce::Colour(Palette::kSlateHi), x0, y0,
                                       juce::Colour(Palette::kSlateDeep), x0, yDiagRight, false);
        g.setGradientFill(cheekGrad);
        g.fillPath(cheekLexan);

        g.setColour(juce::Colours::white.withAlpha(0.08f));
        g.strokePath(cheekLexan, juce::PathStrokeType(0.9f));

        // Crisp staggered Pitch Stick & Mod Wheel silkscreen labels
        drawPanelCaption(g, "Pitch Stick", { 56.0f, 756.0f, 96.0f, 14.0f }, 9.8f, Palette::kInkWhite, Face::ArchivoSemi);
        drawPanelCaption(g, "Mod Wheel",   { 168.0f, 777.0f, 68.0f, 14.0f }, 9.4f, Palette::kInkWhite, Face::ArchivoSemi);
    }
}

void Nl3Panel::paintTopBar(juce::Graphics& g) {
    juce::ColourGradient barGrad(juce::Colour(Palette::kTopBarHi), 0.0f, 0.0f,
                                 juce::Colour(Palette::kTopBarLo), 0.0f, topBarRect_.getBottom(), false);
    g.setGradientFill(barGrad);
    g.fillRect(topBarRect_);
    g.setColour(juce::Colour(Palette::kTopBarBorder));
    g.drawHorizontalLine(int(topBarRect_.getBottom()) - 1, 0.0f, float(kLogicalW));

    // Monogram red plugin badge
    const juce::Rectangle<float> badge(14.0f, 8.0f, 124.0f, 26.0f);
    juce::ColourGradient badgeGrad(juce::Colour(Palette::kPanelRedHi), badge.getX(), badge.getY(),
                                   juce::Colour(Palette::kPanelRedLo), badge.getX(), badge.getBottom(), false);
    g.setGradientFill(badgeGrad);
    g.fillRoundedRectangle(badge, 4.5f);
    g.setColour(juce::Colours::white.withAlpha(0.25f));
    g.drawRoundedRectangle(badge, 4.5f, 0.85f);
    drawPanelCaption(g, "OpenAM-NL3-HW", badge, 12.2f, 0xFFFFFFFFu, Face::JostSemi);

    // Hardware ROM & 6-DSP status pill
    const juce::Rectangle<float> pill(148.0f, 8.0f, 396.0f, 26.0f);
    g.setColour(juce::Colour(0xFF0A0B0Eu));
    g.fillRoundedRectangle(pill, 13.0f);
    g.setColour(juce::Colour(0xFF292D38u));
    g.drawRoundedRectangle(pill, 13.0f, 1.0f);

    const bool ready = state_.hw.romLoaded && state_.hw.allDspsRunning;
    const juce::Colour dotCol(ready ? 0xFF4CF082u : 0xFFFFA838u);
    g.setColour(dotCol.withAlpha(0.32f));
    g.fillEllipse(pill.getX() + 8.0f, pill.getCentreY() - 6.0f, 12.0f, 12.0f);
    g.setColour(dotCol);
    g.fillEllipse(pill.getX() + 11.0f, pill.getCentreY() - 3.0f, 6.0f, 6.0f);

    juce::String statusTxt = "No ROM Loaded - Click Load ROM or drop OS .zip";
    if (state_.hw.romLoaded) {
        statusTxt = "Lead 3 " + juce::String(state_.hw.romVersion) + "  |  MC68331 + 6x DSP56362";
    }
    if (state_.statusToast.isNotEmpty()) {
        statusTxt = state_.statusToast;
    }
    g.setColour(juce::Colour(ready ? 0xFFC8EBD2u : 0xFFFFD59Cu));
    g.setFont(makeFont(Face::Mono, 10.6f));
    g.drawText(statusTxt, pill.reduced(26.0f, 0.0f).withTrimmedRight(10.0f), juce::Justification::centredLeft, true);

    // Compact live stereo oscilloscope & L/R peak ladder integrated into dark top studio bar
    drawOscilloscope(g, topScopeRect_, state_.hw.scopeL, state_.hw.scopeR, 3.6f);
    drawPanelCaption(g, "L", { 762.0f, 9.0f, 14.0f, 11.0f }, 8.8f, 0xFF9EA6B4u, Face::Mono);
    drawPanelCaption(g, "R", { 762.0f, 22.0f, 14.0f, 11.0f }, 8.8f, 0xFF9EA6B4u, Face::Mono);
    drawSegmentedMeter(g, topMeterLRect_, state_.hw.outputPeakL * 3.8f, 20);
    drawSegmentedMeter(g, topMeterRRect_, state_.hw.outputPeakR * 3.8f, 20);

    // Flat studio toolbar buttons
    for (size_t i = 0; i < utilBtns_.size(); ++i) {
        const auto& ub = utilBtns_[i];
        const bool active = (ub.id == 4 && state_.auditionOn) || (ub.id == 6 && showInspector_);
        uint32_t topHex = 0xFF252831u;
        uint32_t botHex = 0xFF191B22u;
        if (hover_.util == int(i)) { topHex = 0xFF343844u; botHex = 0xFF242730u; }
        if (active) { topHex = Palette::kPanelRedHi; botHex = Palette::kPanelRedLo; }

        juce::ColourGradient bg(juce::Colour(topHex), ub.bounds.getX(), ub.bounds.getY(),
                                juce::Colour(botHex), ub.bounds.getX(), ub.bounds.getBottom(), false);
        g.setGradientFill(bg);
        g.fillRoundedRectangle(ub.bounds, 4.5f);
        g.setColour(active ? juce::Colour(0xFFFF7A6Cu).withAlpha(0.75f) : juce::Colour(0xFF424756u));
        g.drawRoundedRectangle(ub.bounds, 4.5f, 0.9f);
        drawPanelCaption(g, ub.label, ub.bounds, 10.6f, 0xFFFFFFFFu, Face::ArchivoSemi);
    }
}

void Nl3Panel::paintDynamicDisplaysAndBrandLeds(juce::Graphics& g) {
    // 1. 2x16 HD44780 LCD with iconic beveled Signal-Red frame
    drawHd44780Lcd(g, lcdBezelRect_, state_.hw.lcdRaw0, state_.hw.lcdRaw1,
                   state_.hw.lcdCgram, state_.hw.romLoaded);

    // 2. 3-Digit Red 7-Segment Pitch LED Display inside OSC 2 (dark when unbooted)
    if (state_.hw.romLoaded)
        paintLedBloom(g, sevenSegRect_.getCentreX(), sevenSegRect_.getCentreY(),
                      sevenSegRect_.getWidth() * 1.15f, BloomTint::Red, 0.32f);
    g.setColour(juce::Colour(0xFF0E0608u));
    g.fillRoundedRectangle(sevenSegRect_.expanded(1.5f), 4.5f);
    g.setColour(juce::Colour(0xFF1C0A0Eu));
    g.fillRoundedRectangle(sevenSegRect_, 3.5f);
    g.setColour(juce::Colours::white.withAlpha(0.12f));
    g.drawRoundedRectangle(sevenSegRect_, 3.5f, 0.85f);

    for (int d = 0; d < 3; ++d) {
        const juce::Rectangle<float> dr(sevenSegRect_.getX() + 11.0f + float(d) * 26.5f,
                                        sevenSegRect_.getY() + 6.0f, 18.0f, 30.0f);
        const uint8_t segVal = state_.hw.romLoaded ? state_.hw.sevenSegRaw[size_t(d)] : 0xFFu;
        drawSevenSegDigit(g, dr, segVal);
    }

    // 3. Large smooth-skirt Program / Data Rotary Dial
    drawMasterDial(g, dialCenter_.x, dialCenter_.y, kDialR, dialAngle_,
                   hover_.dial, dragKind_ == DragKind::Dial);

    // 4. Tasteful vertical 6x DSP56362 silicon activity micro-LEDs on upper-right red zone
    for (int i = 0; i < 6; ++i) {
        const float ly = 96.0f + float(i) * 24.0f;
        const bool active = state_.hw.dspActivity[size_t(i)] > 0.002f;
        drawLedDot(g, 1296.0f, ly, 3.0f, active, (i == 0) ? LedColor::Red : LedColor::Amber);
        drawPanelCaption(g, "D" + juce::String(i), { 1304.0f, ly - 6.0f, 22.0f, 12.0f },
                         8.6f, active ? 0xFFFFFFFFu : 0xFFE2B8B8u, Face::Mono, juce::Justification::centredLeft);
    }

    // 5. All verified hardware status, Shift, Octave, Morph, and Filter Slope LEDs (live from $13B840)
    const bool booted = state_.hw.romLoaded;
    for (const auto& led : statusLeds_) {
        const bool hwLit = booted && state_.hw.isLedOn(led.ledId);
        const bool latchLit = (led.morphBtnId >= 0) && (latchedMorphBtnId_ == led.morphBtnId);
        drawLedDot(g, led.x, led.y, led.radius, hwLit || latchLit, led.color);
    }
}

void Nl3Panel::paintPitchAndMod(juce::Graphics& g) {
    drawStoneModWheel(g, modWheelRect_, state_.modWheel, dragKind_ == DragKind::ModWheel);
    drawWoodenPitchStick(g, pitchStickRect_, state_.pitchStick, dragKind_ == DragKind::PitchStick);
}

void Nl3Panel::paintKeybed(juce::Graphics& g) {
    // Deep obsidian keybed tray right of the left performance cheek, framed cleanly to the right wood cheek
    const juce::Rectangle<float> tray(246.0f, 744.0f, float(kLogicalW) - 272.0f, float(kLogicalHBase) - 754.0f);
    g.setColour(juce::Colour(0xFF0A0B0Eu));
    g.fillRect(tray);

    // Signal-red bent-metal overhang lip above the 49-key keybed
    juce::ColourGradient redLip(juce::Colour(Palette::kPanelRedHi), 0.0f, 744.0f,
                                juce::Colour(Palette::kPanelRedEdge), 0.0f, 751.0f, false);
    g.setGradientFill(redLip);
    g.fillRect(246.0f, 744.0f, float(kLogicalW) - 272.0f, 6.0f);

    // Deep crimson velvet felt strip tucked beneath the red overhang
    juce::ColourGradient felt(juce::Colour(0xFF3E0408u), 0.0f, keybedRect_.getY() - 5.0f,
                              juce::Colour(0xFF9C121Bu), 0.0f, keybedRect_.getY(), false);
    g.setGradientFill(felt);
    g.fillRect(keybedRect_.getX(), keybedRect_.getY() - 5.0f, keybedRect_.getWidth(), 5.0f);

    const float wkW = keybedRect_.getWidth() / float(kNumWhiteKeys);
    const float bkW = wkW * 0.62f;
    const float bkH = keybedRect_.getHeight() * 0.61f;

    // 1. Sculpted semi-weighted warm-ivory white keys with refined depressed-key lighting
    int whiteIdx = 0;
    for (int i = 0; i < kNumKeys; ++i) {
        const int note = kFirstMidiNote + i;
        if (isBlackKey(note)) continue;

        const bool held = state_.heldNotes[size_t(note)];
        const juce::Rectangle<float> r(keybedRect_.getX() + float(whiteIdx) * wkW + 0.5f,
                                       keybedRect_.getY(), wkW - 1.2f, keybedRect_.getHeight());
        const juce::Colour topC(held ? 0xFFEAE2DAu : 0xFFFDFBF6u);
        const juce::Colour midC(held ? 0xFFDFD5CBu : 0xFFF3EFE5u);
        const juce::Colour botC(held ? 0xFFC8BCB2u : 0xFFDDD7C9u);

        juce::ColourGradient kg(topC, r.getX(), r.getY(), botC, r.getX(), r.getBottom(), false);
        kg.addColour(0.84, midC);
        g.setGradientFill(kg);
        g.fillRoundedRectangle(r, 2.8f);

        // Subtle left-edge key bevel sheen
        g.setColour(juce::Colours::white.withAlpha(held ? 0.14f : 0.36f));
        g.fillRect(r.getX() + 1.0f, r.getY() + 2.0f, 1.4f, r.getHeight() - 9.0f);

        // Tactile front key bevel lip + sleek glowing red LED accent on held keys
        g.setColour(juce::Colour(held ? 0xFFA2968Cu : 0xFFBEB7A8u));
        g.fillRect(r.getX() + 1.0f, r.getBottom() - (held ? 3.5f : 6.0f),
                   r.getWidth() - 2.0f, held ? 3.0f : 5.0f);

        if (held) {
            juce::ColourGradient redGlow(juce::Colour(Palette::kLedRedCore).withAlpha(0.0f),
                                         r.getCentreX(), r.getBottom() - 28.0f,
                                         juce::Colour(Palette::kLedRedCore).withAlpha(0.26f),
                                         r.getCentreX(), r.getBottom() - 2.0f, false);
            g.setGradientFill(redGlow);
            g.fillRect(r.getX() + 1.0f, r.getBottom() - 28.0f, r.getWidth() - 2.0f, 26.0f);

            g.setColour(juce::Colour(Palette::kLedRedCore));
            g.fillRoundedRectangle(r.getX() + 4.0f, r.getBottom() - 6.5f, r.getWidth() - 8.0f, 3.6f, 1.5f);
            g.setColour(juce::Colour(Palette::kLedRedHot).withAlpha(0.85f));
            g.fillRect(r.getX() + 7.0f, r.getBottom() - 5.4f, r.getWidth() - 14.0f, 1.4f);
        }

        if (note % 12 == 0) {
            const int oct = (note / 12) - 1;
            drawPanelCaption(g, "C" + juce::String(oct),
                             { r.getX(), r.getBottom() - 24.0f, r.getWidth(), 12.0f },
                             9.2f, held ? 0xFF8C1D18u : 0xFF888276u, Face::ArchivoSemi);
        }

        g.setColour(juce::Colour(0xFF222328u));
        g.drawRoundedRectangle(r, 2.8f, 0.7f);
        ++whiteIdx;
    }

    // Soft overhang cast shadow onto tops of white keys
    juce::ColourGradient topShadow(juce::Colours::black.withAlpha(0.50f), 0.0f, keybedRect_.getY(),
                                   juce::Colours::transparentBlack, 0.0f, keybedRect_.getY() + 16.0f, false);
    g.setGradientFill(topShadow);
    g.fillRect(keybedRect_.getX(), keybedRect_.getY(), keybedRect_.getWidth(), 16.0f);

    // 2. Glossy contoured 3D ebony black keys with angled front face & directional drop shadows
    whiteIdx = 0;
    for (int i = 0; i < kNumKeys; ++i) {
        const int note = kFirstMidiNote + i;
        if (!isBlackKey(note)) {
            ++whiteIdx;
            continue;
        }
        const bool held = state_.heldNotes[size_t(note)];
        const float bx = keybedRect_.getX() + float(whiteIdx) * wkW - bkW * 0.5f;
        const juce::Rectangle<float> r(bx, keybedRect_.getY(), bkW, bkH);

        g.setColour(juce::Colours::black.withAlpha(held ? 0.24f : 0.44f));
        g.fillRoundedRectangle(r.translated(2.8f, 3.6f), 2.5f);

        juce::ColourGradient bg(juce::Colour(held ? 0xFF3A181Cu : 0xFF282B33u), r.getX(), r.getY(),
                                juce::Colour(held ? 0xFF1A090Cu : 0xFF0E0F14u), r.getX(), r.getBottom(), false);
        g.setGradientFill(bg);
        g.fillRoundedRectangle(r, 2.5f);

        const auto topFace = r.reduced(3.0f, 2.0f).withTrimmedBottom(held ? 9.0f : 15.0f);
        juce::ColourGradient ridge(juce::Colour(held ? 0xFF562026u : 0xFF3E414Cu), topFace.getX(), topFace.getY(),
                                   juce::Colour(held ? 0xFF2D0F13u : 0xFF1B1D24u), topFace.getX(), topFace.getBottom(), false);
        g.setGradientFill(ridge);
        g.fillRoundedRectangle(topFace, 1.5f);

        g.setColour(held ? juce::Colour(Palette::kLedRedCore)
                         : juce::Colours::white.withAlpha(0.19f));
        g.fillRect(topFace.getX() + 1.5f, topFace.getBottom() - 2.0f, topFace.getWidth() - 3.0f, held ? 2.6f : 1.6f);

        g.setColour(juce::Colours::black.withAlpha(0.84f));
        g.drawRoundedRectangle(r, 2.5f, 0.8f);
    }

    // Bottom satin brushed chassis rail keeping the window resize corner clear of keys
    const juce::Rectangle<float> botRail(0.0f, float(kLogicalHBase) - 10.0f, float(kLogicalW), 10.0f);
    juce::ColourGradient railGrad(juce::Colour(0xFF23252Cu), 0.0f, botRail.getY(),
                                  juce::Colour(0xFF101116u), 0.0f, botRail.getBottom(), false);
    g.setGradientFill(railGrad);
    g.fillRect(botRail);
}

void Nl3Panel::paintInspector(juce::Graphics& g) {
    if (!showInspector_) return;

    g.setColour(juce::Colour(0xFF0C0E12u));
    g.fillRect(0.0f, float(kLogicalHBase), float(kLogicalW), float(kLogicalHInsp - kLogicalHBase));

    g.setColour(juce::Colour(0xFF171A22u));
    g.fillRoundedRectangle(inspectorRect_, 7.0f);
    g.setColour(juce::Colour(Palette::kAmber).withAlpha(0.45f));
    g.drawRoundedRectangle(inspectorRect_, 7.0f, 1.0f);

    // 1. 6x Motorola DSP56362 Silicon Die Cards + TDM Chain Chevrons
    const float dspX0 = inspectorRect_.getX() + 16.0f;
    drawPanelCaption(g, "6x MOTOROLA DSP56362 ESAI/DMA TDM CHAIN  (D5 -> D0)",
                     { dspX0, inspectorRect_.getY() + 6.0f, 480.0f, 15.0f },
                     10.2f, Palette::kAmber, Face::Michroma, juce::Justification::centredLeft);

    for (int i = 0; i < 6; ++i) {
        const float x = dspX0 + float(i) * 78.0f;
        const float y = inspectorRect_.getY() + 26.0f;
        const juce::Rectangle<float> card(x, y, 64.0f, 76.0f);
        const bool active = state_.hw.dspActivity[size_t(i)] > 0.002f;

        g.setColour(juce::Colour(0xFF0D0E13u));
        g.fillRoundedRectangle(card, 4.5f);
        g.setColour(active ? juce::Colour(Palette::kLedRedCore).withAlpha(0.75f) : juce::Colour(0xFF292D38u));
        g.drawRoundedRectangle(card, 4.5f, 1.0f);

        const float lvl = std::clamp(state_.hw.dspActivity[size_t(i)] * 12.0f, 0.0f, 1.0f);
        const int litSegs = static_cast<int>(std::lround(lvl * 8.0f));
        for (int s = 0; s < 8; ++s) {
            const float sy = card.getBottom() - 22.0f - float(s) * 5.8f;
            const juce::Colour sc(s >= 6 ? 0xFFFF3A28u : 0xFFFF8634u);
            g.setColour((s < litSegs) ? sc : juce::Colour(0xFF20222Bu));
            g.fillRoundedRectangle(x + 11.0f, sy, card.getWidth() - 22.0f, 4.0f, 1.0f);
        }

        drawPanelCaption(g, "DSP " + juce::String(i), { x, card.getBottom() - 17.0f, 64.0f, 14.0f },
                         9.4f, active ? 0xFFFFFFFFu : 0xFF8A90A0u, Face::Mono);

        if (i < 5) {
            const float cx = x + 71.0f;
            const float cy = card.getCentreY();
            juce::Path chev;
            chev.startNewSubPath(cx + 2.5f, cy - 4.0f);
            chev.lineTo(cx - 2.0f, cy);
            chev.lineTo(cx + 2.5f, cy + 4.0f);
            g.setColour(juce::Colour(0xFF666D82u));
            g.strokePath(chev, juce::PathStrokeType(1.4f));
        }
    }

    // 2. 4-Channel ESAI 18-bit DAC Segmented Meters
    const float dacX = inspectorRect_.getX() + 504.0f;
    drawPanelCaption(g, "4x ESAI 18-BIT DAC OUTPUTS",
                     { dacX, inspectorRect_.getY() + 6.0f, 250.0f, 15.0f },
                     10.2f, Palette::kAmber, Face::Michroma, juce::Justification::centredLeft);
    static constexpr const char* kDacNames[4] = { "OUT A", "OUT B", "OUT C", "OUT D" };
    for (int ch = 0; ch < 4; ++ch) {
        const float y = inspectorRect_.getY() + 28.0f + float(ch) * 18.5f;
        drawPanelCaption(g, kDacNames[ch], { dacX, y, 48.0f, 14.0f },
                         9.5f, 0xFF9EA4B4u, Face::Mono, juce::Justification::centredLeft);
        drawSegmentedMeter(g, { dacX + 52.0f, y + 2.0f, 206.0f, 10.0f }, state_.hw.dacMeters[size_t(ch)] * 4.2f, 22);
    }

    // 3. Wide Precision Stereo Oscilloscope
    const juce::Rectangle<float> scopeRect(inspectorRect_.getX() + 784.0f, inspectorRect_.getY() + 25.0f, 412.0f, 77.0f);
    drawPanelCaption(g, "PRECISION STEREO OSCILLOSCOPE",
                     { scopeRect.getX(), inspectorRect_.getY() + 6.0f, 290.0f, 15.0f },
                     10.2f, Palette::kAmber, Face::Michroma, juce::Justification::centredLeft);
    drawPanelCaption(g, "L GREEN", { scopeRect.getRight() - 116.0f, inspectorRect_.getY() + 6.0f, 56.0f, 15.0f },
                     8.8f, 0xFF9BFF7Eu, Face::Mono, juce::Justification::centredRight);
    drawPanelCaption(g, "R CORAL", { scopeRect.getRight() - 56.0f, inspectorRect_.getY() + 6.0f, 56.0f, 15.0f },
                     8.8f, 0xFFFF6655u, Face::Mono, juce::Justification::centredRight);
    drawOscilloscope(g, scopeRect, state_.hw.scopeL, state_.hw.scopeR, 3.8f);

    // 4. MC68331 CPU32 Bus & MIDI UART Telemetry Card
    const juce::Rectangle<float> telRect(inspectorRect_.getX() + 1214.0f, inspectorRect_.getY() + 25.0f,
                                         inspectorRect_.getRight() - (inspectorRect_.getX() + 1230.0f), 77.0f);
    drawPanelCaption(g, "MC68331 CPU32 & MIDI UART",
                     { telRect.getX(), inspectorRect_.getY() + 6.0f, 320.0f, 15.0f },
                     10.2f, Palette::kAmber, Face::Michroma, juce::Justification::centredLeft);
    g.setColour(juce::Colour(0xFF0D0E13u));
    g.fillRoundedRectangle(telRect, 4.5f);
    g.setColour(juce::Colour(0xFF292D38u));
    g.drawRoundedRectangle(telRect, 4.5f, 1.0f);

    drawPanelCaption(g, "PC: 0x" + juce::String::toHexString(int(state_.hw.cpuPc)).paddedLeft('0', 6).toUpperCase()
                        + "   Illegal Ops: " + juce::String(state_.hw.cpuIllegal),
                     { telRect.getX() + 10.0f, telRect.getY() + 8.0f, telRect.getWidth() - 20.0f, 16.0f },
                     10.4f, 0xFFC2C8D6u, Face::Mono, juce::Justification::centredLeft);
    drawPanelCaption(g, "DSP Unknown: " + juce::String(state_.hw.dspUnknown)
                        + "   Sync: " + (state_.hw.allDspsRunning ? "LOCKED" : "BOOT"),
                     { telRect.getX() + 10.0f, telRect.getY() + 29.0f, telRect.getWidth() - 20.0f, 16.0f },
                     10.4f, 0xFFC2C8D6u, Face::Mono, juce::Justification::centredLeft);
    drawPanelCaption(g, "MIDI RX: " + juce::String(state_.hw.midiRxCount)
                        + "   TX: " + juce::String(state_.hw.midiTxCount)
                        + "   FS: 44.1 kHz",
                     { telRect.getX() + 10.0f, telRect.getY() + 50.0f, telRect.getWidth() - 20.0f, 16.0f },
                     10.4f, 0xFFC2C8D6u, Face::Mono, juce::Justification::centredLeft);
}

void Nl3Panel::paint(juce::Graphics& g) {
    ensureStaticBackground(g.getInternalContext().getPhysicalPixelScaleFactor());
    g.setImageResamplingQuality(juce::Graphics::highResamplingQuality);
    g.drawImage(staticBg_, juce::Rectangle<float>(0.0f, 0.0f, float(kLogicalW), float(kLogicalHBase)));

    paintTopBar(g);
    paintDynamicDisplaysAndBrandLeds(g);

    // 1. All 26 Infinite Rotary Encoders with authentic 15-bar flat-bottomed LED collars
    const bool booted = state_.hw.romLoaded;
    for (size_t i = 0; i < encoders_.size(); ++i) {
        const auto& enc = encoders_[i];
        const uint16_t mask = booted ? state_.hw.ringMask(enc.ringBase) : 0u;
        drawEncoderWithLedRing(g, enc.center.x, enc.center.y, kEncCapR, kEncRingR,
                               mask, enc.colorMode, enc.visualAngle,
                               hover_.enc == int(i),
                               dragKind_ == DragKind::Encoder && dragIndex_ == int(i));
        drawPanelCaption(g, enc.label,
                         { enc.center.x - 40.0f, enc.center.y + kEncRingR + 3.5f, 80.0f, 13.0f },
                         9.5f, Palette::kInkWhite, Face::ArchivoSemi);
    }

    // 2. 4 Continuous Analog Pots (Master Level, Arp Rate, Glide Rate, Unison Detune)
    for (size_t i = 0; i < pots_.size(); ++i) {
        const auto& pot = pots_[i];
        drawAnalogPot(g, pot.center.x, pot.center.y, pot.radius, getPotValue(pot.potId),
                      hover_.pot == int(i), dragKind_ == DragKind::Pot && dragIndex_ == int(i),
                      pot.masterWedgeArc);
        if (!pot.masterWedgeArc) {
            drawPanelCaption(g, pot.label,
                             { pot.center.x - 32.0f, pot.center.y + pot.radius + 7.0f, 64.0f, 12.0f },
                             9.2f, Palette::kInkWhite, Face::ArchivoSemi);
        }
    }

    // 3. All 10 Hardware 2x3 Triangular Green LED Selector Windows
    for (const auto& tw : triWindows_) {
        const int activeIdx = booted ? state_.hw.ledGroup6Index(tw.groupBase) : -1;
        drawTriLedWindow2x3(g, tw.center, activeIdx);
    }

    const bool unisonEnsOn = processor_.apvts().getRawParameterValue("openam_unison_on") != nullptr
                          && processor_.midiCc().valueFor("openam_unison_on") >= 0.5f;
    const int unisonEnsModel = processor_.apvts().getRawParameterValue("openam_unison_model") != nullptr
                             ? std::clamp(int(std::lround(processor_.midiCc().valueFor("openam_unison_model"))), 0, 2)
                             : 1;

    // 4. Tactile Hardware Buttons + Status LEDs + Color-Coded Shift Legends
    for (size_t i = 0; i < buttons_.size(); ++i) {
        const auto& b = buttons_[i];
        if (b.hwBtnId == kBtnUnisonEnsOn) {
            drawTactButton(g, b.bounds, "UNISON", "", false, hover_.btn == int(i),
                           unisonEnsOn, true, unisonEnsOn, LedColor::Red, b.style, b.onDarkSlate);
            continue;
        }
        if (b.hwBtnId == kBtnUnisonEnsModel) {
            const char* mLbl = (unisonEnsModel == 0) ? "CLASSIC" : (unisonEnsModel == 1 ? "ANALOG" : "ANA FULL");
            const LedColor mCol = (unisonEnsModel == 2) ? LedColor::Green : LedColor::Amber;
            drawTactButton(g, b.bounds, mLbl, "", false, hover_.btn == int(i),
                           unisonEnsModel > 0, true, unisonEnsModel > 0, mCol, b.style, b.onDarkSlate);
            g.setColour(juce::Colour(Palette::kInkWhite).withAlpha(0.85f));
            juce::Path caret;
            const float cx = b.bounds.getRight() - 9.0f;
            const float cy = b.bounds.getCentreY();
            caret.addTriangle(cx - 2.4f, cy - 1.5f, cx + 2.4f, cy - 1.5f, cx, cy + 2.2f);
            g.fillPath(caret);
            continue;
        }
        const bool pressed = (dragKind_ == DragKind::Button && dragIndex_ == int(i));
        const bool latched = (b.hwBtnId == nl3::hw::BTN_SHIFT && shiftLatched_) ||
                             (b.isMorphBtn && latchedMorphBtnId_ == b.hwBtnId);
        const bool hasLed  = (b.ledId != 0xFFFFu);
        const bool lit     = booted && hasLed && state_.hw.isLedOn(b.ledId);
        drawTactButton(g, b.bounds, b.label, b.shiftSub, pressed, hover_.btn == int(i),
                       latched, hasLed, lit, b.ledColor, b.style, b.onDarkSlate);
    }

    paintPitchAndMod(g);
    paintKeybed(g);
    paintInspector(g);

    if (dragHoverFile_) {
        g.setColour(juce::Colours::black.withAlpha(0.76f));
        g.fillAll();
        g.setColour(juce::Colour(Palette::kAmber));
        g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(22.0f), 10.0f, 3.0f);
        drawPanelCaption(g, "Drop Lead 3 OS ROM (.zip / .exe) or SysEx (.syx)",
                         getLocalBounds().toFloat(), 24.0f, 0xFFFFFFFFu, Face::JostSemi);
    }
}

} // namespace nl3ui
