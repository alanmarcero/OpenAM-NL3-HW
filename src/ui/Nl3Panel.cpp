#include "ui/Nl3Panel.h"

#include <algorithm>
#include <cmath>

namespace nl3ui {

namespace {
constexpr float kEncCapR    = 16.5f;
constexpr float kEncRingR   = 23.0f;
constexpr float kDialR      = 32.5f;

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

} // namespace

Nl3Panel::Nl3Panel(OpenNl3Processor& processor) : processor_(processor) {
    setOpaque(true);
    buildLayout();
    refreshState();
    startTimerHz(30);
}

Nl3Panel::~Nl3Panel() {
    stopTimer();
    releaseLatchedShift();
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
    state_ = processor_.getUiState();
    repaint();
}

void Nl3Panel::timerCallback() {
    refreshState();
}

void Nl3Panel::releaseLatchedMorph() {
    if (latchedMorphBtnId_ < 0) return;
    processor_.setPanelButton(latchedMorphBtnId_, false);
    latchedMorphBtnId_ = -1;
}

void Nl3Panel::releaseLatchedShift() {
    if (!shiftLatched_) return;
    processor_.setPanelButton(nl3::hw::BTN_SHIFT, false);
    shiftLatched_ = false;
}

void Nl3Panel::buildLayout() {
    encoders_.clear();
    pots_.clear();
    buttons_.clear();
    triWindows_.clear();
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
                      RingColorMode mode, float x, float y) {
        encoders_.push_back({ label, encId, ringBase, mode, { x, y }, -0.6f });
    };

