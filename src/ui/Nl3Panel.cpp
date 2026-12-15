#include "ui/Nl3Panel.h"

#include <algorithm>
#include <cmath>

namespace nl3ui {

namespace {
constexpr float kEncCapR    = 16.0f;
constexpr float kEncRingR   = 23.8f;
constexpr float kPotR       = 14.5f;
constexpr float kDialR      = 25.0f;

constexpr int kFirstMidiNote = 36; // C2
constexpr int kNumKeys       = 49; // C2..C6 (4 octaves + C)

bool isBlackKey(int midiNote) {
    int m = midiNote % 12;
    return m == 1 || m == 3 || m == 6 || m == 8 || m == 10;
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

void Nl3Panel::buildLayout() {
    encoders_.clear();
    pots_.clear();
    buttons_.clear();
    ledGroups_.clear();
    utilBtns_.clear();

    topBarRect_ = { 0.0f, 0.0f, float(kLogicalW), 42.0f };

    // Top studio toolbar buttons (right-aligned)
    struct UDef { const char* lbl; float w; };
    const UDef uDefs[7] = {
        { "Load ROM",    84.0f },
        { "Import .syx", 86.0f },
        { "Init Sound",  82.0f },
        { "Init FM",     72.0f },
        { "Audition",    78.0f },
        { "Panic",       62.0f },
        { "Silicon",     74.0f }
    };
    float ux = float(kLogicalW) - 18.0f;
    for (int i = 6; i >= 0; --i) {
        ux -= uDefs[i].w;
        utilBtns_.push_back({ uDefs[i].lbl, i, { ux, 9.0f, uDefs[i].w, 24.0f } });
        ux -= 7.0f;
    }

    auto addEnc = [&](const char* label, int encId, uint16_t ringBase, float x, float y) {
        encoders_.push_back({ label, encId, ringBase, { x, y }, -0.6f });
    };
    auto addBtn = [&](const char* label, const char* shiftSub, int btnId, uint16_t ledId,
                      float x, float y, float w, float h = 21.0f, bool isSlot = false, bool isShift = false) {
        buttons_.push_back({ label, shiftSub, btnId, ledId, { x, y, w, h }, isSlot, isShift });
    };

    // =========================================================================
    // COL 1: MASTER / VOICE / MORPH / PITCH & MOD (x: 36..288, w=252)
    // =========================================================================
    // Upper block (y: 58..224): 4 Analog Pots + 6 Voice Mode Buttons
    pots_.push_back({ "MASTER", 0, { 70.0f, 96.0f } });
    pots_.push_back({ "ARP",    1, { 131.0f, 96.0f } });
    pots_.push_back({ "GLIDE",  2, { 192.0f, 96.0f } });
    pots_.push_back({ "UNISON", 3, { 253.0f, 96.0f } });

    addBtn("UNISON", "",      nl3::hw::BTN_UNISON,  nl3::hw::LED_UNISON,  48.0f, 144.0f, 72.0f, 20.0f);
    addBtn("MONO",   "LEG",   nl3::hw::BTN_MONO,    nl3::hw::LED_MONO,   126.0f, 144.0f, 72.0f, 20.0f);
    addBtn("GLIDE",  "",      nl3::hw::BTN_GLIDE,   nl3::hw::LED_GLIDE,  204.0f, 144.0f, 72.0f, 20.0f);

    addBtn("ARP",    "RUN",   nl3::hw::BTN_ARP_RUN, nl3::hw::LED_ARP_RUN, 48.0f, 185.0f, 72.0f, 20.0f);
    addBtn("VIB",    "",      nl3::hw::BTN_VIBRATO, nl3::hw::LED_VIBRATO,126.0f, 185.0f, 72.0f, 20.0f);
    addBtn("HOLD",   "SPLIT", nl3::hw::BTN_KB_HOLD, nl3::hw::LED_KB_HOLD,204.0f, 185.0f, 72.0f, 20.0f);

    // Middle block (y: 236..344): Morph Group + Octave Shift
    addBtn("VEL",   "", nl3::hw::BTN_MORPH_VEL,   0xFFFFu,  48.0f, 260.0f, 41.0f, 21.0f);
    addBtn("KBD",   "", nl3::hw::BTN_MORPH_KB,    0xFFFFu,  95.0f, 260.0f, 41.0f, 21.0f);
    addBtn("WHL",   "", nl3::hw::BTN_MORPH_WHEEL, 0xFFFFu, 142.0f, 260.0f, 41.0f, 21.0f);
    addBtn("A.T.",  "", nl3::hw::BTN_MORPH_AT,    0xFFFFu, 189.0f, 260.0f, 41.0f, 21.0f);
    addBtn("CLR",   "", nl3::hw::BTN_MORPH_CLEAR, 0xFFFFu, 236.0f, 260.0f, 40.0f, 21.0f);

    addBtn("OCT -", "", nl3::hw::BTN_OCT_DOWN, 0xFFFFu,  48.0f, 304.0f, 72.0f, 22.0f);
    addBtn("OCT +", "", nl3::hw::BTN_OCT_UP,   0xFFFFu, 128.0f, 304.0f, 72.0f, 22.0f);

    // Bottom block (y: 356..556): Sculpted Wooden Pitch Stick & Stone Mod Wheel
    pitchStickRect_ = { 54.0f,  380.0f, 108.0f, 148.0f };
    modWheelRect_   = { 184.0f, 380.0f,  84.0f, 148.0f };

    // =========================================================================
    // COL 2: DISPLAY / PROGRAM / SLOTS & LFO 1 / LFO 2 / MOD ENV (x: 300..724)
    // =========================================================================
    // Upper block (y: 58..244): Unified Display Window + Master Dial + Slots + Menu
    displayWindowRect_ = { 314.0f, 75.0f, 316.0f, 76.0f };
    lcdRect_           = { 322.0f, 83.0f, 214.0f, 60.0f };
    sevenSegRect_      = { 546.0f, 89.0f,  76.0f, 48.0f };
    dialCenter_        = { 676.0f, 113.0f };

    addBtn("SLOT A", "", nl3::hw::BTN_SLOT_A, nl3::hw::LED_SLOT_A, 314.0f, 168.0f, 60.0f, 21.0f, true);
    addBtn("SLOT B", "", nl3::hw::BTN_SLOT_B, nl3::hw::LED_SLOT_B, 380.0f, 168.0f, 60.0f, 21.0f, true);
    addBtn("SLOT C", "", nl3::hw::BTN_SLOT_C, nl3::hw::LED_SLOT_C, 446.0f, 168.0f, 60.0f, 21.0f, true);
    addBtn("SLOT D", "", nl3::hw::BTN_SLOT_D, nl3::hw::LED_SLOT_D, 512.0f, 168.0f, 60.0f, 21.0f, true);
    addBtn("SHIFT",  "", nl3::hw::BTN_SHIFT,  0xFFFFu,             582.0f, 168.0f, 60.0f, 21.0f, false, true);
    addBtn("STORE",  "", nl3::hw::BTN_STORE,  nl3::hw::LED_STORE,  648.0f, 168.0f, 62.0f, 21.0f);

    addBtn("SYNTH", "INIT", nl3::hw::BTN_SYNTH_MENU, 0xFFFFu,                314.0f, 204.0f, 52.0f, 20.0f);
    addBtn("SOUND", "FM",   nl3::hw::BTN_SOUND_MENU, 0xFFFFu,                372.0f, 204.0f, 52.0f, 20.0f);
    addBtn("PERF",  "",     nl3::hw::BTN_PERF_MODE,  nl3::hw::LED_PERF_MODE, 430.0f, 204.0f, 50.0f, 20.0f);
    addBtn("BANK",  "",     nl3::hw::BTN_BANK,       nl3::hw::LED_BANK,      486.0f, 204.0f, 50.0f, 20.0f);
    addBtn("MIDI",  "",     nl3::hw::BTN_MIDI_MENU,  0xFFFFu,                542.0f, 204.0f, 48.0f, 20.0f);
    addBtn("SYS",   "",     nl3::hw::BTN_SYS_MENU,   0xFFFFu,                596.0f, 204.0f, 44.0f, 20.0f);
    addBtn("UP",    "",     nl3::hw::BTN_NAV_UP,     0xFFFFu,                648.0f, 204.0f, 29.0f, 20.0f);
    addBtn("DN",    "",     nl3::hw::BTN_NAV_DOWN,   0xFFFFu,                681.0f, 204.0f, 29.0f, 20.0f);

    // Lower block (y: 256..556): LFO 1 | LFO 2 | MOD ENV
    addEnc("RATE",   nl3::hw::ENC_LFO1_RATE, 0x000, 358.0f, 312.0f);
    addEnc("AMOUNT", nl3::hw::ENC_LFO1_AMT,  0x0C0, 358.0f, 404.0f);
    addBtn("WAVE", "", nl3::hw::BTN_LFO1_WAVE, 0xFFFFu, 316.0f, 474.0f, 48.0f, 20.0f);
    addBtn("DEST", "", nl3::hw::BTN_LFO1_DEST, 0xFFFFu, 316.0f, 504.0f, 48.0f, 20.0f);
    ledGroups_.push_back({ 0x024, 6, false, { "TRI", "SAW", "SQR", "S&H", "RND", "S/N" }, { 378.0f, 464.0f }, 14.0f });

    addEnc("RATE",   nl3::hw::ENC_LFO2_RATE, 0x030, 492.0f, 312.0f);
    addEnc("AMOUNT", nl3::hw::ENC_LFO2_AMT,  0x0F0, 492.0f, 404.0f);
    addBtn("WAVE", "", nl3::hw::BTN_LFO2_WAVE, 0xFFFFu, 450.0f, 474.0f, 48.0f, 20.0f);
    addBtn("DEST", "", nl3::hw::BTN_LFO2_DEST, 0xFFFFu, 450.0f, 504.0f, 48.0f, 20.0f);
    ledGroups_.push_back({ 0x054, 6, false, { "TRI", "SAW", "SQR", "S&H", "RND", "S/N" }, { 512.0f, 464.0f }, 14.0f });

    addEnc("ATTACK", nl3::hw::ENC_MOD_ENV_ATK, 0x060, 610.0f, 312.0f);
    addEnc("DECAY",  nl3::hw::ENC_MOD_ENV_DCY, 0x090, 682.0f, 312.0f);
    addEnc("AMOUNT", nl3::hw::ENC_MOD_ENV_AMT, 0x120, 646.0f, 404.0f);
    addBtn("MOD DEST", "", nl3::hw::BTN_MOD_ENV_DEST, 0xFFFFu, 608.0f, 488.0f, 76.0f, 21.0f);

    // =========================================================================
    // COL 3: OSCILLATORS 1 & 2 & MULTI-FILTER (x: 736..1094, w=358)
    // =========================================================================
    // Upper block (y: 58..296): Oscillator 1 & 2
    addEnc("OSC1 SHP", nl3::hw::ENC_OSC1_SHAPE, 0x150,  784.0f, 114.0f);
    addEnc("COARSE",   nl3::hw::ENC_OSC_COARSE, 0x1B0,  870.0f, 114.0f);
    addEnc("FINE",     nl3::hw::ENC_OSC_FINE,   0x1E0,  956.0f, 114.0f);
    addEnc("OSC MOD",  nl3::hw::ENC_OSC_MOD,    0x180, 1042.0f, 114.0f);

    addEnc("OSC2 SHP", nl3::hw::ENC_OSC2_SHAPE, 0x210,  784.0f, 204.0f);
    addEnc("OSC MIX",  nl3::hw::ENC_OSC_MIX,    0x240,  870.0f, 204.0f);

    addBtn("OSC 1 WV", "KBT",  nl3::hw::BTN_OSC1_WAVE,    nl3::hw::LED_OSC1_KBT, 924.0f, 174.0f, 72.0f, 20.0f);
    addBtn("OSC 2 WV", "KBT",  nl3::hw::BTN_OSC2_WAVE,    nl3::hw::LED_OSC2_KBT,1006.0f, 174.0f, 72.0f, 20.0f);
    addBtn("SYNC",     "DUAL", nl3::hw::BTN_OSC_SYNC,     nl3::hw::LED_OSC_SYNC, 924.0f, 216.0f, 72.0f, 20.0f);
    addBtn("FM / MOD", "",     nl3::hw::BTN_OSC_MOD_TYPE, nl3::hw::LED_OSC_DUAL,1006.0f, 216.0f, 72.0f, 20.0f);

    // Horizontal Waveform LED indicators neatly tucked along the bottom rail of Osc section (ZERO border collision!)
    ledGroups_.push_back({ 0x114, 3, true, { "SIN", "TRI", "SAW", "", "", "" },    { 762.0f, 276.0f }, 44.0f });
    ledGroups_.push_back({ 0x144, 4, true, { "SIN", "TRI", "SAW", "NOI", "", "" }, { 922.0f, 276.0f }, 42.0f });

    // Lower block (y: 308..556): Multi-Filter & Filter Envelope
    addEnc("FREQ 1",   nl3::hw::ENC_FLT1_FREQ,   0x070,  784.0f, 360.0f);
    addEnc("RESON",    nl3::hw::ENC_FLT_RES,     0x100,  870.0f, 360.0f);
    addEnc("FREQ 2",   nl3::hw::ENC_FLT2_FREQ,   0x190,  956.0f, 360.0f);
    addEnc("ENV AMT",  nl3::hw::ENC_FLT_ENV_AMT, 0x250, 1042.0f, 360.0f);

    addEnc("FLT ATK",  nl3::hw::ENC_FLT_ATK, 0x040,  784.0f, 444.0f);
    addEnc("FLT DCY",  nl3::hw::ENC_FLT_DCY, 0x0D0,  870.0f, 444.0f);
    addEnc("FLT SUS",  nl3::hw::ENC_FLT_SUS, 0x160,  956.0f, 444.0f);
    addEnc("FLT REL",  nl3::hw::ENC_FLT_REL, 0x1F0, 1042.0f, 444.0f);

    // 5 Filter mode buttons with generous air gap below Row 2 labels AND room for VEL sub-legend!
    addBtn("TYPE",  "",    nl3::hw::BTN_FLT_TYPE,   0xFFFFu,               752.0f, 512.0f, 60.0f, 21.0f);
    addBtn("MULTI", "",    nl3::hw::BTN_FLT_MULTI,  0xFFFFu,               819.0f, 512.0f, 60.0f, 21.0f);
    addBtn("KBT",   "",    nl3::hw::BTN_FLT_KB_TRK, nl3::hw::LED_FLT_KB_TRK, 886.0f, 512.0f, 58.0f, 21.0f);
    addBtn("DIST",  "VEL", nl3::hw::BTN_FLT_DIST,   nl3::hw::LED_FLT_DIST, 951.0f, 512.0f, 58.0f, 21.0f);
    addBtn("MODE",  "",    nl3::hw::BTN_FLT_MODE,   nl3::hw::LED_FLT_VEL, 1016.0f, 512.0f, 62.0f, 21.0f);

    // =========================================================================
    // COL 4: AMPLIFIER ENVELOPE, NORD SIGNATURE & LIVE STUDIO MONITOR (x: 1106..1404)
    // =========================================================================
    addEnc("ATTACK",  nl3::hw::ENC_AMP_ATK, 0x010, 1162.0f, 124.0f);
    addEnc("DECAY",   nl3::hw::ENC_AMP_DCY, 0x0A0, 1255.0f, 124.0f);
    addEnc("SUSTAIN", nl3::hw::ENC_AMP_SUS, 0x130, 1348.0f, 124.0f);
    addEnc("RELEASE", nl3::hw::ENC_AMP_REL, 0x1C0, 1204.0f, 224.0f);
    addEnc("GAIN",    nl3::hw::ENC_GAIN,    0x220, 1306.0f, 224.0f);

    faceMonitorRect_ = { 1120.0f, 412.0f, 270.0f, 132.0f };

    // Playable 49-key Semi-Weighted Keybed (with 10px bottom bezel rail so resize corner stays clear)
    keybedRect_    = { 34.0f, 580.0f, float(kLogicalW) - 68.0f, 188.0f };

    // Collapsible Silicon Hardware Inspector
    inspectorRect_ = { 18.0f, 790.0f, float(kLogicalW) - 36.0f, 110.0f };
}

void Nl3Panel::resized() {}

float Nl3Panel::getPotValue(int potId) const {
    switch (potId) {
        case 0: return state_.masterLevel;
        case 1: return state_.arpRate;
        case 2: return state_.glideRate;
        case 3: return state_.unisonAmt;
        default: return 0.5f;
    }
}

void Nl3Panel::setPotValue(int potId, float v) {
    v = std::clamp(v, 0.0f, 1.0f);
    switch (potId) {
        case 0: processor_.setMasterLevel(v); state_.masterLevel = v; break;
        case 1: processor_.setArpRate(v);     state_.arpRate = v;     break;
        case 2: processor_.setGlideRate(v);   state_.glideRate = v;   break;
        case 3: processor_.setUnisonAmt(v);   state_.unisonAmt = v;   break;
        default: break;
    }
}

void Nl3Panel::openRomPicker() {
    fileChooser_ = std::make_unique<juce::FileChooser>(
        "Select Clavia Nord Lead 3 OS ROM (.zip / .exe / .bin)",
        juce::File::getSpecialLocation(juce::File::userHomeDirectory).getChildFile("Downloads"),
        "*.zip;*.exe;*.bin");
    fileChooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [this](const juce::FileChooser& fc) {
            auto f = fc.getResult();
            if (f.existsAsFile()) {
                processor_.loadRomFromFile(f, true);
                refreshState();
            }
        });
}

void Nl3Panel::openSysexPicker() {
    fileChooser_ = std::make_unique<juce::FileChooser>(
        "Import Nord Lead 3 Patch / Bank SysEx (.syx)",
        juce::File::getSpecialLocation(juce::File::userDocumentsDirectory),
        "*.syx;*.mid");
    fileChooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [this](const juce::FileChooser& fc) {
            auto f = fc.getResult();
            if (f.existsAsFile()) {
                processor_.importSysexFromFile(f);
                refreshState();
            }
        });
}

int Nl3Panel::hitTestKeybed(juce::Point<float> pos) const {
    if (!keybedRect_.contains(pos)) return -1;

    constexpr int kNumWhite = 29;
    const float wkW = keybedRect_.getWidth() / float(kNumWhite);
    const float bkW = wkW * 0.62f;
    const float bkH = keybedRect_.getHeight() * 0.62f;

    int whiteIdx = 0;
    for (int i = 0; i < kNumKeys; ++i) {
        int note = kFirstMidiNote + i;
        if (!isBlackKey(note)) {
            ++whiteIdx;
        } else {
            float bx = keybedRect_.getX() + float(whiteIdx) * wkW - bkW * 0.5f;
            if (juce::Rectangle<float>(bx, keybedRect_.getY(), bkW, bkH).contains(pos)) return note;
        }
    }

    whiteIdx = 0;
    for (int i = 0; i < kNumKeys; ++i) {
        int note = kFirstMidiNote + i;
        if (!isBlackKey(note)) {
            float wx = keybedRect_.getX() + float(whiteIdx) * wkW;
            if (juce::Rectangle<float>(wx, keybedRect_.getY(), wkW, keybedRect_.getHeight()).contains(pos)) return note;
            ++whiteIdx;
        }
    }
    return -1;
}

void Nl3Panel::mouseMove(const juce::MouseEvent& e) {
    auto p = e.position;
    hoveredEnc_ = hoveredPot_ = hoveredBtn_ = hoveredUtil_ = -1;
    hoveredDial_ = false;

    for (size_t i = 0; i < utilBtns_.size(); ++i) {
        if (utilBtns_[i].bounds.contains(p)) { hoveredUtil_ = int(i); repaint(); return; }
    }
    if (p.getDistanceFrom(dialCenter_) <= kDialR + 6.0f) { hoveredDial_ = true; repaint(); return; }
    for (size_t i = 0; i < encoders_.size(); ++i) {
        if (p.getDistanceFrom(encoders_[i].center) <= kEncRingR + 5.0f) { hoveredEnc_ = int(i); repaint(); return; }
    }
    for (size_t i = 0; i < pots_.size(); ++i) {
        if (p.getDistanceFrom(pots_[i].center) <= kPotR + 6.0f) { hoveredPot_ = int(i); repaint(); return; }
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
    auto p = e.position;
    dragKind_ = DragKind::None;
    dragIndex_ = -1;
    dragLastX_ = p.x;
    dragLastY_ = p.y;
    dragAccum_ = 0.0f;

    for (const auto& ub : utilBtns_) {
        if (ub.bounds.contains(p)) {
            switch (ub.id) {
                case 0: openRomPicker(); break;
                case 1: openSysexPicker(); break;
                case 2: processor_.triggerInitSound(false); break;
                case 3: processor_.triggerInitSound(true); break;
                case 4: processor_.triggerAuditionChord(!state_.auditionOn); break;
                case 5: processor_.sendAllNotesOff(); break;
                case 6: setInspectorVisible(!showInspector_); break;
                default: break;
            }
            return;
        }
    }

    for (size_t i = 0; i < encoders_.size(); ++i) {
        if (p.getDistanceFrom(encoders_[i].center) <= kEncRingR + 5.0f) {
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
        if (p.getDistanceFrom(pots_[i].center) <= kPotR + 6.0f) {
            dragKind_ = DragKind::Pot;
            dragIndex_ = int(i);
            return;
        }
    }

    if (pitchStickRect_.contains(p)) {
        dragKind_ = DragKind::PitchStick;
        float norm = std::clamp(((p.x - pitchStickRect_.getCentreX()) / (pitchStickRect_.getWidth() * 0.40f)), -1.0f, 1.0f);
        processor_.setPitchStick(norm);
        state_.pitchStick = norm;
        repaint();
        return;
    }
    if (modWheelRect_.contains(p)) {
        dragKind_ = DragKind::ModWheel;
        float norm = 1.0f - std::clamp((p.y - modWheelRect_.getY() - 14.0f) / (modWheelRect_.getHeight() - 28.0f), 0.0f, 1.0f);
        processor_.setModWheel(norm);
        state_.modWheel = norm;
        repaint();
        return;
    }

    for (size_t i = 0; i < buttons_.size(); ++i) {
        if (buttons_[i].bounds.contains(p)) {
            dragKind_ = DragKind::Button;
            dragIndex_ = int(i);
            processor_.setPanelButton(buttons_[i].hwBtnId, true);
            repaint();
            return;
        }
    }

    int note = hitTestKeybed(p);
    if (note >= 0) {
        dragKind_ = DragKind::Keybed;
        activeNote_ = note;
        processor_.sendVirtualNote(note, true, 104);
        repaint();
    }
}

void Nl3Panel::mouseDrag(const juce::MouseEvent& e) {
    auto p = e.position;
    float dy = dragLastY_ - p.y;
    float dx = p.x - dragLastX_;
    dragLastX_ = p.x;
    dragLastY_ = p.y;
    bool fine = e.mods.isShiftDown();

    if (dragKind_ == DragKind::Encoder && dragIndex_ >= 0 && dragIndex_ < int(encoders_.size())) {
        float pxPerStep = fine ? 6.0f : 2.2f;
        dragAccum_ += dy;
        int steps = static_cast<int>(std::trunc(dragAccum_ / pxPerStep));
        if (steps != 0) {
            dragAccum_ -= float(steps) * pxPerStep;
            encoders_[size_t(dragIndex_)].visualAngle += float(steps) * 0.14f;
            processor_.turnEncoder(encoders_[size_t(dragIndex_)].hwEncId, steps * 2);
            repaint();
        }
    } else if (dragKind_ == DragKind::Dial) {
        float pxPerStep = fine ? 8.0f : 3.5f;
        dragAccum_ += (dy + dx * 0.5f);
        int steps = static_cast<int>(std::trunc(dragAccum_ / pxPerStep));
        if (steps != 0) {
            dragAccum_ -= float(steps) * pxPerStep;
            dialAngle_ += float(steps) * 0.22f;
            processor_.turnDial(steps * 2);
            repaint();
        }
    } else if (dragKind_ == DragKind::Pot && dragIndex_ >= 0 && dragIndex_ < int(pots_.size())) {
        float sens = fine ? 0.002f : 0.006f;
        setPotValue(pots_[size_t(dragIndex_)].potId, getPotValue(pots_[size_t(dragIndex_)].potId) + dy * sens);
        repaint();
    } else if (dragKind_ == DragKind::PitchStick) {
        float norm = std::clamp(((p.x - pitchStickRect_.getCentreX()) / (pitchStickRect_.getWidth() * 0.40f)), -1.0f, 1.0f);
        processor_.setPitchStick(norm);
        state_.pitchStick = norm;
        repaint();
    } else if (dragKind_ == DragKind::ModWheel) {
        float norm = 1.0f - std::clamp((p.y - modWheelRect_.getY() - 14.0f) / (modWheelRect_.getHeight() - 28.0f), 0.0f, 1.0f);
        processor_.setModWheel(norm);
        state_.modWheel = norm;
        repaint();
    } else if (dragKind_ == DragKind::Keybed) {
        int note = hitTestKeybed(p);
        if (note != activeNote_) {
            if (activeNote_ >= 0) processor_.sendVirtualNote(activeNote_, false, 0);
            activeNote_ = note;
            if (activeNote_ >= 0) processor_.sendVirtualNote(activeNote_, true, 104);
            repaint();
        }
    }
}

void Nl3Panel::mouseUp(const juce::MouseEvent&) {
    if (dragKind_ == DragKind::PitchStick) {
        processor_.setPitchStick(0.0f);
        state_.pitchStick = 0.0f;
    } else if (dragKind_ == DragKind::Button && dragIndex_ >= 0 && dragIndex_ < int(buttons_.size())) {
        processor_.setPanelButton(buttons_[size_t(dragIndex_)].hwBtnId, false);
    } else if (dragKind_ == DragKind::Keybed && activeNote_ >= 0) {
        processor_.sendVirtualNote(activeNote_, false, 0);
        activeNote_ = -1;
    }
    dragKind_ = DragKind::None;
    dragIndex_ = -1;
    repaint();
}

void Nl3Panel::mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) {
    auto p = e.position;
    int dir = (wheel.deltaY > 0.0f) ? 1 : ((wheel.deltaY < 0.0f) ? -1 : 0);
    if (dir == 0) return;

    for (size_t i = 0; i < encoders_.size(); ++i) {
        if (p.getDistanceFrom(encoders_[i].center) <= kEncRingR + 5.0f) {
            encoders_[i].visualAngle += float(dir) * 0.25f;
            processor_.turnEncoder(encoders_[i].hwEncId, dir * 4);
            repaint();
            return;
        }
    }
    if (p.getDistanceFrom(dialCenter_) <= kDialR + 6.0f) {
        dialAngle_ += float(dir) * 0.30f;
        processor_.turnDial(dir * 2);
        repaint();
        return;
    }
    for (size_t i = 0; i < pots_.size(); ++i) {
        if (p.getDistanceFrom(pots_[i].center) <= kPotR + 6.0f) {
            setPotValue(pots_[i].potId, getPotValue(pots_[i].potId) + float(dir) * 0.05f);
            repaint();
            return;
        }
    }
}

bool Nl3Panel::isInterestedInFileDrag(const juce::StringArray& files) {
    for (const auto& f : files) {
        auto lo = f.toLowerCase();
        if (lo.endsWith(".zip") || lo.endsWith(".exe") || lo.endsWith(".bin") || lo.endsWith(".syx"))
            return true;
    }
    return false;
}

void Nl3Panel::fileDragEnter(const juce::StringArray&, int, int) { dragHoverFile_ = true; repaint(); }
void Nl3Panel::fileDragExit(const juce::StringArray&) { dragHoverFile_ = false; repaint(); }
void Nl3Panel::filesDropped(const juce::StringArray& files, int, int) {
    dragHoverFile_ = false;
    for (const auto& path : files) {
        juce::File f(path);
        if (path.toLowerCase().endsWith(".syx")) processor_.importSysexFromFile(f);
        else                                     processor_.loadRomFromFile(f, true);
    }
    refreshState();
}

void Nl3Panel::paintTopBar(juce::Graphics& g) {
    juce::ColourGradient barGrad(juce::Colour(0xFF1A1B20u), 0.0f, 0.0f,
                                 juce::Colour(Palette::kTopBarBg), 0.0f, topBarRect_.getBottom(), false);
    g.setGradientFill(barGrad);
    g.fillRect(topBarRect_);
    g.setColour(juce::Colour(Palette::kTopBarBorder));
    g.drawHorizontalLine(int(topBarRect_.getBottom()) - 1, 0.0f, float(kLogicalW));

    // Monogram crimson pill + clean instrument title
    juce::Rectangle<float> badge(18.0f, 9.0f, 112.0f, 24.0f);
    juce::ColourGradient badgeGrad(juce::Colour(Palette::kNordRedTop), badge.getX(), badge.getY(),
                                   juce::Colour(Palette::kNordRedBot), badge.getX(), badge.getBottom(), false);
    g.setGradientFill(badgeGrad);
    g.fillRoundedRectangle(badge, 4.0f);
    g.setColour(juce::Colours::white.withAlpha(0.25f));
    g.drawRoundedRectangle(badge, 4.0f, 0.8f);
    g.setColour(juce::Colours::white);
    g.setFont(juce::FontOptions(12.0f, juce::Font::bold));
    g.drawFittedText("OpenAM-NL3-HW", badge.reduced(4.0f, 0.0f).toNearestInt(), juce::Justification::centred, 1);

    g.setColour(juce::Colour(0xFFE6E4E8u));
    g.setFont(juce::FontOptions(12.0f, juce::Font::bold));
    g.drawFittedText("CLAVIA NORD LEAD 3", 138, 0, 144, 42, juce::Justification::centredLeft, 1);

    // Recessed hardware telemetry status pill (zero collision with title or buttons!)
    juce::Rectangle<float> pill(288.0f, 8.0f, 476.0f, 26.0f);
    g.setColour(juce::Colour(0xFF0B0C0Fu));
    g.fillRoundedRectangle(pill, 13.0f);
    g.setColour(juce::Colour(0xFF282B34u));
    g.drawRoundedRectangle(pill, 13.0f, 1.0f);

    // Live hardware lock LED inside pill
    bool ready = state_.hw.romLoaded && state_.hw.allDspsRunning;
    juce::Colour dotCol = ready ? juce::Colour(0xFF4CF082u) : juce::Colour(0xFFFFA838u);
    g.setColour(dotCol.withAlpha(0.32f));
    g.fillEllipse(pill.getX() + 8.0f, pill.getCentreY() - 6.0f, 12.0f, 12.0f);
    g.setColour(dotCol);
    g.fillEllipse(pill.getX() + 11.0f, pill.getCentreY() - 3.0f, 6.0f, 6.0f);

    juce::String statusTxt = state_.statusToast.isNotEmpty()
        ? state_.statusToast
        : (state_.hw.romLoaded
               ? (juce::String("Nord Lead 3 ") + state_.hw.romVersion + "  |  MC68331 + 6x DSP56362  |  44.1 kHz / 2x OS")
               : juce::String("No ROM Loaded - Click Load ROM or drop Nord Lead 3 OS .zip"));
    g.setColour(ready ? juce::Colour(0xFFC8EBD2u) : juce::Colour(0xFFFFD59Cu));
    g.setFont(juce::FontOptions(11.0f));
    g.drawText(statusTxt, pill.reduced(26.0f, 0.0f).withTrimmedRight(8.0f), juce::Justification::centredLeft, true);

    // Sleek studio toolbar buttons
    for (size_t i = 0; i < utilBtns_.size(); ++i) {
        const auto& ub = utilBtns_[i];
        bool active = (ub.id == 4 && state_.auditionOn) || (ub.id == 6 && showInspector_);
        juce::Colour topC = active ? juce::Colour(Palette::kNordRedTop)
                          : (hoveredUtil_ == int(i) ? juce::Colour(0xFF343742u) : juce::Colour(0xFF252730u));
        juce::Colour botC = active ? juce::Colour(Palette::kNordRedBot)
                          : (hoveredUtil_ == int(i) ? juce::Colour(0xFF252730u) : juce::Colour(0xFF1A1C22u));
        juce::ColourGradient bg(topC, ub.bounds.getX(), ub.bounds.getY(), botC, ub.bounds.getX(), ub.bounds.getBottom(), false);
        g.setGradientFill(bg);
        g.fillRoundedRectangle(ub.bounds, 4.5f);
        g.setColour(active ? juce::Colour(0xFFFF7A6Cu).withAlpha(0.75f) : juce::Colour(0xFF424654u));
        g.drawRoundedRectangle(ub.bounds, 4.5f, 0.9f);
        g.setColour(juce::Colours::white);
        g.setFont(juce::FontOptions(10.8f, juce::Font::bold));
        g.drawText(ub.label, ub.bounds, juce::Justification::centred);
    }
}

void Nl3Panel::paintChassisAndSections(juce::Graphics& g) {
    // 1. Dark beveled aluminum end-cheeks (left & right)
    const float deckY = topBarRect_.getBottom();
    const float deckH = float(kLogicalHBase) - deckY;
    drawEndCheek(g, { 0.0f, deckY, 22.0f, deckH }, true);
    drawEndCheek(g, { float(kLogicalW) - 22.0f, deckY, 22.0f, deckH }, false);

    // 2. Anodized brushed Clavia Crimson faceplate
    drawBrushedChassis(g, { 22.0f, deckY, float(kLogicalW) - 44.0f, 530.0f });

    // 3. Clean silkscreened section frames with header pills
    drawSectionFrame(g, { 36.0f,  58.0f, 252.0f, 166.0f }, "MASTER & VOICE MODE");
    drawSectionFrame(g, { 36.0f, 236.0f, 252.0f, 108.0f }, "MORPH & OCTAVE SHIFT");
    drawSectionFrame(g, { 36.0f, 356.0f, 252.0f, 200.0f }, "PITCH STICK & MOD WHEEL");

    drawSectionFrame(g, { 300.0f,  58.0f, 424.0f, 186.0f }, "PROGRAM  /  SLOTS  /  DISPLAY");
    drawSectionFrame(g, { 300.0f, 256.0f, 424.0f, 300.0f }, "LFO 1  /  LFO 2  /  MOD ENVELOPE");

    drawSectionFrame(g, { 736.0f,  58.0f, 358.0f, 238.0f }, "OSCILLATOR 1 & 2");
    drawSectionFrame(g, { 736.0f, 308.0f, 358.0f, 248.0f }, "MULTI-FILTER & FILTER ENVELOPE");

    drawSectionFrame(g, { 1106.0f,  58.0f, 298.0f, 238.0f }, "AMPLIFIER ENVELOPE & GAIN");
    drawSectionFrame(g, { 1106.0f, 308.0f, 298.0f, 248.0f }, "OUTPUT & SILICON MONITOR");

    // Subtle internal silkscreen dividers inside LFO 1 | LFO 2 | MOD ENV
    g.setColour(juce::Colour(Palette::kSilkscreen).withAlpha(0.24f));
    g.drawVerticalLine(426, 274.0f, 542.0f);
    g.drawVerticalLine(558, 274.0f, 542.0f);

    // Subtle sub-titles for LFO 1 / LFO 2 / MOD ENV
    g.setColour(juce::Colour(Palette::kSilkMuted));
    g.setFont(juce::FontOptions(9.5f, juce::Font::bold));
    g.drawText("LFO 1",   308, 268, 110, 14, juce::Justification::centred);
    g.drawText("LFO 2",   434, 268, 116, 14, juce::Justification::centred);
    g.drawText("MOD ENV", 566, 268, 148, 14, juce::Justification::centred);

    // Subtle OSC 1 / OSC 2 silkscreen captions cleanly aligned above waveform LED rails
    g.drawText("OSC 1 WAVE", 756, 254, 130, 12, juce::Justification::centredLeft);
    g.drawText("OSC 2 WAVE", 916, 254, 160, 12, juce::Justification::centredLeft);

    // Octave scale decorative indicator dots beside OCT-/OCT+
    const char* octTxt[5] = { "-2", "-1", "0", "+1", "+2" };
    for (int i = 0; i < 5; ++i) {
        float lx = 214.0f + float(i) * 14.5f;
        drawLedDot(g, lx, 310.0f, 2.2f, i == 2, i == 2);
        g.setColour(juce::Colour(Palette::kSilkMuted).withAlpha(0.8f));
        g.setFont(juce::FontOptions(7.5f, juce::Font::bold));
        g.drawText(octTxt[i], int(lx - 8), 316, 16, 10, juce::Justification::centred);
    }

    // Subtle silkscreen signal-flow arrows (OSC -> FILTER -> AMP)
    g.setColour(juce::Colour(Palette::kSilkscreen).withAlpha(0.55f));
    auto drawArrowDown = [&](float cx, float y1, float y2) {
        g.drawLine(cx, y1, cx, y2, 1.4f);
        juce::Path tri;
        tri.addTriangle(cx - 3.5f, y2 - 4.0f, cx + 3.5f, y2 - 4.0f, cx, y2 + 1.0f);
        g.fillPath(tri);
    };
    auto drawArrowRight = [&](float x1, float x2, float cy) {
        g.drawLine(x1, cy, x2, cy, 1.4f);
        juce::Path tri;
        tri.addTriangle(x2 - 4.5f, cy - 3.5f, x2 - 4.5f, cy + 3.5f, x2 + 1.0f, cy);
        g.fillPath(tri);
    };
    drawArrowDown(1020.0f, 297.0f, 307.0f);
    drawArrowRight(1095.0f, 1105.0f, 176.0f);
}

void Nl3Panel::paintFaceplateBrandAndMonitor(juce::Graphics& g) {
    // 1. Authentic Clavia `nord lead 3` Brushed Emblem Plaque (y: 324..404)
    juce::Rectangle<float> plaque(1120.0f, 326.0f, 270.0f, 76.0f);
    g.setColour(juce::Colours::black.withAlpha(0.22f));
    g.fillRoundedRectangle(plaque, 6.0f);
    g.setColour(juce::Colour(Palette::kSilkscreen).withAlpha(0.22f));
    g.drawRoundedRectangle(plaque, 6.0f, 0.9f);

    // Bold authentic lowercase `nord lead 3` logotype
    g.setColour(juce::Colour(Palette::kSilkscreen));
    g.setFont(juce::FontOptions(29.0f, juce::Font::bold));
    g.drawText("nord lead 3", plaque.withY(plaque.getY() + 6.0f).withHeight(34.0f), juce::Justification::centred);

    // Signature crisp metallic divider line
    juce::ColourGradient stripe(juce::Colours::transparentWhite, plaque.getX() + 18.0f, plaque.getY() + 45.0f,
                                juce::Colours::transparentWhite, plaque.getRight() - 18.0f, plaque.getY() + 45.0f, false);
    stripe.addColour(0.5, juce::Colour(Palette::kSilkscreen).withAlpha(0.75f));
    g.setGradientFill(stripe);
    g.fillRect(plaque.getX() + 18.0f, plaque.getY() + 44.5f, plaque.getWidth() - 36.0f, 1.2f);

    g.setColour(juce::Colour(Palette::kSilkMuted));
    g.setFont(juce::FontOptions(9.5f, juce::Font::bold));
    g.drawText("PERFORMANCE SYNTHESIZER  |  24 VOICES",
               plaque.withY(plaque.getY() + 50.0f).withHeight(18.0f), juce::Justification::centred);

    // 2. Integrated Studio Output & 6-DSP Silicon Monitor Window (y: 412..544)
    g.setColour(juce::Colour(0xFF0E1014u));
    g.fillRoundedRectangle(faceMonitorRect_, 6.0f);
    g.setColour(juce::Colours::white.withAlpha(0.16f));
    g.drawRoundedRectangle(faceMonitorRect_, 6.0f, 0.9f);

    // Mini real-time stereo oscilloscope
    juce::Rectangle<float> miniScope(faceMonitorRect_.getX() + 8.0f, faceMonitorRect_.getY() + 8.0f,
                                     faceMonitorRect_.getWidth() - 16.0f, 64.0f);
    drawOscilloscope(g, miniScope, state_.hw.scopeL, state_.hw.scopeR, 3.6f);

    // Segmented stereo peak LED ladders (L / R)
    const float mX = faceMonitorRect_.getX() + 24.0f;
    const float mW = faceMonitorRect_.getWidth() - 32.0f;
    g.setColour(juce::Colour(0xFF9EA6B4u));
    g.setFont(juce::FontOptions(8.5f, juce::Font::bold));
    g.drawText("L", int(faceMonitorRect_.getX() + 8), int(faceMonitorRect_.getY() + 77), 14, 11, juce::Justification::centredLeft);
    g.drawText("R", int(faceMonitorRect_.getX() + 8), int(faceMonitorRect_.getY() + 91), 14, 11, juce::Justification::centredLeft);
    drawSegmentedMeter(g, { mX, faceMonitorRect_.getY() + 79.0f, mW, 8.0f }, state_.hw.outputPeakL * 3.8f, 18);
    drawSegmentedMeter(g, { mX, faceMonitorRect_.getY() + 93.0f, mW, 8.0f }, state_.hw.outputPeakR * 3.8f, 18);

    // 6 Micro DSP56362 Live Silicon Activity Indicators (D0..D5) + 44.1kHz badge
    const float dspY = faceMonitorRect_.getBottom() - 18.0f;
    for (int i = 0; i < 6; ++i) {
        float dx = faceMonitorRect_.getX() + 14.0f + float(i) * 34.0f;
        bool active = state_.hw.dspActivity[size_t(i)] > 0.002f;
        drawLedDot(g, dx, dspY + 4.5f, 2.6f, active, i > 0);
        g.setColour(active ? juce::Colours::white : juce::Colour(0xFF7B8290u));
        g.setFont(juce::FontOptions(8.2f, juce::Font::bold));
        g.drawText("D" + juce::String(i), int(dx + 5), int(dspY - 1), 20, 12, juce::Justification::centredLeft);
    }
    g.setColour(juce::Colour(0xFF6AE092u).withAlpha(0.88f));
    g.setFont(juce::FontOptions(8.2f, juce::Font::bold));
    g.drawText("6x DSP", int(faceMonitorRect_.getRight() - 48), int(dspY - 1), 40, 12, juce::Justification::centredRight);
}

void Nl3Panel::paintPitchAndMod(juce::Graphics& g) {
    drawWoodenPitchStick(g, pitchStickRect_, state_.pitchStick, dragKind_ == DragKind::PitchStick);
    drawStoneModWheel(g, modWheelRect_, state_.modWheel, dragKind_ == DragKind::ModWheel);

    g.setColour(juce::Colour(Palette::kSilkscreen));
    g.setFont(juce::FontOptions(9.5f, juce::Font::bold));
    g.drawText("PITCH STICK", pitchStickRect_.withY(pitchStickRect_.getBottom() + 4.0f).withHeight(14.0f), juce::Justification::centred);
    g.drawText("MOD WHEEL",   modWheelRect_.withY(modWheelRect_.getBottom() + 4.0f).withHeight(14.0f), juce::Justification::centred);
}

void Nl3Panel::paintKeybed(juce::Graphics& g) {
    // Deep recessed obsidian keybed tray + clean bottom chassis rail (y: 572..780)
    juce::Rectangle<float> tray(22.0f, 572.0f, float(kLogicalW) - 44.0f, float(kLogicalHBase) - 572.0f);
    g.setColour(juce::Colour(0xFF0E0E12u));
    g.fillRect(tray);

    // Rich crimson velvet keybed felt strip beneath faceplate overhang
    juce::ColourGradient felt(juce::Colour(0xFF54070Bu), 0.0f, keybedRect_.getY() - 6.0f,
                              juce::Colour(0xFF9E141Bu), 0.0f, keybedRect_.getY(), false);
    g.setGradientFill(felt);
    g.fillRect(keybedRect_.getX(), keybedRect_.getY() - 6.0f, keybedRect_.getWidth(), 6.0f);

    constexpr int kNumWhite = 29;
    const float wkW = keybedRect_.getWidth() / float(kNumWhite);
    const float bkW = wkW * 0.62f;
    const float bkH = keybedRect_.getHeight() * 0.62f;

    // 1. Ivory semi-weighted white keys with 3D vertical lighting & pressed-key depth
    int whiteIdx = 0;
    for (int i = 0; i < kNumKeys; ++i) {
        int note = kFirstMidiNote + i;
        if (!isBlackKey(note)) {
            bool held = state_.heldNotes[size_t(note)];
            juce::Rectangle<float> r(keybedRect_.getX() + float(whiteIdx) * wkW + 0.5f,
                                     keybedRect_.getY(), wkW - 1.2f, keybedRect_.getHeight());
            juce::Colour topC = held ? juce::Colour(0xFFE7C8C4u) : juce::Colour(0xFFFDFBF6u);
            juce::Colour midC = held ? juce::Colour(0xFFDFB0AAu) : juce::Colour(0xFFF3EFE5u);
            juce::Colour botC = held ? juce::Colour(0xFFC8867Eu) : juce::Colour(0xFFDCD6C8u);

            juce::ColourGradient kg(topC, r.getX(), r.getY(), botC, r.getX(), r.getBottom(), false);
            kg.addColour(0.86, midC);
            g.setGradientFill(kg);
            g.fillRoundedRectangle(r, 3.0f);

            // Subtle front-edge key bevel lip
            g.setColour(held ? juce::Colour(0xFFA8423Au) : juce::Colour(0xFFBDB6A6u));
            g.fillRect(r.getX() + 1.0f, r.getBottom() - (held ? 3.0f : 6.0f), r.getWidth() - 2.0f, held ? 2.5f : 5.0f);

            // Warm crimson under-key glow strip when pressed
            if (held) {
                g.setColour(juce::Colour(Palette::kLedCore).withAlpha(0.75f));
                g.fillRect(r.getX() + 2.0f, r.getY() + 1.0f, r.getWidth() - 4.0f, 3.0f);
            }

            // Crisp octave marker on C keys
            if (note % 12 == 0) {
                int oct = (note / 12) - 1;
                g.setColour(juce::Colour(held ? 0xFF6B1814u : 0xFF8C877Bu));
                g.setFont(juce::FontOptions(9.0f, juce::Font::bold));
                g.drawText("C" + juce::String(oct), int(r.getX()), int(r.getBottom() - 22), int(r.getWidth()), 12, juce::Justification::centred);
            }

            g.setColour(juce::Colour(0xFF28282Eu));
            g.drawRoundedRectangle(r, 3.0f, 0.7f);
            ++whiteIdx;
        }
    }

    // Soft cast shadow from crimson faceplate lip across tops of all white keys
    juce::ColourGradient topShadow(juce::Colours::black.withAlpha(0.45f), 0.0f, keybedRect_.getY(),
                                   juce::Colours::transparentBlack, 0.0f, keybedRect_.getY() + 14.0f, false);
    g.setGradientFill(topShadow);
    g.fillRect(keybedRect_.getX(), keybedRect_.getY(), keybedRect_.getWidth(), 14.0f);

    // 2. Sculpted 3D ebony black keys with angled front face & drop shadows
    whiteIdx = 0;
    for (int i = 0; i < kNumKeys; ++i) {
        int note = kFirstMidiNote + i;
        if (!isBlackKey(note)) {
            ++whiteIdx;
        } else {
            bool held = state_.heldNotes[size_t(note)];
            float bx = keybedRect_.getX() + float(whiteIdx) * wkW - bkW * 0.5f;
            juce::Rectangle<float> r(bx, keybedRect_.getY(), bkW, bkH);

            // Cast shadow onto adjacent white keys
            g.setColour(juce::Colours::black.withAlpha(held ? 0.25f : 0.42f));
            g.fillRoundedRectangle(r.translated(2.5f, 3.5f), 2.5f);

            // Main ebony key body
            juce::ColourGradient bg(juce::Colour(held ? 0xFF3E181Cu : 0xFF282930u), r.getX(), r.getY(),
                                    juce::Colour(held ? 0xFF1F090Cu : 0xFF101115u), r.getX(), r.getBottom(), false);
            g.setGradientFill(bg);
            g.fillRoundedRectangle(r, 2.5f);

            // Sculpted glossy top ridge + angled front face bevel
            auto topFace = r.reduced(3.0f, 2.0f).withTrimmedBottom(held ? 8.0f : 14.0f);
            juce::ColourGradient ridge(juce::Colour(held ? 0xFF6B2226u : 0xFF3C3E48u), topFace.getX(), topFace.getY(),
                                       juce::Colour(held ? 0xFF3B1216u : 0xFF1D1E24u), topFace.getX(), topFace.getBottom(), false);
            g.setGradientFill(ridge);
            g.fillRoundedRectangle(topFace, 1.5f);

            // Subtle specular highlight along front slope
            g.setColour(held ? juce::Colour(Palette::kLedCore).withAlpha(0.85f)
                             : juce::Colours::white.withAlpha(0.18f));
            g.fillRect(topFace.getX() + 1.0f, topFace.getBottom() - 1.5f, topFace.getWidth() - 2.0f, 1.8f);

            g.setColour(juce::Colours::black.withAlpha(0.8f));
            g.drawRoundedRectangle(r, 2.5f, 0.8f);
        }
    }

    // Bottom satin aluminum trim lip below keybed (clean visual closure + keeps resize corner clear)
    juce::Rectangle<float> botRail(0.0f, float(kLogicalHBase) - 10.0f, float(kLogicalW), 10.0f);
    juce::ColourGradient railGrad(juce::Colour(0xFF22232Au), 0.0f, botRail.getY(),
                                  juce::Colour(0xFF101115u), 0.0f, botRail.getBottom(), false);
    g.setGradientFill(railGrad);
    g.fillRect(botRail);
}

void Nl3Panel::paintInspector(juce::Graphics& g) {
    if (!showInspector_) return;

    g.setColour(juce::Colour(0xFF0C0D11u));
    g.fillRect(0.0f, float(kLogicalHBase), float(kLogicalW), float(kLogicalHInsp - kLogicalHBase));

    g.setColour(juce::Colour(0xFF16181Fu));
    g.fillRoundedRectangle(inspectorRect_, 7.0f);
    g.setColour(juce::Colour(0xFF2E323Eu));
    g.drawRoundedRectangle(inspectorRect_, 7.0f, 1.0f);

    // 1. 6x Motorola DSP56362 Silicon Die Cards + TDM Chain Chevrons
    const float dspX0 = inspectorRect_.getX() + 14.0f;
    g.setColour(juce::Colour(0xFFE6E8F0u));
    g.setFont(juce::FontOptions(10.2f, juce::Font::bold));
    g.drawText("6x MOTOROLA DSP56362 ESAI/DMA TDM CHAIN  (D5 -> D0)",
               int(dspX0), int(inspectorRect_.getY() + 6), 430, 14, juce::Justification::centredLeft);

    for (int i = 0; i < 6; ++i) {
        float x = dspX0 + float(i) * 72.0f;
        float y = inspectorRect_.getY() + 26.0f;
        juce::Rectangle<float> card(x, y, 60.0f, 74.0f);
        bool active = state_.hw.dspActivity[size_t(i)] > 0.002f;

        g.setColour(juce::Colour(0xFF0D0E13u));
        g.fillRoundedRectangle(card, 4.5f);
        g.setColour(active ? juce::Colour(Palette::kLedCore).withAlpha(0.70f) : juce::Colour(0xFF282B36u));
        g.drawRoundedRectangle(card, 4.5f, 1.0f);

        // Vertical segmented bar inside each DSP die card
        float lvl = std::clamp(state_.hw.dspActivity[size_t(i)] * 12.0f, 0.0f, 1.0f);
        int segs = 8;
        int litSegs = static_cast<int>(std::lround(lvl * float(segs)));
        for (int s = 0; s < segs; ++s) {
            float sy = card.getBottom() - 22.0f - float(s) * 5.6f;
            bool on = s < litSegs;
            juce::Colour sc = (s >= 6) ? juce::Colour(0xFFFF3A28u) : juce::Colour(0xFFFF7A34u);
            g.setColour(on ? sc : juce::Colour(0xFF20222Bu));
            g.fillRoundedRectangle(x + 10.0f, sy, card.getWidth() - 20.0f, 4.0f, 1.0f);
        }

        g.setColour(active ? juce::Colours::white : juce::Colour(0xFF8A90A0u));
        g.setFont(juce::FontOptions(9.5f, juce::Font::bold));
        g.drawText("DSP " + juce::String(i), int(x), int(card.getBottom() - 16), 60, 14, juce::Justification::centred);

        // Crisp vector left-pointing TDM chevron between DSP cards (D5 -> D4 -> ... -> D0)
        if (i < 5) {
            float cx = x + 66.0f;
            float cy = card.getCentreY();
            juce::Path chev;
            chev.startNewSubPath(cx + 2.5f, cy - 4.0f);
            chev.lineTo(cx - 2.0f, cy);
            chev.lineTo(cx + 2.5f, cy + 4.0f);
            g.setColour(juce::Colour(0xFF666D82u));
            g.strokePath(chev, juce::PathStrokeType(1.4f));
        }
    }

    // 2. 4-Channel ESAI 18-bit DAC Segmented Meters
    const float dacX = inspectorRect_.getX() + 462.0f;
    g.setColour(juce::Colour(0xFFE6E8F0u));
    g.setFont(juce::FontOptions(10.2f, juce::Font::bold));
    g.drawText("4x ESAI 18-BIT DAC OUTPUTS", int(dacX), int(inspectorRect_.getY() + 6), 220, 14, juce::Justification::centredLeft);
    const char* dacNames[4] = { "OUT A", "OUT B", "OUT C", "OUT D" };
    for (int ch = 0; ch < 4; ++ch) {
        float y = inspectorRect_.getY() + 28.0f + float(ch) * 18.0f;
        g.setColour(juce::Colour(0xFF9EA4B4u));
        g.setFont(juce::FontOptions(9.5f, juce::Font::bold));
        g.drawText(dacNames[ch], int(dacX), int(y), 44, 14, juce::Justification::centredLeft);
        drawSegmentedMeter(g, { dacX + 48.0f, y + 2.0f, 174.0f, 10.0f }, state_.hw.dacMeters[size_t(ch)] * 4.2f, 20);
    }

    // 3. Precision Stereo Oscilloscope
    juce::Rectangle<float> scopeRect(inspectorRect_.getX() + 706.0f, inspectorRect_.getY() + 24.0f, 366.0f, 76.0f);
    g.setColour(juce::Colour(0xFFE6E8F0u));
    g.setFont(juce::FontOptions(10.2f, juce::Font::bold));
    g.drawText("PRECISION STEREO OSCILLOSCOPE  (L = GREEN, R = CORAL)", int(scopeRect.getX()), int(inspectorRect_.getY() + 6), 366, 14, juce::Justification::centredLeft);
    drawOscilloscope(g, scopeRect, state_.hw.scopeL, state_.hw.scopeR, 3.8f);

    // 4. MC68331 CPU32 Bus & MIDI UART Telemetry Card
    juce::Rectangle<float> telRect(inspectorRect_.getX() + 1090.0f, inspectorRect_.getY() + 24.0f,
                                   inspectorRect_.getRight() - (inspectorRect_.getX() + 1104.0f), 76.0f);
    g.setColour(juce::Colour(0xFFE6E8F0u));
    g.setFont(juce::FontOptions(10.2f, juce::Font::bold));
    g.drawText("MC68331 CPU32 & MIDI UART", int(telRect.getX()), int(inspectorRect_.getY() + 6), 280, 14, juce::Justification::centredLeft);
    g.setColour(juce::Colour(0xFF0D0E13u));
    g.fillRoundedRectangle(telRect, 4.5f);
    g.setColour(juce::Colour(0xFF282B36u));
    g.drawRoundedRectangle(telRect, 4.5f, 1.0f);

    g.setColour(juce::Colour(0xFFBCC2D0u));
    g.setFont(juce::FontOptions(10.5f));
    g.drawText("PC: 0x" + juce::String::toHexString(int(state_.hw.cpuPc)).paddedLeft('0', 6).toUpperCase()
               + "   Illegal Ops: " + juce::String(state_.hw.cpuIllegal),
               int(telRect.getX() + 10), int(telRect.getY() + 8), int(telRect.getWidth() - 20), 16, juce::Justification::centredLeft);
    g.drawText("DSP Unknown: " + juce::String(state_.hw.dspUnknown)
               + "   6-DSP Sync: " + (state_.hw.allDspsRunning ? "LOCKED" : "BOOT"),
               int(telRect.getX() + 10), int(telRect.getY() + 29), int(telRect.getWidth() - 20), 16, juce::Justification::centredLeft);
    g.drawText("MIDI RX: " + juce::String(state_.hw.midiRxCount)
               + "   TX: " + juce::String(state_.hw.midiTxCount)
               + "   FS: 44.1 kHz",
               int(telRect.getX() + 10), int(telRect.getY() + 50), int(telRect.getWidth() - 20), 16, juce::Justification::centredLeft);
}

void Nl3Panel::paint(juce::Graphics& g) {
    paintTopBar(g);
    paintChassisAndSections(g);

    // 1. Unified Recessed Display Window (2x16 HD44780 LCD + 3-Digit 7-Seg) + Master Dial
    g.setColour(juce::Colour(0xFF0C0D10u));
    g.fillRoundedRectangle(displayWindowRect_, 6.0f);
    g.setColour(juce::Colours::white.withAlpha(0.18f));
    g.drawRoundedRectangle(displayWindowRect_, 6.0f, 1.0f);

    drawHd44780Lcd(g, lcdRect_, state_.hw.lcdRaw0, state_.hw.lcdRaw1, state_.hw.lcdCgram, state_.hw.romLoaded);

    g.setColour(juce::Colour(0xFF090405u));
    g.fillRoundedRectangle(sevenSegRect_, 4.0f);
    g.setColour(juce::Colours::white.withAlpha(0.09f));
    g.drawRoundedRectangle(sevenSegRect_, 4.0f, 0.8f);
    for (int d = 0; d < 3; ++d) {
        juce::Rectangle<float> dr(sevenSegRect_.getX() + 7.0f + float(d) * 22.0f,
                                  sevenSegRect_.getY() + 8.0f, 16.0f, 34.0f);
        drawSevenSegDigit(g, dr, state_.hw.sevenSegRaw[size_t(d)]);
    }

    drawMasterDial(g, dialCenter_.x, dialCenter_.y, kDialR, dialAngle_, hoveredDial_, dragKind_ == DragKind::Dial);
    g.setColour(juce::Colour(Palette::kSilkscreen));
    g.setFont(juce::FontOptions(9.0f, juce::Font::bold));
    g.drawText("PROGRAM", int(dialCenter_.x - 32), int(dialCenter_.y + kDialR + 7), 64, 12, juce::Justification::centred);

    // 2. All 26 Infinite Rotary Encoders + Signature Black Collars + Live 15-LED Rings ($13B840)
    for (size_t i = 0; i < encoders_.size(); ++i) {
        const auto& enc = encoders_[i];
        uint16_t mask = state_.hw.ringMask(enc.ringBase);
        drawEncoderWithLedRing(g, enc.center.x, enc.center.y, kEncCapR, kEncRingR, mask, enc.visualAngle,
                               hoveredEnc_ == int(i), dragKind_ == DragKind::Encoder && dragIndex_ == int(i));
        g.setColour(juce::Colour(Palette::kSilkscreen));
        g.setFont(juce::FontOptions(9.0f, juce::Font::bold));
        g.drawText(enc.label, int(enc.center.x - 36), int(enc.center.y + kEncRingR + 6.5f), 72, 12, juce::Justification::centred);
    }

    // 3. 4 Continuous Analog Pots
    for (size_t i = 0; i < pots_.size(); ++i) {
        const auto& pot = pots_[i];
        drawAnalogPot(g, pot.center.x, pot.center.y, kPotR, getPotValue(pot.potId),
                      hoveredPot_ == int(i), dragKind_ == DragKind::Pot && dragIndex_ == int(i));
        g.setColour(juce::Colour(Palette::kSilkscreen));
        g.setFont(juce::FontOptions(8.8f, juce::Font::bold));
        g.drawText(pot.label, int(pot.center.x - 28), int(pot.center.y + kPotR + 6.0f), 56, 12, juce::Justification::centred);
    }

    // 4. Hardware LED Selector Groups (LFO 1/2 vertical, OSC 1/2 horizontal)
    for (const auto& grp : ledGroups_) {
        int activeIdx = state_.hw.ledGroup6Index(grp.groupBase);
        for (int k = 0; k < grp.count; ++k) {
            float lx = grp.horizontal ? (grp.origin.x + float(k) * grp.step) : grp.origin.x;
            float ly = grp.horizontal ? grp.origin.y : (grp.origin.y + float(k) * grp.step);
            drawLedDot(g, lx, ly, 2.45f, k == activeIdx, false);
            g.setColour(k == activeIdx ? juce::Colour(Palette::kSilkscreen) : juce::Colour(Palette::kSilkMuted));
            g.setFont(juce::FontOptions(8.2f, juce::Font::bold));
            if (grp.horizontal) {
                g.drawText(grp.labels[size_t(k)], int(lx + 5), int(ly - 6), 34, 12, juce::Justification::centredLeft);
            } else {
                g.drawText(grp.labels[size_t(k)], int(lx + 6), int(ly - 6), 34, 12, juce::Justification::centredLeft);
            }
        }
    }

    // 5. All Tactile Hardware Buttons + Integrated Status LEDs + Shift Sub-Legends
    for (size_t i = 0; i < buttons_.size(); ++i) {
        const auto& b = buttons_[i];
        bool pressed = (dragKind_ == DragKind::Button && dragIndex_ == int(i));
        bool hasLed  = (b.ledId != 0xFFFFu);
        bool lit     = hasLed && state_.hw.isLedOn(b.ledId);
        drawTactButton(g, b.bounds, b.label, b.shiftSub, pressed, hoveredBtn_ == int(i),
                       hasLed, lit, b.isSlot, b.isShift);
    }

    paintFaceplateBrandAndMonitor(g);
    paintPitchAndMod(g);
    paintKeybed(g);
    paintInspector(g);

    if (dragHoverFile_) {
        g.setColour(juce::Colours::black.withAlpha(0.72f));
        g.fillAll();
        g.setColour(juce::Colour(Palette::kNordRedTop));
        g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(20.0f), 10.0f, 3.0f);
        g.setColour(juce::Colours::white);
        g.setFont(juce::FontOptions(24.0f, juce::Font::bold));
        g.drawText("Drop Clavia Nord Lead 3 OS ROM (.zip / .exe) or SysEx (.syx)", getLocalBounds(), juce::Justification::centred);
    }
}

} // namespace nl3ui