    auto addBtn = [&](const char* label, const char* shiftSub, int btnId,
                      uint16_t ledId, float x, float y, float w, float h = 22.0f,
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

    // =========================================================================
    // UPPER TIER LEFT: PERFORMANCE BAND (x: 46..734, y: 68..268)
    // =========================================================================
    pots_.push_back({ "MASTER", 0, 20.5f, true,  { 102.0f, 128.0f } });
    pots_.push_back({ "Rate",   1, 16.5f, false, { 345.0f, 126.0f } });
    pots_.push_back({ "Rate",   2, 16.5f, false, { 520.0f, 126.0f } });
    pots_.push_back({ "Detune", 3, 16.5f, false, { 693.0f, 126.0f } });

    addBtn("OCT -", "", nl3::hw::BTN_OCT_DOWN, 0xFFFFu, 64.0f,  228.0f, 62.0f, 22.0f, LedColor::Green, ButtonStyle::Standard, true);
    addBtn("OCT +", "", nl3::hw::BTN_OCT_UP,   0xFFFFu, 134.0f, 228.0f, 62.0f, 22.0f, LedColor::Green, ButtonStyle::Standard, true);

    addBtn("VIB",    "",      nl3::hw::BTN_VIBRATO,   nl3::hw::LED_VIBRATO, 232.0f, 224.0f, 52.0f, 22.0f);
    addBtn("RANGE",  "",      nl3::hw::BTN_ARP_RANGE, 0xFFFFu,              319.0f, 174.0f, 52.0f, 20.0f);
    addBtn("ARP",    "RUN",   nl3::hw::BTN_ARP_RUN,   nl3::hw::LED_ARP_RUN, 319.0f, 224.0f, 52.0f, 22.0f);
    addBtn("HOLD",   "SPLIT", nl3::hw::BTN_KB_HOLD,   nl3::hw::LED_KB_HOLD, 408.0f, 224.0f, 52.0f, 22.0f);
    addBtn("GLIDE",  "",      nl3::hw::BTN_GLIDE,     nl3::hw::LED_GLIDE,   494.0f, 224.0f, 52.0f, 22.0f);
    addBtn("MONO",   "LEG",   nl3::hw::BTN_MONO,      nl3::hw::LED_MONO,    580.0f, 224.0f, 52.0f, 22.0f);
    addBtn("UNISON", "",      nl3::hw::BTN_UNISON,    nl3::hw::LED_UNISON,  667.0f, 224.0f, 52.0f, 22.0f);

    // =========================================================================
    // UPPER TIER CENTER: DARK SLATE DISPLAY / PROGRAM / SLOTS (x: 746..1270)
    // =========================================================================
    lcdBezelRect_ = { 834.0f, 80.0f, 250.0f, 104.0f };
    dialCenter_   = { 1146.0f, 146.0f };

    addBtn("STORE", "", nl3::hw::BTN_STORE,     nl3::hw::LED_STORE,     760.0f,  98.0f, 58.0f, 24.0f, LedColor::Red, ButtonStyle::StoreRed, true);
    addBtn("PERF",  "", nl3::hw::BTN_PERF_MODE, nl3::hw::LED_PERF_MODE, 760.0f, 156.0f, 58.0f, 22.0f, LedColor::Red, ButtonStyle::Standard, true);
    addBtn("BANK",  "", nl3::hw::BTN_BANK,      nl3::hw::LED_BANK,      760.0f, 216.0f, 58.0f, 22.0f, LedColor::Red, ButtonStyle::Standard, true);

    addBtn("SLOT A", "", nl3::hw::BTN_SLOT_A, nl3::hw::LED_SLOT_A,  834.0f, 216.0f, 56.0f, 24.0f, LedColor::Red, ButtonStyle::Slot, true);
    addBtn("SLOT B", "", nl3::hw::BTN_SLOT_B, nl3::hw::LED_SLOT_B,  898.0f, 216.0f, 56.0f, 24.0f, LedColor::Red, ButtonStyle::Slot, true);
    addBtn("SLOT C", "", nl3::hw::BTN_SLOT_C, nl3::hw::LED_SLOT_C,  962.0f, 216.0f, 56.0f, 24.0f, LedColor::Red, ButtonStyle::Slot, true);
    addBtn("SLOT D", "", nl3::hw::BTN_SLOT_D, nl3::hw::LED_SLOT_D, 1026.0f, 216.0f, 58.0f, 24.0f, LedColor::Red, ButtonStyle::Slot, true);

    addBtn("UP", "", nl3::hw::BTN_NAV_UP,   0xFFFFu, 1104.0f, 216.0f, 38.0f, 22.0f, LedColor::Red, ButtonStyle::Standard, true);
    addBtn("DN", "", nl3::hw::BTN_NAV_DOWN, 0xFFFFu, 1150.0f, 216.0f, 38.0f, 22.0f, LedColor::Red, ButtonStyle::Standard, true);

    addBtn("SYNTH", "INIT", nl3::hw::BTN_SYNTH_MENU, 0xFFFFu, 1204.0f,  84.0f, 54.0f, 22.0f, LedColor::Red, ButtonStyle::Standard, true);
    addBtn("SOUND", "FM",   nl3::hw::BTN_SOUND_MENU, 0xFFFFu, 1204.0f, 128.0f, 54.0f, 22.0f, LedColor::Red, ButtonStyle::Standard, true);
    addBtn("MIDI",  "",     nl3::hw::BTN_MIDI_MENU,  0xFFFFu, 1204.0f, 172.0f, 54.0f, 22.0f, LedColor::Red, ButtonStyle::Standard, true);
    addBtn("SYS",   "",     nl3::hw::BTN_SYS_MENU,   0xFFFFu, 1204.0f, 216.0f, 54.0f, 22.0f, LedColor::Red, ButtonStyle::Standard, true);

    // =========================================================================
    // LOWER TIER FAR LEFT: MORPH ASSIGN + ICONIC RED SHIFT POCKET (x: 42..166)
    // =========================================================================
    // Click-to-latch Morph Assign and Shift buttons let DAW users perform 2-hand hardware combos with one mouse
    addBtn("VEL",   "Clear", nl3::hw::BTN_MORPH_VEL,   0xFFFFu, 80.0f, 326.0f, 70.0f, 22.0f, LedColor::Green, ButtonStyle::Standard, true, true, true);
    addBtn("KBD",   "Clear", nl3::hw::BTN_MORPH_KB,    0xFFFFu, 80.0f, 382.0f, 70.0f, 22.0f, LedColor::Green, ButtonStyle::Standard, true, true, true);
    addBtn("A.T.",  "Clear", nl3::hw::BTN_MORPH_AT,    0xFFFFu, 80.0f, 438.0f, 70.0f, 22.0f, LedColor::Green, ButtonStyle::Standard, true, true, true);
    addBtn("WHL",   "Clear", nl3::hw::BTN_MORPH_WHEEL, 0xFFFFu, 80.0f, 494.0f, 70.0f, 22.0f, LedColor::Green, ButtonStyle::Standard, true, true, true);
    addBtn("CLEAR", "",      nl3::hw::BTN_MORPH_CLEAR, 0xFFFFu, 64.0f, 546.0f, 80.0f, 22.0f, LedColor::Red,   ButtonStyle::Standard, true);

    addBtn("SHIFT", "", nl3::hw::BTN_SHIFT, 0xFFFFu, 84.0f, 630.0f, 40.0f, 68.0f, LedColor::Amber, ButtonStyle::ShiftGrey, false, true, false);

    // =========================================================================
    // LOWER TIER COL 1: LFO 1 / LFO 2 / MOD ENV (x: 178..614)
    // =========================================================================
    addEnc("Rate",   nl3::hw::ENC_LFO1_RATE, 0x000, RingColorMode::AllRed,    234.0f, 362.0f);
    addEnc("Amount", nl3::hw::ENC_LFO1_AMT,  0x0C0, RingColorMode::ZeroGreen, 556.0f, 362.0f);
    triWindows_.push_back({ 0x024, { 338.0f, 344.0f }, false });
    addBtn("WAVE", "", nl3::hw::BTN_LFO1_WAVE, 0xFFFFu, 312.0f, 392.0f, 52.0f, 21.0f);
    addBtn("DEST", "", nl3::hw::BTN_LFO1_DEST, 0xFFFFu, 418.0f, 392.0f, 52.0f, 21.0f);

    addEnc("Rate",   nl3::hw::ENC_LFO2_RATE, 0x030, RingColorMode::AllRed,    234.0f, 511.0f);
    addEnc("Amount", nl3::hw::ENC_LFO2_AMT,  0x0F0, RingColorMode::ZeroGreen, 556.0f, 511.0f);
    triWindows_.push_back({ 0x054, { 338.0f, 493.0f }, false });
    addBtn("WAVE", "", nl3::hw::BTN_LFO2_WAVE, 0xFFFFu, 312.0f, 541.0f, 52.0f, 21.0f);
    addBtn("DEST", "", nl3::hw::BTN_LFO2_DEST, 0xFFFFu, 418.0f, 541.0f, 52.0f, 21.0f);

    addEnc("Attack", nl3::hw::ENC_MOD_ENV_ATK, 0x060, RingColorMode::AllRed,    234.0f, 660.0f);
    addEnc("Decay",  nl3::hw::ENC_MOD_ENV_DCY, 0x090, RingColorMode::AllRed,    344.0f, 660.0f);
    addEnc("Amount", nl3::hw::ENC_MOD_ENV_AMT, 0x120, RingColorMode::ZeroGreen, 556.0f, 660.0f);
    addBtn("DEST", "", nl3::hw::BTN_MOD_ENV_DEST, 0xFFFFu, 418.0f, 690.0f, 56.0f, 21.0f);

    // =========================================================================
    // LOWER TIER COL 2: OSC 1 & OSC 2 + 3-DIGIT PITCH 7-SEG + OSC MOD / MIX (x: 626..968)
    // =========================================================================
    // Real Nord Lead 3 places the 3-digit 7-segment display inside OSC 2 above Coarse & Fine
    sevenSegRect_ = { 754.0f, 321.0f, 92.0f, 44.0f };

    triWindows_.push_back({ 0x114, { 682.0f, 344.0f }, true });
    addBtn("WAVE", "KBT",  nl3::hw::BTN_OSC1_WAVE, nl3::hw::LED_OSC1_KBT, 654.0f, 390.0f, 56.0f, 20.0f);
    addBtn("SYNC", "DUAL", nl3::hw::BTN_OSC_SYNC,  nl3::hw::LED_OSC_SYNC, 654.0f, 438.0f, 56.0f, 20.0f);
    addEnc("Shape1", nl3::hw::ENC_OSC1_SHAPE, 0x150, RingColorMode::ZeroGreen, 682.0f, 534.0f);

    triWindows_.push_back({ 0x144, { 910.0f, 344.0f }, true });
    addBtn("WAVE", "KBT",  nl3::hw::BTN_OSC2_WAVE, nl3::hw::LED_OSC2_KBT, 882.0f, 390.0f, 56.0f, 20.0f);
    addEnc("Coarse", nl3::hw::ENC_OSC_COARSE, 0x1B0, RingColorMode::CenterGreen, 800.0f, 438.0f);
    addEnc("Fine",   nl3::hw::ENC_OSC_FINE,   0x1E0, RingColorMode::CenterGreen, 800.0f, 540.0f);
    addEnc("Shape2", nl3::hw::ENC_OSC2_SHAPE, 0x210, RingColorMode::ZeroGreen,   910.0f, 534.0f);

    addEnc("Modulation", nl3::hw::ENC_OSC_MOD, 0x180, RingColorMode::ZeroGreen, 682.0f, 668.0f);
    addBtn("MODE", "", nl3::hw::BTN_OSC_MOD_TYPE, nl3::hw::LED_OSC_DUAL, 756.0f, 672.0f, 62.0f, 22.0f);
    addEnc("Osc Mix", nl3::hw::ENC_OSC_MIX, 0x240, RingColorMode::AllRed, 910.0f, 668.0f);

    // =========================================================================
    // LOWER TIER COL 3: AMP ENV + OUTPUT OVER MULTI-FILTER (x: 980..1554)
    // =========================================================================
    addEnc("Attack",  nl3::hw::ENC_AMP_ATK, 0x010, RingColorMode::AllRed, 1044.0f, 362.0f);
    addEnc("Decay",   nl3::hw::ENC_AMP_DCY, 0x0A0, RingColorMode::AllRed, 1150.0f, 362.0f);
    addEnc("Sustain", nl3::hw::ENC_AMP_SUS, 0x130, RingColorMode::AllRed, 1256.0f, 362.0f);
    addEnc("Release", nl3::hw::ENC_AMP_REL, 0x1C0, RingColorMode::AllRed, 1362.0f, 362.0f);
    addEnc("Level",   nl3::hw::ENC_GAIN,    0x220, RingColorMode::AllRed, 1494.0f, 362.0f);

    // Filter Envelope row
    addEnc("Attack",  nl3::hw::ENC_FLT_ATK,     0x040, RingColorMode::AllRed,    1044.0f, 512.0f);
    addEnc("Decay",   nl3::hw::ENC_FLT_DCY,     0x0D0, RingColorMode::AllRed,    1142.0f, 512.0f);
    addEnc("Sustain", nl3::hw::ENC_FLT_SUS,     0x160, RingColorMode::AllRed,    1240.0f, 512.0f);
    addEnc("Release", nl3::hw::ENC_FLT_REL,     0x1F0, RingColorMode::AllRed,    1338.0f, 512.0f);
    addEnc("EnvAmt",  nl3::hw::ENC_FLT_ENV_AMT, 0x250, RingColorMode::ZeroGreen, 1494.0f, 512.0f);

    // Single & Multi Filter row
    addEnc("Frequency1", nl3::hw::ENC_FLT1_FREQ, 0x070, RingColorMode::AllRed, 1044.0f, 653.0f);
    addBtn("TYPE", "", nl3::hw::BTN_FLT_TYPE, 0xFFFFu, 1106.0f, 658.0f, 52.0f, 22.0f);
    addBtn("MODE", "", nl3::hw::BTN_FLT_MODE, 0xFFFFu, 1164.0f, 658.0f, 52.0f, 22.0f);

    addEnc("Resonance", nl3::hw::ENC_FLT_RES, 0x100, RingColorMode::AllRed, 1274.0f, 653.0f);
    addBtn("KBT", "", nl3::hw::BTN_FLT_KB_TRK, nl3::hw::LED_FLT_KB_TRK, 1332.0f, 638.0f, 34.0f, 42.0f, LedColor::Green);

    addEnc("Freq2/Dist", nl3::hw::ENC_FLT2_FREQ, 0x190, RingColorMode::AllRed, 1422.0f, 653.0f);
    addBtn("MULTI", "",    nl3::hw::BTN_FLT_MULTI, 0xFFFFu,               1480.0f, 624.0f, 60.0f, 21.0f);
    addBtn("DIST",  "VEL", nl3::hw::BTN_FLT_DIST,  nl3::hw::LED_FLT_DIST, 1480.0f, 672.0f, 60.0f, 21.0f);

    // =========================================================================
    // BOTTOM KEYBOARD & LEFT-HAND PERFORMANCE CHEEK (100% authentic Nord Lead 3)
    // Horizontal wooden Pitch Stick upper-left, slim vertical Stone Mod Wheel beside low C2
    // =========================================================================
    pitchStickRect_ = { 54.0f,  778.0f, 114.0f,  42.0f };
    modWheelRect_   = { 184.0f, 800.0f,  34.0f, 112.0f };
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
    return 0.5f;
}

void Nl3Panel::setPotValue(int potId, float v) {
    const float clamped = std::clamp(v, 0.0f, 1.0f);
    if (potId == 0) { processor_.setMasterLevel(clamped); state_.masterLevel = clamped; return; }
    if (potId == 1) { processor_.setArpRate(clamped);     state_.arpRate = clamped;     return; }
    if (potId == 2) { processor_.setGlideRate(clamped);   state_.glideRate = clamped;   return; }
    if (potId == 3) { processor_.setUnisonAmt(clamped);   state_.unisonAmt = clamped;   return; }
}

void Nl3Panel::openRomPicker() {
    fileChooser_ = std::make_unique<juce::FileChooser>(
        "Select Clavia Nord Lead 3 OS ROM (.zip / .exe / .bin)",
        juce::File::getSpecialLocation(juce::File::userHomeDirectory).getChildFile("Downloads"),
        "*.zip;*.exe;*.bin");
    fileChooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [this](const juce::FileChooser& fc) {
            const auto f = fc.getResult();
            if (!f.existsAsFile()) return;
            processor_.loadRomFromFile(f, true);
            refreshState();
        });
}

void Nl3Panel::openSysexPicker() {
    fileChooser_ = std::make_unique<juce::FileChooser>(
        "Import Nord Lead 3 Patch / Bank SysEx (.syx)",
        juce::File::getSpecialLocation(juce::File::userDocumentsDirectory),
        "*.syx;*.mid");
    fileChooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [this](const juce::FileChooser& fc) {
            const auto f = fc.getResult();
            if (!f.existsAsFile()) return;
            processor_.importSysexFromFile(f);
            refreshState();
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

void Nl3Panel::mouseMove(const juce::MouseEvent& e) {
    const auto p = e.position;
    hoveredEnc_ = hoveredPot_ = hoveredBtn_ = hoveredUtil_ = -1;
    hoveredDial_ = false;

    for (size_t i = 0; i < utilBtns_.size(); ++i) {
        if (utilBtns_[i].bounds.contains(p)) { hoveredUtil_ = int(i); repaint(); return; }
    }
    if (p.getDistanceFrom(dialCenter_) <= kDialR + 6.0f) { hoveredDial_ = true; repaint(); return; }
    for (size_t i = 0; i < encoders_.size(); ++i) {
        if (p.getDistanceFrom(encoders_[i].center) <= kEncRingR + 6.0f) { hoveredEnc_ = int(i); repaint(); return; }
    }
    for (size_t i = 0; i < pots_.size(); ++i) {
        if (p.getDistanceFrom(pots_[i].center) <= pots_[i].radius + 7.0f) { hoveredPot_ = int(i); repaint(); return; }
    }
    for (size_t i = 0; i < buttons_.size(); ++i) {
        if (buttons_[i].bounds.contains(p)) { hoveredBtn_ = int(i); repaint(); return; }
    }
    repaint();
}

void Nl3Panel::mouseExit(const juce::MouseEvent&) {
    hoveredEnc_ = hoveredPot_ = hoveredBtn_ = hoveredUtil_ = -1;
    hoveredDial_ = false;
    repaint();
}

void Nl3Panel::mouseDown(const juce::MouseEvent& e) {
    const auto p = e.position;
    dragKind_ = DragKind::None;
    dragIndex_ = -1;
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
            return;
        }
    }

    if (pitchStickRect_.expanded(8.0f).contains(p)) {
        dragKind_ = DragKind::PitchStick;
        const float norm = std::clamp(((p.x - pitchStickRect_.getCentreX()) / (pitchStickRect_.getWidth() * 0.38f)), -1.0f, 1.0f);
        processor_.setPitchStick(norm);
        state_.pitchStick = norm;
        repaint();
        return;
    }

    if (modWheelRect_.expanded(10.0f, 6.0f).contains(p)) {
        dragKind_ = DragKind::ModWheel;
        const float norm = 1.0f - std::clamp((p.y - modWheelRect_.getY() - 10.0f) / (modWheelRect_.getHeight() - 20.0f), 0.0f, 1.0f);
        processor_.setModWheel(norm);
        state_.modWheel = norm;
        repaint();
        return;
    }

    for (size_t i = 0; i < buttons_.size(); ++i) {
        const auto& btn = buttons_[i];
        if (!btn.bounds.contains(p)) continue;

        if (btn.hwBtnId == nl3::hw::BTN_SHIFT) {
            shiftLatched_ = !shiftLatched_;
            processor_.setPanelButton(nl3::hw::BTN_SHIFT, shiftLatched_);
            repaint();
            return;
        }
        if (btn.isMorphBtn) {
            const bool wasThisLatched = (latchedMorphBtnId_ == btn.hwBtnId);
            releaseLatchedMorph();
            if (!wasThisLatched) {
                latchedMorphBtnId_ = btn.hwBtnId;
                processor_.setPanelButton(btn.hwBtnId, true);
            }
            repaint();
            return;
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
        processor_.sendVirtualNote(note, true, 104);
        repaint();
    }
}

void Nl3Panel::mouseDrag(const juce::MouseEvent& e) {
    const auto p = e.position;
    const float dy = dragLastY_ - p.y;
    const float dx = p.x - dragLastX_;
    dragLastX_ = p.x;
    dragLastY_ = p.y;
    const bool fine = e.mods.isShiftDown();

    if (dragKind_ == DragKind::Encoder && dragIndex_ >= 0 && dragIndex_ < int(encoders_.size())) {
        const float pxPerStep = fine ? 6.0f : 2.2f;
        dragAccum_ += dy;
        const int steps = static_cast<int>(std::trunc(dragAccum_ / pxPerStep));
        if (steps == 0) return;
        dragAccum_ -= float(steps) * pxPerStep;
        encoders_[size_t(dragIndex_)].visualAngle += float(steps) * 0.14f;
        processor_.turnEncoder(encoders_[size_t(dragIndex_)].hwEncId, steps * 2);
        repaint();
        return;
    }

    if (dragKind_ == DragKind::Dial) {
        const float pxPerStep = fine ? 8.0f : 3.5f;
        dragAccum_ += (dy + dx * 0.5f);
        const int steps = static_cast<int>(std::trunc(dragAccum_ / pxPerStep));
        if (steps == 0) return;
        dragAccum_ -= float(steps) * pxPerStep;
        dialAngle_ += float(steps) * 0.22f;
        processor_.turnDial(steps * 2);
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
        const float norm = std::clamp(((p.x - pitchStickRect_.getCentreX()) / (pitchStickRect_.getWidth() * 0.38f)), -1.0f, 1.0f);
        processor_.setPitchStick(norm);
        state_.pitchStick = norm;
        repaint();
        return;
    }

    if (dragKind_ == DragKind::ModWheel) {
        const float norm = 1.0f - std::clamp((p.y - modWheelRect_.getY() - 10.0f) / (modWheelRect_.getHeight() - 20.0f), 0.0f, 1.0f);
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
        if (activeNote_ >= 0) processor_.sendVirtualNote(activeNote_, true, 104);
        repaint();
    }
}

void Nl3Panel::mouseUp(const juce::MouseEvent&) {
    if (dragKind_ == DragKind::PitchStick) {
        processor_.setPitchStick(0.0f);
        state_.pitchStick = 0.0f;
    }
    if (dragKind_ == DragKind::Button && dragIndex_ >= 0 && dragIndex_ < int(buttons_.size())) {
        processor_.setPanelButton(buttons_[size_t(dragIndex_)].hwBtnId, false);
        // Auto-unlatch one-shot Shift after invoking a Shift+Button combo
        if (shiftLatched_) releaseLatchedShift();
    }
    if (dragKind_ == DragKind::Keybed && activeNote_ >= 0) {
        processor_.sendVirtualNote(activeNote_, false, 0);
        activeNote_ = -1;
    }
    dragKind_ = DragKind::None;
    dragIndex_ = -1;
    repaint();
}

void Nl3Panel::mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) {
    const auto p = e.position;
    int dir = 0;
    if (wheel.deltaY > 0.0f) dir = 1;
    if (wheel.deltaY < 0.0f) dir = -1;
    if (dir == 0) return;

    for (size_t i = 0; i < encoders_.size(); ++i) {
        if (p.getDistanceFrom(encoders_[i].center) > kEncRingR + 6.0f) continue;
        encoders_[i].visualAngle += float(dir) * 0.25f;
        processor_.turnEncoder(encoders_[i].hwEncId, dir * 4);
        repaint();
        return;
    }
    if (p.getDistanceFrom(dialCenter_) <= kDialR + 6.0f) {
        dialAngle_ += float(dir) * 0.30f;
        processor_.turnDial(dir * 2);
        repaint();
        return;
    }
    for (size_t i = 0; i < pots_.size(); ++i) {
        if (p.getDistanceFrom(pots_[i].center) > pots_[i].radius + 7.0f) continue;
        setPotValue(pots_[i].potId, getPotValue(pots_[i].potId) + float(dir) * 0.05f);
        repaint();
        return;
    }
    if (modWheelRect_.expanded(10.0f, 6.0f).contains(p)) {
        const float next = std::clamp(state_.modWheel + float(dir) * 0.05f, 0.0f, 1.0f);
        processor_.setModWheel(next);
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

void Nl3Panel::ensureStaticBackground() {
    if (!staticBgDirty_ && staticBg_.getWidth() == kLogicalW && staticBg_.getHeight() == kLogicalHBase) {
        return;
    }
    staticBg_ = juce::Image(juce::Image::ARGB, kLogicalW, kLogicalHBase, true);
    juce::Graphics g(staticBg_);
    paintStaticFaceplate(g);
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
        { 102.0f, "HEADPHONES" }, { 228.0f, "OUT A" }, { 345.0f, "OUT B (MONO)" },
        { 468.0f, "OUT C" }, { 570.0f, "OUT D" }, { 762.0f, "MIDI IN" },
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
    drawChassisScrew(g, 37.0f, 55.0f, 5.2f);
    drawChassisScrew(g, float(kLogicalW) - 37.0f, 55.0f, 5.2f);
    drawChassisScrew(g, 37.0f, 732.0f, 5.2f);
    drawChassisScrew(g, float(kLogicalW) - 37.0f, 732.0f, 5.2f);

    // 4. Upper-Left Steel Blue-Grey Performance Band (x: 46..734, y: 68..268)
    {
        const juce::Rectangle<float> perfBand(46.0f, 68.0f, 688.0f, 200.0f);
        g.setColour(juce::Colour(Palette::kSlateBorder));
        g.fillRoundedRectangle(perfBand.expanded(2.0f), 9.0f);
        juce::ColourGradient grad(juce::Colour(Palette::kModuleGreyHi), perfBand.getX(), perfBand.getY(),
                                  juce::Colour(Palette::kModuleGreyLo), perfBand.getX(), perfBand.getBottom(), false);
        g.setGradientFill(grad);
        g.fillRoundedRectangle(perfBand, 7.5f);

        // Dark vertical column dividers
        static constexpr float kDivX[6] = { 216.0f, 298.0f, 390.0f, 476.0f, 562.0f, 648.0f };
        g.setColour(juce::Colour(Palette::kSlateMid));
        for (float dx : kDivX) {
            g.fillRect(dx, 70.0f, 2.5f, 196.0f);
        }

        // Column 1: MASTER LEVEL title + inset OCTAVE SHIFT dark slate box
        drawPanelCaption(g, "MASTER LEVEL", { 52.0f, 73.0f, 158.0f, 16.0f }, 10.6f, Palette::kInkWhite, Face::Michroma);
        drawPanelCaption(g, "MIDI IN", { 142.0f, 136.0f, 54.0f, 12.0f }, 8.6f, Palette::kInkWhite, Face::ArchivoCond);

        const juce::Rectangle<float> octBox(56.0f, 174.0f, 148.0f, 84.0f);
        g.setColour(juce::Colour(Palette::kSlateDeep));
        g.fillRoundedRectangle(octBox, 5.5f);
        g.setColour(juce::Colour(Palette::kAmber).withAlpha(0.85f));
        g.drawRoundedRectangle(octBox, 5.5f, 1.4f);
        drawPanelCaption(g, "OCTAVE SHIFT", { 60.0f, 177.0f, 140.0f, 14.0f }, 9.2f, Palette::kAmber, Face::Michroma);

        // Amber header bars across columns 2..7
        struct PerfCol { float x; float w; const char* title; };
        static constexpr PerfCol kCols[6] = {
            { 222.0f, 72.0f, "VIBRATO" },
            { 304.0f, 82.0f, "ARPEGGIO" },
            { 396.0f, 76.0f, "KEYBOARD" },
            { 482.0f, 76.0f, "GLIDE" },
            { 568.0f, 76.0f, "VOICE" },
            { 654.0f, 78.0f, "UNISON" }
        };
        for (const auto& col : kCols) {
            drawAmberSubBar(g, { col.x, 73.0f, col.w, 17.0f }, col.title);
        }

        drawVibratoIcon(g, { 258.0f, 132.0f });
        drawPanelCaption(g, "SPLIT", { 426.0f, 118.0f, 44.0f, 12.0f }, 8.8f, Palette::kInkWhite, Face::ArchivoCond, juce::Justification::centredLeft);
        drawPanelCaption(g, "FOCUS", { 426.0f, 148.0f, 44.0f, 12.0f }, 8.8f, Palette::kInkWhite, Face::ArchivoCond, juce::Justification::centredLeft);
        drawPanelCaption(g, "POLY / MONO", { 568.0f, 122.0f, 76.0f, 14.0f }, 8.6f, Palette::kInkWhite, Face::ArchivoCond);
    }

    // 5. Upper-Center Dark Navy-Slate Program & Display Module (x: 746..1270, y: 68..268)
    {
        const juce::Rectangle<float> progBox(746.0f, 68.0f, 524.0f, 200.0f);
        g.setColour(juce::Colour(Palette::kSlateBorder));
        g.fillRoundedRectangle(progBox.expanded(2.0f), 9.0f);
        juce::ColourGradient grad(juce::Colour(Palette::kSlateHi), progBox.getX(), progBox.getY(),
                                  juce::Colour(Palette::kSlateDeep), progBox.getX(), progBox.getBottom(), false);
        g.setGradientFill(grad);
        g.fillRoundedRectangle(progBox, 7.5f);

        drawPanelCaption(g, "PROGRAM / DATA", { 1094.0f, 80.0f, 104.0f, 14.0f },
                         9.2f, Palette::kAmber, Face::ArchivoSemi, juce::Justification::centred, 0.04f);
        drawPanelCaption(g, "SLOTS", { 834.0f, 189.0f, 250.0f, 13.0f },
                         8.8f, Palette::kInkShiftSlate, Face::Michroma, juce::Justification::centred, 0.08f);
    }

    // 6. Upper-Right Pure Signal Red Brand Expanse (x: 1330..1560)
    {
        const juce::Rectangle<float> titleRect(1328.0f, 114.0f, 232.0f, 44.0f);
        g.setFont(makeFont(Face::JostSemi, 31.0f, -0.01f));
        g.setColour(juce::Colours::black.withAlpha(0.34f));
        g.drawText("OpenAM-NL3-HW", titleRect.translated(1.4f, 1.8f), juce::Justification::centred, false);
        g.setColour(juce::Colour(0xFFF6F8FAu));
        g.drawText("OpenAM-NL3-HW", titleRect, juce::Justification::centred, false);

        g.setColour(juce::Colour(Palette::kInkWhite).withAlpha(0.55f));
        g.fillRect(1344.0f, 163.0f, 200.0f, 1.4f);

        drawPanelCaption(g, "HARDWARE SYNTHESIZER  |  24 VOICES", { 1326.0f, 171.0f, 236.0f, 16.0f },
                         9.6f, Palette::kInkWhite, Face::JostMed, juce::Justification::centred, 0.08f);
        drawPanelCaption(g, "MC68331 + 6x DSP56362", { 1326.0f, 191.0f, 236.0f, 14.0f },
                         9.2f, 0xFFFFD8C8u, Face::Mono, juce::Justification::centred, 0.04f);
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

        // SHIFT legend printed cleanly onto the red lower-left pocket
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
    g.fillRect(737.0f, 288.0f, 2.4f, 314.0f);
    // OSC 2 amber tab starting at the internal divider
    {
        juce::Path tab;
        tab.startNewSubPath(738.0f, 304.5f);
        tab.lineTo(738.0f, 288.0f);
        tab.lineTo(822.0f, 288.0f);
        tab.lineTo(816.5f, 304.5f);
        tab.closeSubPath();
        g.setColour(juce::Colour(Palette::kAmber));
        g.fillPath(tab);
        drawPanelCaption(g, "OSC 2", { 744.0f, 288.5f, 70.0f, 16.0f }, 10.6f,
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
    drawLfoWaveIcons(g, { 338.0f, 344.0f });
    drawLfoWaveIcons(g, { 338.0f, 493.0f });
    drawOscWaveIcons(g, { 682.0f, 344.0f });
    drawOscWaveIcons(g, { 910.0f, 344.0f });

    // LFO 1 / LFO 2 / MOD ENV destination legends
    auto drawDestPairs = [&](float cx, float cy, const char* l0, const char* l1, const char* l2,
                             const char* r0, const char* r1, const char* r2) {
        const float ys[3] = { cy - 13.0f, cy, cy + 13.0f };
        const char* lefts[3]  = { l0, l1, l2 };
        const char* rights[3] = { r0, r1, r2 };
        for (int i = 0; i < 3; ++i) {
            drawPanelCaption(g, lefts[i],  { cx - 44.0f, ys[i] - 6.0f, 40.0f, 12.0f }, 8.5f, Palette::kInkWhite, Face::ArchivoCond, juce::Justification::centredRight);
            drawPanelCaption(g, rights[i], { cx + 4.0f,  ys[i] - 6.0f, 44.0f, 12.0f }, 8.5f, Palette::kInkWhite, Face::ArchivoCond, juce::Justification::centredLeft);
        }
    };
    drawDestPairs(444.0f, 344.0f, "SHAPE", "FILTER", "OSC", "OSCMOD", "OSCMIX", "AMP");
    drawDestPairs(444.0f, 493.0f, "SHAPE", "FILTER", "OSC", "OSCMOD", "RES", "PAN");
    drawDestPairs(446.0f, 646.0f, "SHAPE", "FILTER", "OSC", "OSCMOD", "OSCMIX", "LFO1");

    // OSC 1 & 2 authentic Clavia pills and icons
    drawDarkPill(g, { 662.0f, 474.0f, 40.0f, 14.0f }, "FM");
    drawDarkPill(g, { 659.0f, 580.0f, 46.0f, 13.0f }, "FM Amt");
    drawDarkPill(g, { 887.0f, 580.0f, 46.0f, 13.0f }, "FM Amt");
    drawPanelCaption(g, "Pitch", { 754.0f, 306.0f, 92.0f, 14.0f }, 9.6f, Palette::kInkWhite, Face::ArchivoSemi);
    drawDarkPill(g, { 754.0f, 369.0f, 44.0f, 14.0f }, "Carrier");
    drawDarkPill(g, { 802.0f, 369.0f, 44.0f, 14.0f }, "Modulat");
    drawNoiseFilterIcons(g, { 800.0f, 540.0f }, kEncRingR + 4.0f);

    // Authentic radial calibration scale numbers around all calibrated encoders
    constexpr float kScaleR = kEncRingR + 13.0f;
    const std::initializer_list<std::pair<float, const char*>> kLfoRateScale = {
        { -128.0f, "34s" }, { -92.0f, "6s" }, { -56.0f, "2s" }, { -18.0f, "2Hz" },
        { 18.0f, "8Hz" }, { 56.0f, "30Hz" }, { 92.0f, "100" }, { 128.0f, "540" }
    };
    const std::initializer_list<std::pair<float, const char*>> kEnvTimeScale = {
        { -126.0f, "0" }, { -90.0f, "5m" }, { -54.0f, "50m" }, { -18.0f, ".3s" },
        { 18.0f, "1.5" }, { 54.0f, "5s" }, { 90.0f, "15s" }, { 126.0f, "45s" }
    };
    const std::initializer_list<std::pair<float, const char*>> kZeroToTenScale = {
        { -126.0f, "0" }, { -72.0f, "3" }, { 0.0f, "6" }, { 72.0f, "9" }, { 126.0f, "10" }
    };
    const std::initializer_list<std::pair<float, const char*>> kFreqScale = {
        { -126.0f, "12" }, { -90.0f, "45" }, { -54.0f, "120" }, { -18.0f, "300" },
        { 18.0f, "800" }, { 54.0f, "2k" }, { 90.0f, "6k" }, { 126.0f, "20k" }
    };

    drawEncoderScale(g, { 234.0f, 362.0f }, kScaleR, kLfoRateScale);
    drawEncoderScale(g, { 556.0f, 362.0f }, kScaleR, kZeroToTenScale);
    drawEncoderScale(g, { 234.0f, 511.0f }, kScaleR, kLfoRateScale);
    drawEncoderScale(g, { 556.0f, 511.0f }, kScaleR, kZeroToTenScale);
    drawEncoderScale(g, { 234.0f, 660.0f }, kScaleR, kEnvTimeScale);
    drawEncoderScale(g, { 344.0f, 660.0f }, kScaleR, kEnvTimeScale);
    drawEncoderScale(g, { 556.0f, 660.0f }, kScaleR, kZeroToTenScale);
    drawEncoderScale(g, { 682.0f, 668.0f }, kScaleR, kZeroToTenScale);

    drawEncoderScale(g, { 1044.0f, 362.0f }, kScaleR, kEnvTimeScale);
    drawEncoderScale(g, { 1150.0f, 362.0f }, kScaleR, kEnvTimeScale);
    drawEncoderScale(g, { 1256.0f, 362.0f }, kScaleR, kZeroToTenScale);
    drawEncoderScale(g, { 1362.0f, 362.0f }, kScaleR, kEnvTimeScale);
    drawEncoderScale(g, { 1494.0f, 362.0f }, kScaleR, kZeroToTenScale);

    drawEncoderScale(g, { 1044.0f, 512.0f }, kScaleR, kEnvTimeScale);
    drawEncoderScale(g, { 1142.0f, 512.0f }, kScaleR, kEnvTimeScale);
    drawEncoderScale(g, { 1240.0f, 512.0f }, kScaleR, kZeroToTenScale);
    drawEncoderScale(g, { 1338.0f, 512.0f }, kScaleR, kEnvTimeScale);
    drawEncoderScale(g, { 1494.0f, 512.0f }, kScaleR, kZeroToTenScale);

    drawEncoderScale(g, { 1044.0f, 653.0f }, kScaleR, kFreqScale);
    drawEncoderScale(g, { 1274.0f, 653.0f }, kScaleR, kZeroToTenScale);
    drawEncoderScale(g, { 1422.0f, 653.0f }, kScaleR, kFreqScale);

    // Osc Mod mode legend + Osc Mix left/right captions
    drawPanelCaption(g, "FILT  DIST  DM", { 734.0f, 628.0f, 104.0f, 13.0f }, 8.6f, Palette::kInkWhite, Face::ArchivoCond);
    drawPanelCaption(g, "FM   DFM   RM",  { 734.0f, 642.0f, 104.0f, 13.0f }, 8.6f, Palette::kInkWhite, Face::ArchivoCond);
    drawPanelCaption(g, "Osc1", { 856.0f, 695.0f, 30.0f, 12.0f }, 8.4f, Palette::kInkWhite, Face::ArchivoCond);
    drawPanelCaption(g, "Osc2", { 932.0f, 695.0f, 30.0f, 12.0f }, 8.4f, Palette::kInkWhite, Face::ArchivoCond);

    // AMP ENV & FILTER ADSR silhouettes + Filter icons & Single/Multi sub-bars
    drawAdsrIcon(g, { 1202.0f, 300.0f }, false);
    drawAdsrIcon(g, { 1202.0f, 449.0f }, false);
    drawFilterCutoffIcon(g, { 998.0f, 610.0f });
    drawFilterResIcon(g, { 1232.0f, 610.0f });

    drawAmberSubBar(g, { 1102.0f, 586.0f, 118.0f, 16.0f }, "Single Filter");
    drawPanelCaption(g, "LP / HP / BP", { 1102.0f, 614.0f, 60.0f, 12.0f }, 8.2f, Palette::kInkWhite, Face::ArchivoCond);
    drawPanelCaption(g, "BR / CLS / DST", { 1102.0f, 627.0f, 60.0f, 12.0f }, 8.0f, Palette::kInkWhite, Face::ArchivoCond);
    drawPanelCaption(g, "24 / 12 / 6dB", { 1166.0f, 620.0f, 56.0f, 13.0f }, 8.2f, Palette::kInkWhite, Face::ArchivoCond);

    drawAmberSubBar(g, { 1376.0f, 586.0f, 170.0f, 16.0f }, "Multi Filter");
    drawPanelCaption(g, "VELOCITY", { 1384.0f, 514.0f, 60.0f, 12.0f }, 8.5f, Palette::kInkWhite, Face::ArchivoCond);

    // Subtle silkscreen tagline right-aligned on dark bottom lip
    drawPanelCaption(g, "ADVANCED SUBTRACTIVE SYNTHESIZER", { 1190.0f, 728.5f, 364.0f, 13.0f },
                     8.6f, Palette::kInkWhite, Face::Michroma, juce::Justification::centredRight, 0.14f);

    // 12. Authentic Nord Lead 3 Left-Hand Cheek Overlay: Dark Slate Lexan + Iconic Diagonal Red Corner Slash!
    {
        juce::Path cheekLexan;
        constexpr float x0 = 38.0f;
        constexpr float x1 = 240.0f;
        constexpr float y0 = 746.0f;
        constexpr float yDiagLeft = 876.0f;
        constexpr float yDiagRight = 934.0f;
        constexpr float r = 8.0f;

        cheekLexan.startNewSubPath(x0 + r, y0);
        cheekLexan.lineTo(x1 - r, y0);
        cheekLexan.quadraticTo(x1, y0, x1, y0 + r);
        cheekLexan.lineTo(x1, yDiagRight - r);
        cheekLexan.quadraticTo(x1, yDiagRight, x1 - r, yDiagRight - 2.0f);
        cheekLexan.lineTo(x0 + r, yDiagLeft + 2.0f);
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

        // Sweeping steel-grey accent band behind the wooden Pitch Stick (signature NL3 keyboard graphic!)
        g.saveState();
        g.reduceClipRegion(cheekLexan);
        juce::Path greyAccent;
        greyAccent.startNewSubPath(x0, y0);
        greyAccent.lineTo(x1, y0);
        greyAccent.lineTo(x1, 838.0f);
        greyAccent.quadraticTo(174.0f, 832.0f, 146.0f, 824.0f);
        greyAccent.lineTo(x0, 824.0f);
        greyAccent.closeSubPath();
        juce::ColourGradient accGrad(juce::Colour(Palette::kModuleGreyHi).withAlpha(0.75f), x0, y0,
                                     juce::Colour(Palette::kModuleGreyLo).withAlpha(0.65f), x0, 838.0f, false);
        g.setGradientFill(accGrad);
        g.fillPath(greyAccent);
        g.restoreState();

        // Crisp Pitch Stick & Mod Wheel silkscreen labels
        drawPanelCaption(g, "Pitch Stick", { 54.0f, 759.0f, 114.0f, 15.0f }, 10.2f, Palette::kInkWhite, Face::ArchivoSemi);
        drawPanelCaption(g, "Mod Wheel",   { 168.0f, 781.0f, 66.0f, 14.0f }, 9.2f,  Palette::kInkWhite, Face::ArchivoSemi);

        // Subtle left-right bend arrows below the horizontal Pitch Stick slot
        g.setColour(juce::Colour(Palette::kAmber).withAlpha(0.75f));
        g.drawLine(76.0f, 830.0f, 146.0f, 830.0f, 1.0f);
        juce::Path arrL, arrR;
        arrL.addTriangle(72.0f, 830.0f, 78.0f, 826.5f, 78.0f, 833.5f);
        arrR.addTriangle(150.0f, 830.0f, 144.0f, 826.5f, 144.0f, 833.5f);
        g.fillPath(arrL);
        g.fillPath(arrR);
        g.fillRect(110.2f, 826.5f, 1.6f, 7.0f);
    }
}

void Nl3Panel::paintTopBar(juce::Graphics& g) {
    juce::ColourGradient barGrad(juce::Colour(Palette::kTopBarHi), 0.0f, 0.0f,
                                 juce::Colour(Palette::kTopBarLo), 0.0f, topBarRect_.getBottom(), false);
    g.setGradientFill(barGrad);
    g.fillRect(topBarRect_);
    g.setColour(juce::Colour(Palette::kTopBarBorder));
    g.drawHorizontalLine(int(topBarRect_.getBottom()) - 1, 0.0f, float(kLogicalW));

    // Monogram Nord-red plugin badge
    const juce::Rectangle<float> badge(14.0f, 8.0f, 124.0f, 26.0f);
    juce::ColourGradient badgeGrad(juce::Colour(Palette::kNordRedHi), badge.getX(), badge.getY(),
                                   juce::Colour(Palette::kNordRedLo), badge.getX(), badge.getBottom(), false);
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
        statusTxt = "Nord Lead 3 " + juce::String(state_.hw.romVersion) + "  |  MC68331 + 6x DSP56362";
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
        if (hoveredUtil_ == int(i)) { topHex = 0xFF343844u; botHex = 0xFF242730u; }
        if (active) { topHex = Palette::kNordRedHi; botHex = Palette::kNordRedLo; }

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
    // 1. 2x16 HD44780 LCD with iconic beveled Nord-Red frame
    drawHd44780Lcd(g, lcdBezelRect_, state_.hw.lcdRaw0, state_.hw.lcdRaw1,
                   state_.hw.lcdCgram, state_.hw.romLoaded);

    // 2. 3-Digit Red 7-Segment Pitch LED Display inside OSC 2 (dark when unbooted)
    g.setColour(juce::Colour(0xFF0E0608u));
    g.fillRoundedRectangle(sevenSegRect_.expanded(1.5f), 4.5f);
    g.setColour(juce::Colour(0xFF1C0A0Eu));
    g.fillRoundedRectangle(sevenSegRect_, 3.5f);
    g.setColour(juce::Colours::white.withAlpha(0.12f));
    g.drawRoundedRectangle(sevenSegRect_, 3.5f, 0.85f);

    for (int d = 0; d < 3; ++d) {
        const juce::Rectangle<float> dr(sevenSegRect_.getX() + 10.0f + float(d) * 26.0f,
                                        sevenSegRect_.getY() + 6.5f, 18.0f, 31.0f);
        const uint8_t segVal = state_.hw.romLoaded ? state_.hw.sevenSegRaw[size_t(d)] : 0xFFu;
        drawSevenSegDigit(g, dr, segVal);
    }

    // 3. Large smooth-skirt Program / Data Rotary Dial
    drawMasterDial(g, dialCenter_.x, dialCenter_.y, kDialR, dialAngle_,
                   hoveredDial_, dragKind_ == DragKind::Dial);

    // 4. Tasteful vertical 6x DSP56362 silicon activity micro-LEDs on upper-right red zone
    for (int i = 0; i < 6; ++i) {
        const float ly = 96.0f + float(i) * 24.0f;
        const bool active = state_.hw.dspActivity[size_t(i)] > 0.002f;
        drawLedDot(g, 1296.0f, ly, 3.0f, active, (i == 0) ? LedColor::Red : LedColor::Amber);
        drawPanelCaption(g, "D" + juce::String(i), { 1304.0f, ly - 6.0f, 22.0f, 12.0f },
                         8.6f, active ? 0xFFFFFFFFu : 0xFFE2B8B8u, Face::Mono, juce::Justification::centredLeft);
    }

    // 5. Top-left MIDI In LED + Octave Shift 5 LEDs + Keyboard Split/Focus + Filter Velocity LED
    const bool midiLit = (state_.hw.midiRxCount > 0) && state_.hw.romLoaded;
    drawLedDot(g, 168.0f, 124.0f, 3.2f, midiLit, LedColor::Red);

    static constexpr const char* kOctLbls[5] = { "-2", "-1", "0", "+1", "+2" };
    for (int i = 0; i < 5; ++i) {
        const float lx = 78.0f + float(i) * 26.0f;
        drawLedDot(g, lx, 200.0f, 2.8f, i == 2, LedColor::Green);
        drawPanelCaption(g, kOctLbls[i], { lx - 10.0f, 207.0f, 20.0f, 11.0f }, 8.0f, Palette::kInkMuted, Face::ArchivoCond);
    }

    const bool booted = state_.hw.romLoaded;
    drawLedDot(g, 416.0f, 124.0f, 3.0f, booted && state_.hw.isLedOn(nl3::hw::LED_KB_SPLIT), LedColor::Red);
    drawLedDot(g, 416.0f, 154.0f, 3.0f, booted && state_.hw.isLedOn(nl3::hw::LED_KB_FOCUS), LedColor::Green);
    drawLedDot(g, 1414.0f, 500.0f, 3.2f, booted && state_.hw.isLedOn(nl3::hw::LED_FLT_VEL), LedColor::Green);

    // 6. Morph Assign active-latch green LEDs directly beside VEL / KBD / A.T. / WHL
    static constexpr int kMorphIds[4] = {
        nl3::hw::BTN_MORPH_VEL, nl3::hw::BTN_MORPH_KB,
        nl3::hw::BTN_MORPH_AT,  nl3::hw::BTN_MORPH_WHEEL
    };
    static constexpr float kMorphY[4] = { 337.0f, 393.0f, 449.0f, 505.0f };
    for (int i = 0; i < 4; ++i) {
        drawLedDot(g, 62.0f, kMorphY[i], 3.3f, latchedMorphBtnId_ == kMorphIds[i], LedColor::Green);
    }
}

void Nl3Panel::paintPitchAndMod(juce::Graphics& g) {
    drawStoneModWheel(g, modWheelRect_, state_.modWheel, dragKind_ == DragKind::ModWheel);
    drawWoodenPitchStick(g, pitchStickRect_, state_.pitchStick, dragKind_ == DragKind::PitchStick);
}

void Nl3Panel::paintKeybed(juce::Graphics& g) {
    // Deep obsidian keybed tray right of the left performance cheek, framed cleanly to the right wood cheek
    const juce::Rectangle<float> tray(246.0f, 744.0f, float(kLogicalW) - 272.0f, float(kLogicalHBase) - 754.0f);
    g.setColour(juce::Colour(0xFF0C0D11u));
    g.fillRect(tray);

    // Authentic Nord Lead 3 red bent-metal overhang lip above the 49-key keybed
    juce::ColourGradient redLip(juce::Colour(Palette::kNordRedHi), 0.0f, 744.0f,
                                juce::Colour(Palette::kNordRedEdge), 0.0f, 751.0f, false);
    g.setGradientFill(redLip);
    g.fillRect(246.0f, 744.0f, float(kLogicalW) - 272.0f, 6.0f);

    // Crimson velvet felt strip tucked beneath the red overhang
    juce::ColourGradient felt(juce::Colour(0xFF4A060Au), 0.0f, keybedRect_.getY() - 5.0f,
                              juce::Colour(0xFFA8151Eu), 0.0f, keybedRect_.getY(), false);
    g.setGradientFill(felt);
    g.fillRect(keybedRect_.getX(), keybedRect_.getY() - 5.0f, keybedRect_.getWidth(), 5.0f);

    const float wkW = keybedRect_.getWidth() / float(kNumWhiteKeys);
    const float bkW = wkW * 0.62f;
    const float bkH = keybedRect_.getHeight() * 0.61f;

    // 1. Sculpted semi-weighted warm-ivory white keys
    int whiteIdx = 0;
    for (int i = 0; i < kNumKeys; ++i) {
        const int note = kFirstMidiNote + i;
        if (isBlackKey(note)) continue;

        const bool held = state_.heldNotes[size_t(note)];
        const juce::Rectangle<float> r(keybedRect_.getX() + float(whiteIdx) * wkW + 0.5f,
                                       keybedRect_.getY(), wkW - 1.2f, keybedRect_.getHeight());
        const juce::Colour topC(held ? 0xFFF2C2BEu : 0xFFFDFBF6u);
        const juce::Colour midC(held ? 0xFFE89E96u : 0xFFF3EFE5u);
        const juce::Colour botC(held ? 0xFFD4726Au : 0xFFDCD6C8u);

        juce::ColourGradient kg(topC, r.getX(), r.getY(), botC, r.getX(), r.getBottom(), false);
        kg.addColour(0.86, midC);
        g.setGradientFill(kg);
        g.fillRoundedRectangle(r, 3.0f);

        // Tactile front key bevel lip
        g.setColour(juce::Colour(held ? 0xFFB03E36u : 0xFFBDB6A6u));
        g.fillRect(r.getX() + 1.0f, r.getBottom() - (held ? 3.0f : 6.0f),
                   r.getWidth() - 2.0f, held ? 2.5f : 5.0f);

        if (held) {
            g.setColour(juce::Colour(Palette::kLedRedCore).withAlpha(0.82f));
            g.fillRect(r.getX() + 2.0f, r.getY() + 1.0f, r.getWidth() - 4.0f, 3.5f);
        }

        if (note % 12 == 0) {
            const int oct = (note / 12) - 1;
            drawPanelCaption(g, "C" + juce::String(oct),
                             { r.getX(), r.getBottom() - 22.0f, r.getWidth(), 12.0f },
                             9.2f, held ? 0xFF6B1410u : 0xFF888276u, Face::ArchivoSemi);
        }

        g.setColour(juce::Colour(0xFF28282Eu));
        g.drawRoundedRectangle(r, 3.0f, 0.7f);
        ++whiteIdx;
    }

    // Soft overhang cast shadow onto tops of white keys
    juce::ColourGradient topShadow(juce::Colours::black.withAlpha(0.46f), 0.0f, keybedRect_.getY(),
                                   juce::Colours::transparentBlack, 0.0f, keybedRect_.getY() + 15.0f, false);
    g.setGradientFill(topShadow);
    g.fillRect(keybedRect_.getX(), keybedRect_.getY(), keybedRect_.getWidth(), 15.0f);

    // 2. Glossy contoured 3D ebony black keys with angled front face & drop shadows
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

        g.setColour(juce::Colours::black.withAlpha(held ? 0.26f : 0.44f));
        g.fillRoundedRectangle(r.translated(2.5f, 3.5f), 2.5f);

        juce::ColourGradient bg(juce::Colour(held ? 0xFF4C191Du : 0xFF292B33u), r.getX(), r.getY(),
                                juce::Colour(held ? 0xFF22090Cu : 0xFF101116u), r.getX(), r.getBottom(), false);
        g.setGradientFill(bg);
        g.fillRoundedRectangle(r, 2.5f);

        const auto topFace = r.reduced(3.0f, 2.0f).withTrimmedBottom(held ? 8.0f : 15.0f);
        juce::ColourGradient ridge(juce::Colour(held ? 0xFF8C282Eu : 0xFF3E414Cu), topFace.getX(), topFace.getY(),
                                   juce::Colour(held ? 0xFF4A1418u : 0xFF1D1F26u), topFace.getX(), topFace.getBottom(), false);
        g.setGradientFill(ridge);
        g.fillRoundedRectangle(topFace, 1.5f);

        g.setColour(held ? juce::Colour(Palette::kLedRedCore).withAlpha(0.90f)
                         : juce::Colours::white.withAlpha(0.18f));
        g.fillRect(topFace.getX() + 1.0f, topFace.getBottom() - 1.5f, topFace.getWidth() - 2.0f, 1.8f);

        g.setColour(juce::Colours::black.withAlpha(0.82f));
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
    ensureStaticBackground();
    g.drawImageAt(staticBg_, 0, 0);

    paintTopBar(g);
    paintDynamicDisplaysAndBrandLeds(g);

    // 1. All 26 Infinite Rotary Encoders with authentic 15-bar flat-bottomed LED collars
    const bool booted = state_.hw.romLoaded;
    for (size_t i = 0; i < encoders_.size(); ++i) {
        const auto& enc = encoders_[i];
        const uint16_t mask = booted ? state_.hw.ringMask(enc.ringBase) : 0u;
        drawEncoderWithLedRing(g, enc.center.x, enc.center.y, kEncCapR, kEncRingR,
                               mask, enc.colorMode, enc.visualAngle,
                               hoveredEnc_ == int(i),
                               dragKind_ == DragKind::Encoder && dragIndex_ == int(i));
        drawPanelCaption(g, enc.label,
                         { enc.center.x - 40.0f, enc.center.y + kEncRingR + 4.0f, 80.0f, 13.0f },
                         9.6f, Palette::kInkWhite, Face::ArchivoSemi);
    }

    // 2. 4 Continuous Analog Pots (Master Level, Arp Rate, Glide Rate, Unison Detune)
    for (size_t i = 0; i < pots_.size(); ++i) {
        const auto& pot = pots_[i];
        drawAnalogPot(g, pot.center.x, pot.center.y, pot.radius, getPotValue(pot.potId),
                      hoveredPot_ == int(i), dragKind_ == DragKind::Pot && dragIndex_ == int(i),
                      pot.masterWedgeArc);
        if (!pot.masterWedgeArc) {
            drawPanelCaption(g, pot.label,
                             { pot.center.x - 32.0f, pot.center.y + pot.radius + 7.0f, 64.0f, 13.0f },
                             9.4f, Palette::kInkWhite, Face::ArchivoSemi);
        }
    }

    // 3. 2x3 Triangular Green LED Selector Windows (LFO 1/2 Wave + OSC 1/2 Wave)
    for (const auto& tw : triWindows_) {
        const int activeIdx = booted ? state_.hw.ledGroup6Index(tw.groupBase) : -1;
        drawTriLedWindow2x3(g, tw.center, activeIdx);
    }

    // 4. Tactile Hardware Buttons + Status LEDs + Color-Coded Shift Legends
    for (size_t i = 0; i < buttons_.size(); ++i) {
        const auto& b = buttons_[i];
        const bool pressed = (dragKind_ == DragKind::Button && dragIndex_ == int(i));
        const bool latched = (b.hwBtnId == nl3::hw::BTN_SHIFT && shiftLatched_) ||
                             (b.isMorphBtn && latchedMorphBtnId_ == b.hwBtnId);
        const bool hasLed  = (b.ledId != 0xFFFFu);
        const bool lit     = booted && hasLed && state_.hw.isLedOn(b.ledId);
        drawTactButton(g, b.bounds, b.label, b.shiftSub, pressed, hoveredBtn_ == int(i),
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
        drawPanelCaption(g, "Drop Clavia Nord Lead 3 OS ROM (.zip / .exe) or SysEx (.syx)",
                         getLocalBounds().toFloat(), 24.0f, 0xFFFFFFFFu, Face::JostSemi);
    }
}

} // namespace nl3ui
