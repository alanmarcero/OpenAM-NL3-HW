#include <algorithm>
#include <juce_core/juce_core.h>
#include "Nl3Presets.h"
#include "PluginEditor.h"
#include "PluginProcessor.h"

#include <cmath>
#include <future>
#include <iostream>
#include <memory>
#include <thread>
#include <vector>

namespace {

int gFailures = 0;

void check(bool cond, const char* msg, int line) {
    if (!cond) {
        std::cerr << "[FAIL] " << msg << " (nl3_ui_tests.cpp:" << line << ")\n";
        ++gFailures;
        return;
    }
    std::cout << "[PASS] " << msg << "\n";
}

#define CHECK(cond, msg) check((cond), (msg), __LINE__)

class SpyPeer : public juce::ComponentPeer {
public:
    SpyPeer(juce::Component& comp, int styleFlags, int& repaintCounter)
        : ComponentPeer(comp, styleFlags), repaintCounter_(repaintCounter) {}

    void* getNativeHandle() const override { return nullptr; }
    void setVisible(bool) override {}
    void setTitle(const juce::String&) override {}
    void setBounds(const juce::Rectangle<int>& b, bool) override { bounds_ = b; }
    juce::Rectangle<int> getBounds() const override { return bounds_; }
    juce::Point<float> localToGlobal(juce::Point<float> p) override { return p; }
    juce::Point<float> globalToLocal(juce::Point<float> p) override { return p; }
    void setMinimised(bool) override {}
    bool isMinimised() const override { return false; }
    bool isShowing() const override { return true; }
    void setFullScreen(bool) override {}
    bool isFullScreen() const override { return false; }
    void setIcon(const juce::Image&) override {}
    bool contains(juce::Point<int> p, bool) const override { return bounds_.withZeroOrigin().contains(p); }
    OptionalBorderSize getFrameSizeIfPresent() const override {
        return OptionalBorderSize{ juce::BorderSize<int>{} };
    }
    juce::BorderSize<int> getFrameSize() const override { return {}; }
    bool setAlwaysOnTop(bool) override { return false; }
    void toFront(bool) override {}
    void toBehind(ComponentPeer*) override {}
    bool isFocused() const override { return true; }
    void grabFocus() override {}
    void repaint(const juce::Rectangle<int>&) override { ++repaintCounter_; }
    void performAnyPendingRepaintsNow() override {}
    void setAlpha(float) override {}
    juce::StringArray getAvailableRenderingEngines() override { return { "Spy" }; }
    void textInputRequired(juce::Point<int>, juce::TextInputTarget&) override {}

private:
    juce::Rectangle<int> bounds_{ 0, 0, 1600, 960 };
    int& repaintCounter_;
};

class SpyHost : public juce::Component {
public:
    explicit SpyHost(int& repaintCounter) : repaintCounter_(repaintCounter) {
        setVisible(true);
        setBounds(0, 0, nl3ui::Nl3Panel::kLogicalW, nl3ui::Nl3Panel::kLogicalHBase);
    }

protected:
    juce::ComponentPeer* createNewPeer(int styleFlags, void*) override {
        return new SpyPeer(*this, styleFlags, repaintCounter_);
    }

private:
    int& repaintCounter_;
};

juce::MouseEvent makeMouseEvent(juce::Component& comp,
                                juce::Point<float> pos,
                                juce::ModifierKeys mods = juce::ModifierKeys()) {
    const auto src = juce::Desktop::getInstance().getMainMouseSource();
    return juce::MouseEvent(src, pos, mods, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                            &comp, &comp, juce::Time::getCurrentTime(),
                            pos, juce::Time::getCurrentTime(), 1, false);
}

void pumpAudio(OpenNl3Processor& proc, int numBlocks) {
    juce::AudioBuffer<float> buf(2, 512);
    for (int i = 0; i < numBlocks; ++i) {
        buf.clear();
        juce::MidiBuffer midi;
        proc.processBlock(buf, midi);
    }
}

void testHoverRepaintGating() {
    std::cout << "\n=== Nl3Panel Hover Repaint Gating ===\n";
    OpenNl3Processor proc;
    proc.prepareToPlay(48000.0, 512);

    int repaints = 0;
    SpyHost host(repaints);
    host.addToDesktop(0);
    nl3ui::Nl3Panel panel(proc);
    panel.setBounds(0, 0, nl3ui::Nl3Panel::kLogicalW, nl3ui::Nl3Panel::kLogicalHBase);
    host.addAndMakeVisible(panel);
    repaints = 0;

    panel.mouseMove(makeMouseEvent(panel, { 1420.0f, 150.0f }));
    panel.mouseMove(makeMouseEvent(panel, { 1425.0f, 152.0f }));
    CHECK(repaints == 0, "Empty panel mouseMove triggers 0 repaints");

    panel.mouseExit(makeMouseEvent(panel, { -10.0f, -10.0f }));
    CHECK(repaints == 0, "mouseExit without active hover triggers 0 repaints");

    panel.mouseMove(makeMouseEvent(panel, { 1550.0f, 20.0f }));
    CHECK(repaints == 1, "Entering Silicon util button triggers 1 repaint");
    panel.mouseMove(makeMouseEvent(panel, { 1555.0f, 22.0f }));
    CHECK(repaints == 1, "Jitter inside Silicon util button triggers 0 extra repaints");

    panel.mouseMove(makeMouseEvent(panel, { 1142.0f, 215.0f }));
    CHECK(repaints == 2, "Transitioning to Master Dial triggers 1 repaint");
    panel.mouseMove(makeMouseEvent(panel, { 1145.0f, 218.0f }));
    CHECK(repaints == 2, "Jitter inside Master Dial triggers 0 extra repaints");

    panel.mouseMove(makeMouseEvent(panel, { 234.0f, 354.0f }));
    CHECK(repaints == 3, "Transitioning to LFO1 Rate encoder triggers 1 repaint");
    panel.mouseMove(makeMouseEvent(panel, { 236.0f, 356.0f }));
    CHECK(repaints == 3, "Jitter inside LFO1 Rate encoder triggers 0 extra repaints");
    panel.mouseMove(makeMouseEvent(panel, { 560.0f, 354.0f }));
    CHECK(repaints == 4, "Transitioning to LFO1 Amount encoder triggers 1 repaint");

    panel.mouseMove(makeMouseEvent(panel, { 106.0f, 126.0f }));
    CHECK(repaints == 5, "Transitioning to Master Level pot triggers 1 repaint");
    panel.mouseMove(makeMouseEvent(panel, { 108.0f, 128.0f }));
    CHECK(repaints == 5, "Jitter inside Master Level pot triggers 0 extra repaints");

    panel.mouseMove(makeMouseEvent(panel, { 695.0f, 228.0f }));
    CHECK(repaints == 6, "Transitioning to Unison button triggers 1 repaint");
    panel.mouseMove(makeMouseEvent(panel, { 700.0f, 230.0f }));
    CHECK(repaints == 6, "Jitter inside Unison button triggers 0 extra repaints");

    panel.mouseExit(makeMouseEvent(panel, { -10.0f, -10.0f }));
    CHECK(repaints == 7, "mouseExit from hovered button triggers 1 repaint");
    panel.mouseExit(makeMouseEvent(panel, { -10.0f, -10.0f }));
    CHECK(repaints == 7, "Second mouseExit triggers 0 extra repaints");

    host.removeChildComponent(&panel);
    host.removeFromDesktop();
}

void testMidDragDestructorAndSecondaryClickSafety() {
    std::cout << "\n=== Nl3Panel Mid-Drag Destructor & Secondary-Click Safety ===\n";
    OpenNl3Processor proc;
    proc.prepareToPlay(48000.0, 512);

    const auto leftMods  = juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier);
    const auto rightMods = juce::ModifierKeys(juce::ModifierKeys::rightButtonModifier);
    const auto bothMods  = juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier |
                                              juce::ModifierKeys::rightButtonModifier);

    const juce::Point<float> keyC2Pos{ 270.0f, 900.0f };
    const juce::Point<float> keyD2Pos{ 316.0f, 900.0f };
    const juce::Point<float> stickRightPos{ 138.0f, 792.0f };
    const juce::Point<float> modTopPos{ 202.0f, 811.0f };
    const juce::Point<float> modCenterPos{ 202.0f, 858.0f };
    const juce::Point<float> unisonBtnPos{ 695.0f, 228.0f };
    const juce::Point<float> shiftBtnPos{ 104.0f, 660.0f };
    const juce::Point<float> morphVelPos{ 110.0f, 334.0f };
    const juce::Point<float> emptyPos{ 1420.0f, 150.0f };

    // 1. Editor close mid-keybed-drag + slide releases activeNote_
    {
        nl3ui::Nl3Panel panel(proc);
        panel.mouseDown(makeMouseEvent(panel, keyC2Pos, leftMods));
        pumpAudio(proc, 2);
        CHECK(proc.getUiState().heldNotes[36], "Keybed press activates C2 (MIDI 36)");

        panel.mouseDrag(makeMouseEvent(panel, keyD2Pos, leftMods));
        pumpAudio(proc, 2);
        CHECK(!proc.getUiState().heldNotes[36] && proc.getUiState().heldNotes[38],
              "Keybed slide transitions C2 -> D2 (MIDI 38)");
    }
    pumpAudio(proc, 2);
    CHECK(!proc.getUiState().heldNotes[36] && !proc.getUiState().heldNotes[38],
          "~Nl3Panel releases active slid virtual keybed note");

    // 2. Editor close mid-PitchStick-drag recenters PitchStick to 0.0
    {
        nl3ui::Nl3Panel panel(proc);
        panel.mouseDown(makeMouseEvent(panel, stickRightPos, leftMods));
        pumpAudio(proc, 2);
        CHECK(proc.getUiState().pitchStick > 0.5f, "PitchStick press deflects right");
    }
    pumpAudio(proc, 2);
    CHECK(std::fabs(proc.getUiState().pitchStick) < 0.001f,
          "~Nl3Panel recenters PitchStick to 0.0");

    // 3. Editor close releases momentary hardware button, latched SHIFT, and latched MORPH
    {
        nl3ui::Nl3Panel panel(proc);
        panel.mouseDown(makeMouseEvent(panel, morphVelPos, leftMods));
        panel.mouseUp(makeMouseEvent(panel, morphVelPos, leftMods));
        panel.mouseDown(makeMouseEvent(panel, shiftBtnPos, leftMods));
        panel.mouseUp(makeMouseEvent(panel, shiftBtnPos, leftMods));
        panel.mouseDown(makeMouseEvent(panel, unisonBtnPos, leftMods));
        pumpAudio(proc, 2);
        CHECK(proc.isPanelButtonDown(nl3::hw::BTN_MORPH_VEL), "Latched MORPH_VEL pressed");
        CHECK(proc.isPanelButtonDown(nl3::hw::BTN_SHIFT), "Latched SHIFT pressed");
        CHECK(proc.isPanelButtonDown(nl3::hw::BTN_UNISON), "Momentary UNISON pressed");
    }
    pumpAudio(proc, 8);
    CHECK(!proc.isPanelButtonDown(nl3::hw::BTN_UNISON), "~Nl3Panel releases momentary UNISON");
    CHECK(!proc.isPanelButtonDown(nl3::hw::BTN_SHIFT), "~Nl3Panel releases latched SHIFT");
    CHECK(!proc.isPanelButtonDown(nl3::hw::BTN_MORPH_VEL), "~Nl3Panel releases latched MORPH_VEL");

    // 4. Normal left-button mouseUp (with leftButtonModifier in oldMods, matching JUCE) releases note & stick
    {
        nl3ui::Nl3Panel panel(proc);
        panel.mouseDown(makeMouseEvent(panel, keyC2Pos, leftMods));
        pumpAudio(proc, 2);
        CHECK(proc.getUiState().heldNotes[36], "Keybed press activates C2");
        panel.mouseUp(makeMouseEvent(panel, keyC2Pos, leftMods));
        pumpAudio(proc, 2);
        CHECK(!proc.getUiState().heldNotes[36], "Normal JUCE mouseUp (with leftMods) releases C2");

        panel.mouseDown(makeMouseEvent(panel, stickRightPos, leftMods));
        pumpAudio(proc, 2);
        panel.mouseUp(makeMouseEvent(panel, stickRightPos, leftMods));
        pumpAudio(proc, 2);
        CHECK(std::fabs(proc.getUiState().pitchStick) < 0.001f,
              "Normal JUCE mouseUp (with leftMods) recenters PitchStick");

        panel.mouseDown(makeMouseEvent(panel, modTopPos, leftMods));
        panel.mouseUp(makeMouseEvent(panel, modTopPos, leftMods));
        pumpAudio(proc, 2);
        CHECK(proc.getUiState().modWheel > 0.98f,
              "Stone ModWheel top click maps 1:1 to 1.0 and holds position");
        panel.mouseDoubleClick(makeMouseEvent(panel, modCenterPos, leftMods));
        pumpAudio(proc, 2);
        CHECK(std::fabs(proc.getUiState().modWheel) < 0.001f,
              "Stone ModWheel double-click resets to 0.0");
    }

    // 5. Right-click alone on keybed or button does not trigger controls
    {
        nl3ui::Nl3Panel panel(proc);
        panel.mouseDown(makeMouseEvent(panel, keyC2Pos, rightMods));
        panel.mouseDown(makeMouseEvent(panel, unisonBtnPos, rightMods));
        pumpAudio(proc, 2);
        CHECK(!proc.getUiState().heldNotes[36], "Right-click on keybed does not play note");
        CHECK(!proc.isPanelButtonDown(nl3::hw::BTN_UNISON), "Right-click on button does not press switch");
    }

    // 6. Right-click mid-drag must NOT clobber active drag before mouseUp
    {
        nl3ui::Nl3Panel panel(proc);
        panel.mouseDown(makeMouseEvent(panel, keyC2Pos, leftMods));
        pumpAudio(proc, 2);
        panel.mouseDown(makeMouseEvent(panel, emptyPos, bothMods));
        panel.mouseUp(makeMouseEvent(panel, keyC2Pos, leftMods));
        pumpAudio(proc, 2);
        CHECK(!proc.getUiState().heldNotes[36],
              "Right-click mid-keybed-drag does not leave C2 stuck after mouseUp");

        panel.mouseDown(makeMouseEvent(panel, stickRightPos, leftMods));
        pumpAudio(proc, 2);
        panel.mouseDown(makeMouseEvent(panel, emptyPos, bothMods));
        panel.mouseUp(makeMouseEvent(panel, stickRightPos, leftMods));
        pumpAudio(proc, 2);
        CHECK(std::fabs(proc.getUiState().pitchStick) < 0.001f,
              "Right-click mid-PitchStick-drag does not leave PitchStick deflected after mouseUp");

        panel.mouseDown(makeMouseEvent(panel, unisonBtnPos, leftMods));
        pumpAudio(proc, 2);
        panel.mouseDown(makeMouseEvent(panel, emptyPos, bothMods));
        panel.mouseUp(makeMouseEvent(panel, unisonBtnPos, leftMods));
        pumpAudio(proc, 8);
        CHECK(!proc.isPanelButtonDown(nl3::hw::BTN_UNISON),
              "Right-click mid-button-drag does not leave UNISON stuck after mouseUp");
    }

    // 7. Overlapping second left mouseDown without mouseUp releases prior active drag
    {
        nl3ui::Nl3Panel panel(proc);
        panel.mouseDown(makeMouseEvent(panel, keyC2Pos, leftMods));
        pumpAudio(proc, 2);
        panel.mouseDown(makeMouseEvent(panel, emptyPos, leftMods));
        pumpAudio(proc, 2);
        CHECK(!proc.getUiState().heldNotes[36],
              "Overlapping left mouseDown releases prior active keybed note");
    }
}

void testEditorQwertyLifecycleAndAspect() {
    std::cout << "\n=== OpenNl3Editor QWERTY Lifecycle & Aspect Ratio ===\n";
    OpenNl3Processor proc;
    proc.prepareToPlay(48000.0, 512);

    // 1. focusLost releases held QWERTY notes
    {
        OpenNl3Editor editor(proc);
        CHECK(editor.panel().encoderCount() == 26, "Panel builds 26 infinite encoders");
        CHECK(editor.panel().triWindowCount() == 10, "Panel builds 10 2x3 LED windows");
        CHECK(editor.getWidth() == 1280 && editor.getHeight() == 768,
              "Editor opens at 0.80x (1280x768)");
        juce::String toolbarPatchText;
        for (int i = 0; i < editor.getNumChildComponents() && toolbarPatchText.isEmpty(); ++i) {
            auto* child = editor.getChildComponent(i);
            for (int j = 0; j < child->getNumChildComponents(); ++j) {
                if (auto* btn = dynamic_cast<juce::TextButton*>(child->getChildComponent(j))) {
                    if (btn->getTitle() == "Patch Browser") {
                        toolbarPatchText = btn->getButtonText();
                        break;
                    }
                }
            }
        }
        CHECK(toolbarPatchText == "BA Andy Moor  v",
              "Editor toolbar immediately displays 'BA Andy Moor  v' on startup");

        editor.panel().setInspectorVisible(true);
        CHECK(editor.getWidth() == 1280 && editor.getHeight() == 877,
              "Opening Silicon Inspector preserves 0.80x scale (1280x877)");
        editor.panel().setInspectorVisible(false);
        CHECK(editor.getWidth() == 1280 && editor.getHeight() == 768,
              "Closing Silicon Inspector restores 1280x768");

        editor.syncQwertyKeys([](int code) { return code == 'Q'; });
        pumpAudio(proc, 2);
        CHECK(proc.getUiState().heldNotes[60], "QWERTY 'Q' triggers C4 (MIDI 60)");

        editor.focusLost(juce::Component::focusChangedDirectly);
        pumpAudio(proc, 2);
        CHECK(!proc.getUiState().heldNotes[60], "focusLost releases held QWERTY C4");

        // Escape clears qwertyHeld_ so re-pressing 'Z' works cleanly
        editor.syncQwertyKeys([](int code) { return code == 'Z'; });
        pumpAudio(proc, 2);
        CHECK(proc.getUiState().heldNotes[48], "QWERTY 'Z' triggers C3 (MIDI 48)");
        editor.keyPressed(juce::KeyPress(juce::KeyPress::escapeKey));
        pumpAudio(proc, 2);
        CHECK(!proc.getUiState().heldNotes[48], "Escape releases held QWERTY C3");
        const bool retriggered = editor.syncQwertyKeys([](int code) { return code == 'Z'; });
        pumpAudio(proc, 2);
        CHECK(retriggered && proc.getUiState().heldNotes[48],
              "QWERTY 'Z' retriggers cleanly after Escape panic");

        // Hold E4 across editor destruction
        editor.syncQwertyKeys([](int code) { return code == 'E'; });
        pumpAudio(proc, 2);
        CHECK(!proc.getUiState().heldNotes[48] && proc.getUiState().heldNotes[64],
              "QWERTY transitions Z -> E (MIDI 64)");
    }
    pumpAudio(proc, 2);
    CHECK(!proc.getUiState().heldNotes[64], "~OpenNl3Editor releases held QWERTY E4");
}

void testUiBashRegressions() {
    std::cout << "\n=== UI Bug-Bash Regressions (SHOT-OpenAM-NL3-HW-a, NL3HW-c4, ATC1-c11, SHOT-SUITE-a) ===\n";
    OpenNl3Processor proc;
    proc.prepareToPlay(48000.0, 256);

    // 1. SHOT-OpenAM-NL3-HW-a: UNISON and ANALOG button LEDs clear the ANALOG UNISON amber title tab (y <= 158.5)
    {
        OpenNl3Editor editor(proc);
        const auto uniBtn = editor.panel().buttonBoundsForHwId(nl3ui::Nl3Panel::kBtnUnisonEnsOn);
        const auto anaBtn = editor.panel().buttonBoundsForHwId(nl3ui::Nl3Panel::kBtnUnisonEnsModel);
        // drawTactButton draws LED center at bounds.getY() - 8.5f with outer bezel radius 4.3f
        const float uniLedTop = uniBtn.getY() - 8.5f - 4.3f;
        const float anaLedTop = anaBtn.getY() - 8.5f - 4.3f;
        CHECK(!uniBtn.isEmpty() && !anaBtn.isEmpty() && uniLedTop >= 162.0f && anaLedTop >= 162.0f,
              "UNISON and ANALOG button LEDs clear the ANALOG UNISON module title tab (y=158.5)");

        // 2. SHOT-SUITE-a: Toolbar 'A>B' button fits wide Verdana font without truncation
        juce::TextButton* abCopy = nullptr;
        for (int i = 0; i < editor.getNumChildComponents() && abCopy == nullptr; ++i) {
            auto* child = editor.getChildComponent(i);
            for (int j = 0; j < child->getNumChildComponents(); ++j) {
                if (auto* btn = dynamic_cast<juce::TextButton*>(child->getChildComponent(j))) {
                    if (btn->getTitle() == "Copy A/B") {
                        abCopy = btn;
                        break;
                    }
                }
            }
        }
        CHECK(abCopy != nullptr && abCopy->getWidth() >= 42, "Toolbar A>B button widened to >= 42 px");
        if (abCopy != nullptr) {
            const auto font = abCopy->getLookAndFeel().getTextButtonFont(*abCopy, abCopy->getHeight());
            const juce::Font verdana(juce::FontOptions("Verdana", font.getHeight(), juce::Font::plain).withMetricsKind(font.getMetricsKind()));
            const int indent = std::min(juce::roundToInt(font.getHeight() * 0.6f),
                                        2 + std::min(abCopy->getWidth(), abCopy->getHeight()) / 2 / 2);
            const int textW = abCopy->getWidth() - 2 * indent;
            const float neededW = juce::GlyphArrangement::getStringWidth(verdana, "A>B")
                                * juce::Font::getDefaultMinimumHorizontalScaleFactor();
            CHECK(neededW <= static_cast<float>(textW), "A>B fits toolbar button in Verdana without truncation");
        }
    }

    // 3. ATC1-c11: Direct value entry parses formatted text (BPM, %, choices)
    {
        CHECK(proc.midiCc().applyDirectValueText("arpRate", "135 BPM"), "Direct value entry accepts '135 BPM' on arpRate");
        CHECK(std::fabs(proc.apvts().getRawParameterValue("arpRate")->load() - 0.50f) < 0.01f,
              "'135 BPM' maps to 0.50 normalized arpRate");
        CHECK(proc.midiCc().applyDirectValueText("pitchStick", "-50%"), "Direct value entry accepts '-50%' on pitchStick");
        CHECK(std::fabs(proc.apvts().getRawParameterValue("pitchStick")->load() - (-0.50f)) < 0.01f,
              "'-50%' maps to -0.50 bipolar pitchStick");
        CHECK(proc.midiCc().applyDirectValueText("masterLevel", "50"), "Direct value entry accepts '50' on masterLevel");
        CHECK(std::fabs(proc.apvts().getRawParameterValue("masterLevel")->load() - 0.50f) < 0.01f,
              "'50' maps to 50% (0.50) masterLevel");
        CHECK(proc.midiCc().applyDirectValueText("activeSlot", "Slot C"), "Direct value entry accepts 'Slot C' on activeSlot");
        CHECK(juce::roundToInt(proc.apvts().getRawParameterValue("activeSlot")->load()) == 2,
              "'Slot C' selects slot index 2");
        proc.midiCc().resetParamToDefault("arpRate");
        proc.midiCc().resetParamToDefault("pitchStick");
        proc.midiCc().resetParamToDefault("masterLevel");
        proc.midiCc().resetParamToDefault("activeSlot");
    }

    // 4. NL3HW-c4: Slot A..D button sync, .syx import 20-param sync, Undo/A-B slot & patch sync, and encoder MIDI Out sync
    {
        proc.setPanelButton(nl3::hw::BTN_SLOT_C, true);
        proc.setPanelButton(nl3::hw::BTN_SLOT_C, false);
        pumpAudio(proc, 4);
        CHECK(proc.getUiState().activeSlot == 2
                  && juce::roundToInt(proc.apvts().getRawParameterValue("activeSlot")->load()) == 2,
              "Clicking front-panel SLOT C updates activeSlot state and APVTS parameter to Slot C");
        proc.selectSlot(0);
        pumpAudio(proc, 4);
        CHECK(proc.getUiState().activeSlot == 0, "selectSlot(0) restores Slot A");

        if (proc.getUiState().hw.romLoaded) {
            const auto& banks = proc.patchManager().banks();
            if (banks.size() >= 2 && !banks[1].patches.empty()) {
                // Export Bank 1 Patch 0 ("BA Bass 1") as a standalone .syx and re-import it while on Bank 0 Patch 0 ("BA Andy Moor")
                CHECK(proc.loadPatchRecord(banks[1].patches[0]), "Load BA Bass 1 to capture its 20 synth CC values");
                pumpAudio(proc, 8);
                const float bass1Mix = proc.apvts().getRawParameterValue("oscMix")->load();
                const float bass1Flt = proc.apvts().getRawParameterValue("flt1Freq")->load();
                const auto tmpSyx = juce::File::createTempFile(".syx");
                CHECK(proc.exportSysexDump(tmpSyx), "Export BA Bass 1 .syx");
                CHECK(tmpSyx.getSize() == 261, "Exported Lead 3 .syx is an authentic 261-byte patch frame");

                CHECK(proc.loadPatchRecord(banks[0].patches[0]), "Switch back to BA Andy Moor");
                pumpAudio(proc, 8);
                CHECK(proc.importSysexFromFile(tmpSyx), "Re-import BA Bass 1 .syx");
                pumpAudio(proc, 8);
                tmpSyx.deleteFile();
                CHECK(proc.apvts().getRawParameterValue("oscMix")->load() == bass1Mix
                          && proc.apvts().getRawParameterValue("flt1Freq")->load() == bass1Flt,
                      "importSysexFromFile decodes and updates the 20 host synthesis CC parameters");

                // A/B Compare across different slots & programs
                CHECK(proc.loadPatchRecord(banks[0].patches[0]), "Load BA Andy Moor in A/B Slot A");
                proc.selectSlot(0);
                pumpAudio(proc, 8);
                proc.selectAbSlot(1);
                CHECK(proc.loadPatchRecord(banks[1].patches[0]), "Load BA Bass 1 in A/B Slot B");
                proc.selectSlot(2);
                pumpAudio(proc, 8);
                proc.selectAbSlot(0);
                pumpAudio(proc, 8);
                CHECK(proc.getUiState().activeSlot == 0 && proc.getProgramName(proc.getCurrentProgram()) == "BA Andy Moor",
                      "Switching A/B Compare back to Slot A restores both Active Slot A and program BA Andy Moor");

                // Panel encoder turn -> firmware MIDI Out CC -> APVTS synthesis param sync
                const float fltBefore = proc.apvts().getRawParameterValue("flt1Freq")->load();
                proc.turnEncoder(nl3::hw::ENC_FLT1_FREQ, -24);
                pumpAudio(proc, 24);
                const float fltAfter = proc.apvts().getRawParameterValue("flt1Freq")->load();
                CHECK(fltAfter != fltBefore, "Turning panel Filter 1 encoder syncs APVTS flt1Freq via hardware MIDI Out");
            }
        }

        // 5. Wave 2A/2B/2C/2D: JUCE 8 mouseUp, off-keybed glissando, CC override reset at default, overlay QWERTY release, and ROM label height
        {
            OpenNl3Editor ed(proc);
            ed.setSize(1600, 1008);
            auto& pnl = ed.panel();
            const juce::ModifierKeys leftMods(juce::ModifierKeys::leftButtonModifier);
            const juce::ModifierKeys rightOnlyMods(juce::ModifierKeys::rightButtonModifier);
            const auto t0 = juce::Time::getCurrentTime();
            const auto kb = pnl.keybedBounds();
            const juce::Point<float> kPt(kb.getX() + 18.0f, kb.getBottom() - 20.0f);
            pnl.mouseDown(juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), kPt, leftMods,
                                           1.0f, 0.0f, 0.0f, 0.0f, 0.0f, &pnl, &pnl, t0, kPt, t0, 1, false));
            pumpAudio(proc, 2);
            const auto stDown = proc.getUiState();
            const bool anyDown = std::any_of(stDown.heldNotes.begin(), stDown.heldNotes.end(), [](bool h) { return h; });
            CHECK(anyDown, "Wave 2A: keybed mouseDown triggers note");
            pnl.mouseUp(juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), kPt, rightOnlyMods,
                                         1.0f, 0.0f, 0.0f, 0.0f, 0.0f, &pnl, &pnl, t0, kPt, t0, 1, false));
            pumpAudio(proc, 2);
            const auto stMid = proc.getUiState();
            CHECK(std::any_of(stMid.heldNotes.begin(), stMid.heldNotes.end(), [](bool h) { return h; }),
                  "Wave 2A: stray right-only mouseUp does not drop left-held key");
            const juce::Point<float> offPt(kPt.x, kb.getY() - 20.0f);
            pnl.mouseDrag(juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), offPt, leftMods,
                                           1.0f, 0.0f, 0.0f, 0.0f, 0.0f, &pnl, &pnl, t0, kPt, t0, 1, false));
            pumpAudio(proc, 2);
            const auto stOff = proc.getUiState();
            CHECK(std::none_of(stOff.heldNotes.begin(), stOff.heldNotes.end(), [](bool h) { return h; }),
                  "Wave 2A: off-keybed glissando drag releases held note immediately");
            pnl.mouseUp(juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), offPt, leftMods,
                                         1.0f, 0.0f, 0.0f, 0.0f, 0.0f, &pnl, &pnl, t0, kPt, t0, 1, false));

            const auto psC = pnl.pitchStickBounds().getCentre();
            pnl.mouseDown(juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), psC, leftMods,
                                           1.0f, 0.0f, 0.0f, 0.0f, 0.0f, &pnl, &pnl, t0, psC, t0, 1, false));
            const juce::Point<float> psDrag(psC.x + 25.0f, psC.y);
            pnl.mouseDrag(juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), psDrag, leftMods,
                                           1.0f, 0.0f, 0.0f, 0.0f, 0.0f, &pnl, &pnl, t0, psC, t0, 1, false));
            pumpAudio(proc, 2);
            CHECK(std::fabs(proc.getUiState().pitchStick) > 0.1f, "Wave 2A: pitch stick drag bends away from center");
            pnl.mouseUp(juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), psDrag, leftMods,
                                         1.0f, 0.0f, 0.0f, 0.0f, 0.0f, &pnl, &pnl, t0, psC, t0, 1, false));
            pumpAudio(proc, 2);
            CHECK(std::fabs(proc.getUiState().pitchStick) < 1e-4f,
                  "Wave 2A: JUCE 8 leftButtonModifier mouseUp centers pitch stick");

            // Wave 2C: CC override reset when host parameter is ALREADY at default
            proc.midiCc().resetParamToDefault("masterLevel");
            proc.midiCc().assignCc("masterLevel", 7);
            proc.midiCc().applyCc(7, 16);
            CHECK(proc.midiCc().hasOverride("masterLevel"), "Wave 2C: CC 7 creates override on masterLevel");
            proc.midiCc().resetParamToDefault("masterLevel");
            CHECK(!proc.midiCc().hasOverride("masterLevel")
                      && std::fabs(proc.midiCc().valueFor("masterLevel") - 0.90f) < 0.02f,
                  "Wave 2C: resetParamToDefault clears CC override when host param was already at default");
            proc.midiCc().assignCc("masterLevel", -1);

            // Interactive MIDI Learn: arm, ignore CC 120/121/123, capture CC 0 and normal CC through processBlock,
            // immediate apply, flushHostNotification, unlearn, Esc cancel, and right-click menu wiring.
            {
                auto sendCcBlock = [&](std::initializer_list<std::pair<int, int>> ccs) {
                    juce::AudioBuffer<float> buf(2, 256);
                    buf.clear();
                    juce::MidiBuffer midi;
                    int pos = 0;
                    for (const auto& kv : ccs)
                        midi.addEvent(juce::MidiMessage::controllerEvent(1, kv.first, kv.second), pos++);
                    proc.processBlock(buf, midi);
                };

                proc.midiCc().resetParamToDefault("masterLevel");
                const int baseChildren = ed.getNumChildComponents();
                proc.midiCc().startLearn("masterLevel", &ed);
                const bool armedOk = proc.midiCc().isLearning("masterLevel")
                                  && proc.midiCc().learningDisplayName() == "Master Level"
                                  && ed.getNumChildComponents() == baseChildren + 1;
                sendCcBlock({ { 120, 0 }, { 121, 0 }, { 123, 0 } });
                const bool ignoredMode = proc.midiCc().isLearning("masterLevel")
                                      && proc.midiCc().assignment("masterLevel") == -1;
                sendCcBlock({ { 0, 64 } });
                const float exp64 = 64.0f / 127.0f;
                const bool learnedCc0 = !proc.midiCc().isLearning()
                                     && proc.midiCc().assignment("masterLevel") == 0
                                     && proc.midiCc().hasMapping(0)
                                     && std::fabs(proc.midiCc().valueFor("masterLevel") - exp64) < 0.02f
                                     && std::fabs(proc.getUiState().masterLevel - exp64) < 0.02f
                                     && proc.midiCc().flushHostNotification()
                                     && !proc.midiCc().flushHostNotification();
                proc.midiCc().startLearn("masterLevel", &ed);
                sendCcBlock({ { 74, 100 } });
                const float exp100 = 100.0f / 127.0f;
                const bool learnedCc74 = !proc.midiCc().isLearning()
                                      && proc.midiCc().assignment("masterLevel") == 74
                                      && std::fabs(proc.midiCc().valueFor("masterLevel") - exp100) < 0.02f
                                      && proc.midiCc().flushHostNotification()
                                      && !proc.midiCc().hasMapping(0);
                proc.midiCc().assignCc("masterLevel", -1);
                const bool unlearnedOk = proc.midiCc().assignment("masterLevel") == -1
                                      && !proc.midiCc().hasMapping(74)
                                      && std::fabs(proc.midiCc().valueFor("masterLevel") - 0.90f) < 0.02f;
                proc.midiCc().startLearn("masterLevel", &ed);
                const bool escCancelled = ed.keyPressed(juce::KeyPress(juce::KeyPress::escapeKey))
                                       && !proc.midiCc().isLearning()
                                       && ed.getNumChildComponents() == baseChildren;
                CHECK(armedOk && ignoredMode && learnedCc0 && learnedCc74 && unlearnedOk && escCancelled,
                      "MIDI Learn ignores CC 120/121/123, captures CC 0 and normal CC through processBlock with immediate apply, flushHostNotification, unlearn, and Esc banner cancel");

                auto opensMenuAt = [&](juce::Point<float> pt) {
                    juce::PopupMenu::dismissAllActiveMenus();
                    pnl.mouseDown(juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), pt, rightOnlyMods,
                                                   1.0f, 0.0f, 0.0f, 0.0f, 0.0f, &pnl, &pnl, t0, pt, t0, 1, false));
                    return juce::PopupMenu::dismissAllActiveMenus();
                };
                CHECK(opensMenuAt(pnl.encoderCenterForHwId(nl3::hw::ENC_FLT1_FREQ))
                          && opensMenuAt(pnl.pitchStickBounds().getCentre())
                          && opensMenuAt(pnl.buttonBoundsForHwId(nl3::hw::BTN_SLOT_A).getCentre()),
                      "Right-click opens MIDI Learn parameter menu on synthesis encoders, Pitch Stick, and Active Slot");
            }

            // Wave 2B & 2D: Opening overlay releases held QWERTY note, blocks Cmd+Z, Esc closes overlay, ROM label height >= 180
            ed.syncQwertyKeys([](int code) { return code == 'Z'; });
            pumpAudio(proc, 2);
            CHECK(proc.getUiState().heldNotes[48], "Wave 2B: QWERTY 'Z' triggers MIDI 48");
            ed.setBrowserOverlayVisible(true);
            pumpAudio(proc, 2);
            CHECK(!proc.getUiState().heldNotes[48], "Wave 2B: opening Patch Browser releases held QWERTY MIDI 48");
            CHECK(!ed.keyPressed(juce::KeyPress('z', juce::ModifierKeys::commandModifier, 0)),
                  "Wave 2B: Cmd+Z blocked while Patch Browser is open");
            CHECK(ed.keyPressed(juce::KeyPress(juce::KeyPress::escapeKey)),
                  "Wave 2C: Esc closes Patch Browser overlay");

            ed.setSettingsOverlayVisible(true);
            int maxRomLblH = 0;
            std::function<void(juce::Component&)> scanRomLbl = [&](juce::Component& c) {
                if (auto* lbl = dynamic_cast<juce::Label*>(&c))
                    if (lbl->getText().contains("Expected:") && lbl->getText().contains("SHA-256:"))
                        maxRomLblH = std::max(maxRomLblH, lbl->getHeight());
                if (auto* tabs = dynamic_cast<juce::TabbedComponent*>(&c))
                    for (int ti = 0; ti < tabs->getNumTabs(); ++ti)
                        if (auto* page = tabs->getTabContentComponent(ti))
                            scanRomLbl(*page);
                for (auto* ch : c.getChildren())
                    scanRomLbl(*ch);
            };
            scanRomLbl(ed);
            ed.setSettingsOverlayVisible(false);
            CHECK(maxRomLblH >= 180, "Wave 2D: ExtendedSettingsDialog Interface & HW ROM label height >= 180 px");
        }
    }
}

void testBundledPresetBanks() {
    std::cout << "\n=== Bundled Preset Banks ===\n";
    OpenNl3Processor proc;
    const auto& banks = proc.patchManager().banks();
    CHECK(banks.size() >= 2, "At least 2 bundled banks registered");
    if (banks.size() < 2) return;

    CHECK(banks[0].name == "Alan M: NL3 rev3" && banks[0].readOnly && banks[0].patches.size() == 128,
          "Bank 0 is read-only 'Alan M: NL3 rev3' (128 patches)");
    CHECK(banks[1].name == "Alan M: NL2 for NL3" && banks[1].readOnly && banks[1].patches.size() == 128,
          "Bank 1 is read-only 'Alan M: NL2 for NL3' (128 patches)");
    if (banks[0].patches.empty() || banks[1].patches.empty()) return;

    CHECK(banks[0].patches[0].name == "BA Andy Moor", "Bank 0 slot 0 name decoded and trimmed");
    CHECK(banks[1].patches[0].name == "BA Bass 1", "Bank 1 slot 0 name decoded and trimmed");

    const juce::String id0 = banks[0].id;
    const juce::String id1 = banks[1].id;
    const suite::PatchRecord firstPatch = banks[0].patches[0];
    CHECK(!proc.renameUserPatchBank(id0, "Renamed") && !proc.deleteUserPatchBank(id0),
          "Bundled bank 0 cannot be renamed or deleted");
    CHECK(!proc.renameUserPatchBank(id1, "Renamed") && !proc.deleteUserPatchBank(id1),
          "Bundled bank 1 cannot be renamed or deleted");

    CHECK(proc.getNumPrograms() == 128 && proc.getCurrentProgram() == 0
              && proc.getProgramName(0).contains("BA Andy Moor")
              && !proc.isPatchDirty() && proc.patchManager().recents().isEmpty(),
          "Fresh startup selects 'BA Andy Moor' (slot 0 of 128) cleanly without marking recents");

    proc.rebuildPatchManagerBanks();
    const auto& after = proc.patchManager().banks();
    CHECK(after.size() >= 2 && after[0].id == id0 && after[1].id == id1,
          "Bundled banks stay at top after rescan");
    const bool hasRom = proc.getUiState().hw.romLoaded;
    if (!hasRom) {
        CHECK(!proc.loadPatchRecord(firstPatch) && proc.getUiState().statusToast.isNotEmpty(),
              "Loading bundled patch without ROM fails gracefully with toast");
    } else {
        const auto st = proc.getUiState();
        const juce::String row0(st.hw.lcdRow0);
        const juce::String row1(st.hw.lcdRow1);
        CHECK(row0.contains("Bass") && row1.contains("BA And") && row1.contains("Moor"),
              "Fresh startup with ROM settles OS v1.20 LCD to 'BA Andy Moor'");
    }

    const juce::String secondName = after[0].patches[1].name;
    proc.setCurrentProgram(1);
    CHECK(proc.getCurrentProgram() == 1 && proc.getProgramName(1) == secondName,
          "setCurrentProgram(1) stays in Alan M: NL3 rev3 bank");
    juce::MemoryBlock bundledState;
    proc.getStateInformation(bundledState);

    if (hasRom) {
        CHECK(proc.loadPatchRecord(after[1].patches[0]) && proc.getCurrentProgram() == 0
                  && proc.getProgramName(0) == "BA Bass 1" && proc.patchManager().recents().isEmpty(),
              "loadPatchRecord switches to Alan M: NL2 for NL3 without writing recents in tests");
    }

    proc.selectBankAndProgram(3, 42);
    CHECK(proc.getProgramName(42) == "B4-043",
          "selectBankAndProgram(3, 42) switches to 'B4-043'");
    juce::MemoryBlock flashState;
    proc.getStateInformation(flashState);

    OpenNl3Processor restored;
    restored.setStateInformation(flashState.getData(), static_cast<int>(flashState.getSize()));
    CHECK(restored.getCurrentProgram() == 42 && restored.getProgramName(42) == "B4-043",
          "Hardware Flash bank 'B4-043' round-trips through state");

    restored.setStateInformation(bundledState.getData(), static_cast<int>(bundledState.getSize()));
    CHECK(restored.getCurrentProgram() == 1 && restored.getProgramName(1) == secondName,
          "Bundled bank and slot round-trip through state");

    juce::ValueTree legacy("OpenNL3State");
    legacy.setProperty("version", 2, nullptr);
    juce::MemoryBlock legacyState;
    {
        juce::MemoryOutputStream mos(legacyState, false);
        legacy.writeToStream(mos);
    }
    restored.setStateInformation(legacyState.getData(), static_cast<int>(legacyState.getSize()));
    CHECK(restored.getCurrentProgram() == 0 && restored.getProgramName(0) == "B1-001",
          "Legacy v2 state without activeBankId restores hardware 'B1-001'");

    restored.setStateInformation(bundledState.getData(), static_cast<int>(bundledState.getSize()));
    restored.triggerInitSound(false);
    CHECK(restored.getProgramName(0) == "B1-001",
          "triggerInitSound() clears active bundled bank back to hardware bank");

    if (hasRom) {
        auto renderRms = [](OpenNl3Processor& p) {
            p.prepareToPlay(48000.0, 256);
            auto s = p.getExtendedSettings();
            s.rt.vintageDrift = 0.0f;
            p.applyExtendedSettings(s);
            juce::AudioBuffer<float> b(2, 256);
            juce::MidiBuffer empty;
            int warm = 0;
            while (warm < 24) {
                b.clear();
                p.processBlock(b, empty);
                ++warm;
            }
            juce::MidiBuffer on;
            on.addEvent(juce::MidiMessage::noteOn(1, 60, juce::uint8(100)), 0);
            double sumSq = 0.0;
            int blk = 0;
            while (blk < 36) {
                b.clear();
                juce::MidiBuffer m;
                if (blk == 0)
                    m = on;
                p.processBlock(b, m);
                if (blk >= 4) {
                    const float* ch0 = b.getReadPointer(0);
                    int i = 0;
                    while (i < 256) {
                        sumSq += static_cast<double>(ch0[i]) * static_cast<double>(ch0[i]);
                        ++i;
                    }
                }
                ++blk;
            }
            juce::MidiBuffer off;
            off.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
            int rel = 0;
            while (rel < 20) {
                b.clear();
                juce::MidiBuffer m;
                if (rel == 0)
                    m = off;
                p.processBlock(b, m);
                ++rel;
            }
            p.reset();
            return std::sqrt(sumSq / static_cast<double>(32 * 256));
        };

        CHECK(proc.loadPatchRecord(firstPatch), "Load BA Andy Moor for NL3HW-c3 baseline");
        juce::MemoryBlock baseMb;
        proc.getStateInformation(baseMb);
        const double baseRms = renderRms(proc);

        // Simulate a v1.4.3 state (version 2, bundled_0 prog 0, all 20 synth params stuck at static defVal).
        auto v2Tree = juce::ValueTree::readFromData(baseMb.getData(), baseMb.getSize());
        v2Tree.setProperty("version", 2, nullptr);
        v2Tree.removeProperty("synthCcMask", nullptr);
        auto v2Params = v2Tree.getChildWithName(proc.apvts().state.getType());
        int ci = 0;
        while (v2Params.isValid() && ci < v2Params.getNumChildren()) {
            auto ch = v2Params.getChild(ci);
            if (ch.hasType("PARAM")) {
                const auto pid = ch.getProperty("id").toString();
                size_t ki = 0;
                while (ki < OpenNl3Processor::kSynthCcParams.size()) {
                    if (pid == OpenNl3Processor::kSynthCcParams[ki].id)
                        ch.setProperty("value", static_cast<double>(OpenNl3Processor::kSynthCcParams[ki].defVal), nullptr);
                    ++ki;
                }
            }
            ++ci;
        }
        juce::MemoryBlock v2Mb;
        {
            juce::MemoryOutputStream mos(v2Mb, false);
            v2Tree.writeToStream(mos);
        }
        restored.setStateInformation(v2Mb.getData(), static_cast<int>(v2Mb.getSize()));
        const double v2Rms = renderRms(restored);
        juce::MemoryBlock resavedV3;
        restored.getStateInformation(resavedV3);
        OpenNl3Processor v2ResavedProc;
        v2ResavedProc.setStateInformation(resavedV3.getData(), static_cast<int>(resavedV3.getSize()));
        const double v2ResavedRms = renderRms(v2ResavedProc);
        const float upgradedFlt1 = restored.apvts().getRawParameterValue("flt1Freq")->load();
        CHECK(upgradedFlt1 < 127.0f && baseRms > 0.01
                  && std::abs(20.0 * std::log10(v2Rms / baseRms)) < 4.0
                  && std::abs(20.0 * std::log10(v2ResavedRms / baseRms)) < 4.0,
              "v1.4.3 legacy state upgrades synthesis APVTS defaults and preserves BA Andy Moor sound across v3 re-save");

        // Edit ampAtk (0 -> 127), flt1Freq (-> 0), flt2Freq (-> 0), and fltEnvAmt (-> 0) via APVTS, save v3 state, restore, and verify attenuation.
        CHECK(proc.loadPatchRecord(firstPatch), "Load BA Andy Moor for NL3HW-c3 edit test");
        if (auto* pAtk = proc.apvts().getParameter("ampAtk"))
            pAtk->setValueNotifyingHost(pAtk->convertTo0to1(127.0f));
        if (auto* pFlt1 = proc.apvts().getParameter("flt1Freq"))
            pFlt1->setValueNotifyingHost(pFlt1->convertTo0to1(0.0f));
        if (auto* pFlt2 = proc.apvts().getParameter("flt2Freq"))
            pFlt2->setValueNotifyingHost(pFlt2->convertTo0to1(0.0f));
        if (auto* pEnvAmt = proc.apvts().getParameter("fltEnvAmt"))
            pEnvAmt->setValueNotifyingHost(pEnvAmt->convertTo0to1(0.0f));
        juce::MemoryBlock editedMb;
        proc.getStateInformation(editedMb);
        v2ResavedProc.setStateInformation(editedMb.getData(), static_cast<int>(editedMb.getSize()));
        const double editedRms = renderRms(v2ResavedProc);
        const float restoredAtk = v2ResavedProc.apvts().getRawParameterValue("ampAtk")->load();
        const float restoredFlt1 = v2ResavedProc.apvts().getRawParameterValue("flt1Freq")->load();
        CHECK(restoredAtk == 127.0f && restoredFlt1 == 0.0f && editedRms < baseRms * 0.05,
              "Restored v3 host parameter edits reach the firmware and attenuate output by >26 dB");
    }
}

void testAuxLookaheadAlignmentAndMidiClock() {
    std::cout << "\n=== Aux Lookahead PDC Alignment & Sample-Accurate MIDI Clock ===\n";

    // NL3-002: SafetyLimiter Lookahead delays auxL/auxR by exact 64 samples, keeping Aux dry and clearing on reset/toggle/re-enable
    {
        suite::SafetyLimiter lim;
        lim.prepare(44100.0);
        lim.setMode(suite::SafetyLimiter::Mode::Lookahead);
        lim.setMasterVolumeDb(-6.0f);
        lim.setCeilingDb(-0.3f);
        CHECK(lim.latencySamples() == 64, "SafetyLimiter Lookahead reports 64-sample latency");

        std::vector<float> mainL(256, 0.0f), mainR(256, 0.0f), auxL(256, 0.0f), auxR(256, 0.0f);
        mainL[0] = mainR[0] = 0.5f;
        auxL[0] = auxR[0] = 0.5f;
        lim.process(mainL.data(), mainR.data(), 256, auxL.data(), auxR.data());

        int mainPeakIdx = 0, auxPeakIdx = 0;
        for (int i = 1; i < 256; ++i) {
            if (std::fabs(mainL[size_t(i)]) > std::fabs(mainL[size_t(mainPeakIdx)])) mainPeakIdx = i;
            if (std::fabs(auxL[size_t(i)]) > std::fabs(auxL[size_t(auxPeakIdx)])) auxPeakIdx = i;
        }
        CHECK(mainPeakIdx == 64 && auxPeakIdx == 64,
              "Lookahead aligns main and aux impulse peaks at exact sample index 64");
        CHECK(std::fabs(auxL[64] - 0.5f) < 1e-6f && std::fabs(auxR[64] - 0.5f) < 1e-6f,
              "Lookahead aux ring stays dry/pre-master-volume");

        // Leave energy in aux ring, then reset() -> next block must be silent
        std::fill(mainL.begin(), mainL.end(), 0.0f);
        std::fill(mainR.begin(), mainR.end(), 0.0f);
        std::fill(auxL.begin(), auxL.end(), 0.25f);
        std::fill(auxR.begin(), auxR.end(), 0.25f);
        lim.process(mainL.data(), mainR.data(), 64, auxL.data(), auxR.data());
        lim.reset();
        std::fill(auxL.begin(), auxL.end(), 0.0f);
        std::fill(auxR.begin(), auxR.end(), 0.0f);
        lim.process(mainL.data(), mainR.data(), 128, auxL.data(), auxR.data());
        float postResetPeak = 0.0f;
        for (int i = 0; i < 128; ++i)
            postResetPeak = std::max(postResetPeak, std::max(std::fabs(auxL[size_t(i)]), std::fabs(auxR[size_t(i)])));
        CHECK(postResetPeak == 0.0f, "SafetyLimiter::reset() clears aux Lookahead ring buffer");

        // Mode toggle Lookahead -> SoftClip -> Lookahead clears stale aux samples
        std::fill(auxL.begin(), auxL.end(), 0.4f);
        std::fill(auxR.begin(), auxR.end(), 0.4f);
        lim.process(mainL.data(), mainR.data(), 64, auxL.data(), auxR.data());
        lim.setMode(suite::SafetyLimiter::Mode::SoftClip);
        lim.process(mainL.data(), mainR.data(), 16, auxL.data(), auxR.data());
        lim.setMode(suite::SafetyLimiter::Mode::Lookahead);
        std::fill(auxL.begin(), auxL.end(), 0.0f);
        std::fill(auxR.begin(), auxR.end(), 0.0f);
        lim.process(mainL.data(), mainR.data(), 128, auxL.data(), auxR.data());
        float postTogglePeak = 0.0f;
        for (int i = 0; i < 128; ++i)
            postTogglePeak = std::max(postTogglePeak, std::max(std::fabs(auxL[size_t(i)]), std::fabs(auxR[size_t(i)])));
        CHECK(postTogglePeak == 0.0f, "Mode toggle into Lookahead clears stale aux ring samples");

        // Disabling then re-enabling aux clears stale aux samples
        std::fill(auxL.begin(), auxL.end(), 0.4f);
        std::fill(auxR.begin(), auxR.end(), 0.4f);
        lim.process(mainL.data(), mainR.data(), 64, auxL.data(), auxR.data());
        lim.process(mainL.data(), mainR.data(), 16, nullptr, nullptr);
        std::fill(auxL.begin(), auxL.end(), 0.0f);
        std::fill(auxR.begin(), auxR.end(), 0.0f);
        lim.process(mainL.data(), mainR.data(), 128, auxL.data(), auxR.data());
        float postReenablePeak = 0.0f;
        for (int i = 0; i < 128; ++i)
            postReenablePeak = std::max(postReenablePeak, std::max(std::fabs(auxL[size_t(i)]), std::fabs(auxR[size_t(i)])));
        CHECK(postReenablePeak == 0.0f, "Re-enabling aux in Lookahead clears stale aux ring samples");
    }

    // NL3-002 processor-level PDC & multi-bus check
    {
        OpenNl3Processor proc;
        auto layout = proc.getBusesLayout();
        if (layout.outputBuses.size() > 1)
            layout.outputBuses.getReference(1) = juce::AudioChannelSet::stereo();
        const bool layoutOk = proc.setBusesLayout(layout);
        auto ext = proc.getExtendedSettings();
        ext.rt.limiterMode = static_cast<int>(suite::SafetyLimiter::Mode::Lookahead);
        ext.rt.zeroLatencyMode = false;
        proc.applyExtendedSettings(ext);
        proc.prepareToPlay(44100.0, 256);
        CHECK(layoutOk && proc.getLatencySamples() == 64,
              "OpenNl3Processor enables stereo aux bus and reports 64-sample PDC in Lookahead mode");
    }

    // NL3-003: Sample-accurate MIDI clock cursor matches identically across 64-, 512-, 919-, 1024-, and 2048-sample blocks
    auto collectTicks = [](double bpm, double sr, int totalSamples, int blockSize) {
        std::vector<int> ticks;
        double phase = 0.0;
        const double cps = (bpm * 24.0) / (60.0 * sr);
        int cursor = 0;
        while (cursor < totalSamples) {
            const int end = std::min(cursor + blockSize, totalSamples);
            int rendered = 0;
            OpenNl3Processor::advanceMidiClockSpan(
                phase, cps, cursor, end,
                [&](int start, int count) {
                    if (count > 0 && start == cursor + rendered) rendered += count;
                },
                [&]() { ticks.push_back(cursor + rendered); });
            if (rendered != end - cursor) ticks.push_back(-1);
            cursor = end;
        }
        return ticks;
    };

    const auto ref120 = collectTicks(120.0, 44100.0, 4096, 64);
    const bool match120 = ref120.size() == 4 && ref120[0] == 919 && ref120[1] == 1838 &&
                          ref120[2] == 2757 && ref120[3] == 3675 &&
                          collectTicks(120.0, 44100.0, 4096, 512) == ref120 &&
                          collectTicks(120.0, 44100.0, 4096, 919) == ref120 &&
                          collectTicks(120.0, 44100.0, 4096, 1024) == ref120 &&
                          collectTicks(120.0, 44100.0, 4096, 2048) == ref120;
    CHECK(match120, "120 BPM @ 44.1k MIDI clock ticks match identically across 64/512/919/1024/2048 blocks");

    const auto ref240 = collectTicks(240.0, 44100.0, 4096, 64);
    const bool match240 = ref240.size() == 8 &&
                          collectTicks(240.0, 44100.0, 4096, 512) == ref240 &&
                          collectTicks(240.0, 44100.0, 4096, 1024) == ref240 &&
                          collectTicks(240.0, 44100.0, 4096, 2048) == ref240;
    CHECK(match240, "240 BPM @ 44.1k MIDI clock ticks match identically across 64/512/1024/2048 blocks");

    // NL3-003 processor-level playhead transport test (0xFA + expected 0xF8 count + 0xFC)
    struct FakePlayHead : juce::AudioPlayHead {
        double bpm = 120.0;
        bool playing = false;
        juce::Optional<PositionInfo> getPosition() const override {
            PositionInfo info;
            info.setBpm(bpm);
            info.setIsPlaying(playing);
            return info;
        }
    } ph;

    OpenNl3Processor proc;
    proc.prepareToPlay(44100.0, 2048);
    proc.setPlayHead(&ph);
    const uint32_t rx0 = proc.getUiState().hw.midiRxCount;
    ph.bpm = 240.0;
    ph.playing = true;
    {
        juce::AudioBuffer<float> buf(2, 2048);
        buf.clear();
        juce::MidiBuffer midi;
        proc.processBlock(buf, midi);
    }
    const uint32_t rxPlaying = proc.getUiState().hw.midiRxCount - rx0;
    ph.playing = false;
    {
        juce::AudioBuffer<float> buf(2, 64);
        buf.clear();
        juce::MidiBuffer midi;
        proc.processBlock(buf, midi);
    }
    const uint32_t rxStopped = proc.getUiState().hw.midiRxCount - rx0;
    proc.setPlayHead(nullptr);
    // 2048 samples @ 240 BPM / 44.1k = 4 ticks (at 460, 919, 1379, 1838) + 1x 0xFA; stop adds 1x 0xFC
    CHECK(rxPlaying >= 5 && rxStopped == rxPlaying + 1,
          "processBlock emits 0xFA, due 0xF8 ticks, and 0xFC from host PlayHead");
}

// Returns the output peak of numBlocks blocks. The first block gets first.
float pumpPeak(OpenNl3Processor& proc, int numBlocks, const juce::MidiBuffer& first = {}) {
    juce::AudioBuffer<float> buf(2, 256);
    float peak = 0.0f;
    for (int i = 0; i < numBlocks; ++i) {
        buf.clear();
        juce::MidiBuffer midi;
        if (i == 0) midi = first;
        proc.processBlock(buf, midi);
        peak = std::max(peak, buf.getMagnitude(0, 256));
    }
    return peak;
}

void testStuckNotes() {
    std::cout << "\n=== Stuck Notes ===\n";
    OpenNl3Processor proc;
    if (!proc.getUiState().hw.romLoaded) {
        std::cout << "[SKIP] Stuck-note checks need the Lead 3 OS ROM\n";
        return;
    }
    proc.setPlayConfigDetails(0, 2, 44100.0, 256);
    proc.prepareToPlay(44100.0, 256);
    juce::MidiBuffer on;
    on.addEvent(juce::MidiMessage::noteOn(1, 60, juce::uint8(100)), 7);
    juce::MidiBuffer off;
    off.addEvent(juce::MidiMessage::noteOff(1, 60), 7);

    // A block that misses the board lock keeps its note-off.
    const float lockPlayed = pumpPeak(proc, 40, on);
    {
        std::promise<void> locked;
        std::promise<void> unlock;
        std::thread holder([&]() {
            auto lk = proc.acquireBoardLockForTest();
            locked.set_value();
            unlock.get_future().wait();
        });
        locked.get_future().wait();
        juce::AudioBuffer<float> buf(2, 256);
        juce::MidiBuffer midi(off);
        proc.processBlock(buf, midi);
        unlock.set_value();
        holder.join();
    }
    pumpPeak(proc, 2 * 44100 / 256);
    const float lockTail = pumpPeak(proc, 22050 / 256);
    std::cout << "    note-off while the board lock is busy: played peak " << lockPlayed << ", tail peak " << lockTail << "\n";
    CHECK(lockPlayed > 0.01f && lockTail < 1e-4f, "A note-off sent while the board lock is busy still releases the note");

    proc.reset();
    pumpPeak(proc, 40, on);
    {
        juce::AudioBuffer<float> empty(2, 0);
        juce::MidiBuffer midi(off);
        proc.processBlock(empty, midi);
    }
    pumpPeak(proc, 2 * 44100 / 256);
    const float emptyTail = pumpPeak(proc, 22050 / 256);
    std::cout << "    note-off in a zero-sample block: tail peak " << emptyTail << "\n";
    CHECK(emptyTail < 1e-4f, "A note-off in a zero-sample block still releases the note");

    proc.reset();
    pumpPeak(proc, 40, on);
    {
        juce::AudioBuffer<float> buf(2, 256);
        juce::MidiBuffer midi(off);
        proc.processBlockBypassed(buf, midi);
    }
    pumpPeak(proc, 2 * 44100 / 256);
    const float bypassTail = pumpPeak(proc, 22050 / 256);
    std::cout << "    note-off during a host bypass: tail peak " << bypassTail << "\n";
    CHECK(bypassTail < 1e-4f, "A note-off sent during a host bypass still releases the note");

    for (const int blockSize : { 64, 512, 4096, 8192 }) {
        proc.reset();
        juce::AudioBuffer<float> buf(2, blockSize);
        juce::MidiBuffer chord;
        for (int i = 0; i < 10; ++i) chord.addEvent(juce::MidiMessage::noteOn(1, 48 + 2 * i, juce::uint8(100)), 0);
        proc.processBlock(buf, chord);
        pumpPeak(proc, 20);
        juce::MidiBuffer dense;
        for (int t = 0; t < blockSize; t += 44) {
            const int v = (t / 44) % 100;
            dense.addEvent(juce::MidiMessage::channelPressureChange(1, v), t);
            dense.addEvent(juce::MidiMessage::aftertouchChange(1, 48, v), t);
            dense.addEvent(juce::MidiMessage::controllerEvent(1, 1, v), t);
            dense.addEvent(juce::MidiMessage::controllerEvent(1, 11, 100 - v), t);
            dense.addEvent(juce::MidiMessage::controllerEvent(1, 74, v), t);
            dense.addEvent(juce::MidiMessage::pitchWheel(1, 8192 + 40 * v), t);
            dense.addEvent(juce::MidiMessage::midiClock(), t);
            dense.addEvent(juce::MidiMessage(0xFE), t);
        }
        for (int i = 0; i < 10; ++i) dense.addEvent(juce::MidiMessage::noteOff(1, 48 + 2 * i), blockSize - 1);
        buf.clear();
        proc.processBlock(buf, dense);
        pumpPeak(proc, 3 * 44100 / 256);
        const float denseTail = pumpPeak(proc, 22050 / 256);
        std::cout << "    10-note chord off after a dense controller block of " << blockSize << ": tail peak " << denseTail << "\n";
        CHECK(denseTail < 1e-4f, "A chord off after a dense controller block releases every note");
    }

    // Smooth release tail across 10 ms windows with 6-voice AnalogUnisonEnsemble active
    {
        OpenNl3Processor relProc;
        relProc.setPlayConfigDetails(0, 2, 48000.0, 480);
        relProc.prepareToPlay(48000.0, 480);
        if (auto* uOn = relProc.apvts().getParameter("openam_unison_on"))
            uOn->setValueNotifyingHost(1.0f);
        if (auto* uVoices = relProc.apvts().getParameter("openam_unison_voices"))
            uVoices->setValueNotifyingHost(uVoices->convertTo0to1(6.0f));
        relProc.triggerInitSound(false);

        juce::AudioBuffer<float> win(2, 480);
        auto stepWin = [&](juce::MidiBuffer& midi, float* outPeak) {
            win.clear();
            relProc.processBlock(win, midi);
            midi.clear();
            if (outPeak != nullptr)
                *outPeak = std::max(*outPeak, win.getMagnitude(0, 480));
            const float rL = win.getRMSLevel(0, 0, 480);
            const float rR = win.getRMSLevel(1, 0, 480);
            return std::sqrt(0.5f * (rL * rL + rR * rR));
        };

        juce::MidiBuffer midi;
        std::vector<float> initSettle(30);
        std::generate(initSettle.begin(), initSettle.end(), [&] { return stepWin(midi, nullptr); });
        midi.addEvent(juce::MidiMessage::controllerEvent(1, 72, 58), 0);
        midi.addEvent(juce::MidiMessage::controllerEvent(1, 41, 58), 0);
        std::vector<float> ccSettle(5);
        std::generate(ccSettle.begin(), ccSettle.end(), [&] { return stepWin(midi, nullptr); });

        midi.addEvent(juce::MidiMessage::noteOn(1, 60, juce::uint8(100)), 0);
        std::vector<float> holdRms(50);
        std::generate(holdRms.begin(), holdRms.end(), [&] { return stepWin(midi, nullptr); });
        const float sustainRms = 0.25f * (holdRms[46] + holdRms[47] + holdRms[48] + holdRms[49]);

        midi.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
        std::vector<float> relRms(250);
        int winIdx = 0;
        float tailPeak = 0.0f;
        std::generate(relRms.begin(), relRms.end(), [&] {
            float* pkPtr = (winIdx >= 230) ? &tailPeak : nullptr;
            ++winIdx;
            return stepWin(midi, pkPtr);
        });

        auto toDb = [sustainRms](float rms) {
            return 20.0f * std::log10(std::max(rms, 1.0e-9f) / std::max(sustainRms, 1.0e-9f));
        };
        const int deepTailWins = static_cast<int>(std::count_if(relRms.begin(), relRms.end(), [&](float rms) {
            const float db = toDb(rms);
            return db >= -80.0f && db <= -55.0f;
        }));
        const bool hasCliff = std::adjacent_find(relRms.begin(), relRms.end(), [&](float prev, float next) {
            const float prevDb = toDb(prev);
            const float dropDb = prevDb - toDb(next);
            if (prevDb > -38.0f && next < 1.0e-4f) return true;
            return prevDb > -75.0f && dropDb > 12.0f;
        }) != relRms.end();
        CHECK(sustainRms > 0.015f && !hasCliff && deepTailWins >= 10 && tailPeak < 1.0e-4f,
              "Init Saw + 6v AnalogUnisonEnsemble release fades smoothly through -55..-80 dB to silence");
    }
}

void testHardwareCalibrationParity() {
    std::cout << "\n=== Hardware Calibration Parity (Linear MIDI Bend & 18-Voice Stack Learn) ===\n";
    OpenNl3Processor proc;
    proc.setPlayConfigDetails(0, 2, 44100.0, 256);
    proc.prepareToPlay(44100.0, 256);
    if (!proc.getUiState().hw.romLoaded) {
        std::cout << "[SKIP] ROM not loaded for hardware calibration parity check.\n";
        return;
    }

    proc.triggerInitSound(false);
    pumpAudio(proc, 25);

    // 1. External MIDI Pitch Bend +50% (12288) on A4 (69) must give linear +100 cents (~466.16 Hz), not +59.7c QSPI stick
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::controllerEvent(1, 30, 64), 0); // Osc1 Wave = Sine (wave 3)
    midi.addEvent(juce::MidiMessage::pitchWheel(1, 12288), 0);
    midi.addEvent(juce::MidiMessage::noteOn(1, 69, juce::uint8(100)), 16);
    juce::AudioBuffer<float> cap(2, 16384);
    cap.clear();
    proc.processBlock(cap, midi);
    midi.clear();

    const float* sig = cap.getReadPointer(0);
    int crossings = 0;
    int firstCross = -1;
    int lastCross = -1;
    int idx = 4096;
    while (idx < 15800) {
        if (sig[idx - 1] <= 0.0f && sig[idx] > 0.0f) {
            if (firstCross < 0) firstCross = idx;
            lastCross = idx;
            ++crossings;
        }
        ++idx;
    }
    const double estHz = (crossings > 2 && lastCross > firstCross)
        ? (44100.0 * static_cast<double>(crossings - 1) / static_cast<double>(lastCross - firstCross))
        : 0.0;
    double centsFrom440 = 0.0;
    if (estHz > 100.0)
        centsFrom440 = 1200.0 * std::log2(estHz / 440.0);
    std::cout << "  MIDI PitchBend +50% on A4: " << estHz << " Hz (" << centsFrom440 << " cents)\n";
    CHECK(std::abs(centsFrom440 - 100.0) < 6.0,
          "External MIDI Pitch Bend +50% produces linear +100 cents via UART without QSPI stick skew");

    midi.addEvent(juce::MidiMessage::noteOff(1, 69), 0);
    midi.addEvent(juce::MidiMessage::pitchWheel(1, 8192), 0);
    proc.processBlock(cap, midi);
    midi.clear();

    // 2. 261-byte SysEx setStateInformation with byte[38] = 18 triggers OS v1.20 18-voice Stack Learn across all 6 DSPs
    const auto tmpSyx = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("nl3_cal_init.syx");
    if (proc.exportSysexDump(tmpSyx)) {
        juce::MemoryBlock mb;
        if (tmpSyx.loadFileAsData(mb) && mb.getSize() == 261) {
            auto* raw = static_cast<uint8_t*>(mb.getData());
            raw[38] = 18u;
            proc.setStateInformation(raw, 261);
            midi.addEvent(juce::MidiMessage::noteOn(1, 60, juce::uint8(100)), 0);
            cap.clear();
            proc.processBlock(cap, midi);
            midi.clear();
            const auto ui = proc.getUiState();
            const int activeDsps = static_cast<int>(std::count_if(
                ui.hw.dspActivity.begin(), ui.hw.dspActivity.end(),
                [](float a) { return a > 0.001f; }));
            std::cout << "  18-Voice Stack Learn active DSP56362 chips: " << activeDsps << "/6\n";
            CHECK(ui.hw.isLedOn(nl3::hw::LED_CHORD_MEM) && activeDsps >= 5,
                  "261-byte SysEx byte[38]=18 activates OS v1.20 Chord/Stack across >=5 DSP56362 chips");
        }
        tmpSyx.deleteFile();
    }
}

struct ParamGestureSpy final : juce::AudioProcessorParameter::Listener {
    int begins = 0;
    int ends = 0;
    void parameterValueChanged(int, float) override {}
    void parameterGestureChanged(int, bool gestureIsStarting) override {
        if (gestureIsStarting) {
            ++begins;
            return;
        }
        ++ends;
    }
};

void testModWheelAndFrontPanelNavigator() {
    std::cout << "\n=== UI Mod Wheel QSPI Routing & Front-Panel Patch Navigator / Dial Sync ===\n";
    uint8_t flashRec[256]{};
    const auto* bank0Bytes = reinterpret_cast<const uint8_t*>(nl3presets::Alan_M_NL3_rev3_syx);
    CHECK(nl3::Nl3Board::encodeFlashProgramRecord(0, 0, bank0Bytes, flashRec)
              && flashRec[0] == 0x00u && flashRec[1] == 0x01u
              && flashRec[24] == 0x00u && flashRec[25] == 0xBFu
              && !nl3::Nl3Board::encodeFlashProgramRecord(8, 0, bank0Bytes, flashRec),
          "Nl3Board::encodeFlashProgramRecord packs 256-byte OS v1.20 Flash page and rejects out-of-range bank");

    OpenNl3Processor proc;
    proc.setPlayConfigDetails(0, 2, 48000.0, 256);
    proc.prepareToPlay(48000.0, 256);
    if (!proc.getUiState().hw.romLoaded) {
        std::cout << "[SKIP] ROM not loaded for Mod Wheel & Navigator hardware test.\n";
        return;
    }

    nl3ui::Nl3Panel panel(proc);
    panel.setBounds(0, 0, nl3ui::Nl3Panel::kLogicalW, nl3ui::Nl3Panel::kLogicalHBase);
    const auto leftMods = juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier);

    auto measureHfAndCollectMidi = [&](int numBlocks, bool& sawCc1Max, bool& sawAftertouch) {
        juce::AudioBuffer<float> buf(2, 256);
        double diffSq = 0.0;
        int totalSamples = 0;
        int blk = 0;
        while (blk < numBlocks) {
            buf.clear();
            juce::MidiBuffer midiOut;
            proc.processBlock(buf, midiOut);
            std::for_each(midiOut.begin(), midiOut.end(), [&](const auto& meta) {
                const auto msg = meta.getMessage();
                if (msg.isController() && msg.getControllerNumber() == 1 && msg.getControllerValue() >= 125)
                    sawCc1Max = true;
                if (msg.isChannelPressure())
                    sawAftertouch = true;
            });
            if (blk >= numBlocks / 2) {
                const float* ch0 = buf.getReadPointer(0);
                int s = 1;
                while (s < 256) {
                    const double d = static_cast<double>(ch0[s]) - static_cast<double>(ch0[s - 1]);
                    diffSq += d * d;
                    ++totalSamples;
                    ++s;
                }
            }
            ++blk;
        }
        if (totalSamples <= 0) return 0.0;
        return std::sqrt(diffSq / static_cast<double>(totalSamples));
    };

    // 1. Dragging the UI Stone Mod Wheel drives QSPI slot 7 (CC 1 + BA Andy Moor Wheel Morph), not Aftertouch
    ParamGestureSpy modSpy;
    auto* modParam = proc.apvts().getParameter("modWheel");
    if (modParam != nullptr) modParam->addListener(&modSpy);

    juce::MidiBuffer noteMidi;
    noteMidi.addEvent(juce::MidiMessage::noteOn(1, 36, juce::uint8(100)), 0);
    juce::AudioBuffer<float> warmBuf(2, 256);
    warmBuf.clear();
    proc.processBlock(warmBuf, noteMidi);

    bool sawCc1 = false;
    bool sawAt = false;
    const double hfWheelDown = measureHfAndCollectMidi(24, sawCc1, sawAt);

    const juce::Point<float> modBottomPos{ 202.0f, 905.0f };
    const juce::Point<float> modTopPos{ 202.0f, 811.0f };
    panel.mouseDown(makeMouseEvent(panel, modBottomPos, leftMods));
    panel.mouseDrag(makeMouseEvent(panel, modTopPos, leftMods));
    panel.mouseUp(makeMouseEvent(panel, modTopPos, leftMods));

    sawCc1 = false;
    sawAt = false;
    const double hfWheelUp = measureHfAndCollectMidi(24, sawCc1, sawAt);

    panel.mouseDown(makeMouseEvent(panel, modBottomPos, leftMods));
    panel.mouseUp(makeMouseEvent(panel, modBottomPos, leftMods));
    bool dummyCc1 = false;
    bool dummyAt = false;
    const double hfWheelReturned = measureHfAndCollectMidi(24, dummyCc1, dummyAt);

    if (modParam != nullptr) modParam->removeListener(&modSpy);

    noteMidi.clear();
    noteMidi.addEvent(juce::MidiMessage::noteOff(1, 36), 0);
    warmBuf.clear();
    proc.processBlock(warmBuf, noteMidi);

    CHECK(modSpy.begins == 2 && modSpy.ends == 2,
          "Nl3Panel Stone Mod Wheel drag pairs beginChangeGesture / endChangeGesture 1:1");
    CHECK(sawCc1 && !sawAt,
          "Nl3Panel Stone Mod Wheel drag emits CC 1 = 127 on MIDI Out without spurious Channel Aftertouch");
    CHECK(hfWheelDown > 1e-4 && hfWheelUp > hfWheelDown * 3.0 && hfWheelReturned < hfWheelDown * 1.35,
          "Nl3Panel Stone Mod Wheel drag opens and closes BA Andy Moor DSP56362 filter morph (>3x HF)");

    // 2. Front-panel 4-way Navigator (<, >, ^, v) and Master Dial load real programs from Flash & sync wrapper
    auto clickHwButton = [&](int hwBtnId) {
        const auto rect = panel.buttonBoundsForHwId(hwBtnId);
        const auto center = rect.getCentre();
        panel.mouseDown(makeMouseEvent(panel, center, leftMods));
        pumpAudio(proc, 8);
        panel.mouseUp(makeMouseEvent(panel, center, leftMods));
        pumpAudio(proc, 68);
    };

    clickHwButton(nl3::hw::BTN_NAV_RIGHT);
    const auto stNavRight = proc.getUiState();
    const juce::String lcdAfterRight(stNavRight.hw.lcdRow1);
    CHECK(!lcdAfterRight.containsIgnoreCase("Empty")
              && lcdAfterRight.contains("Anjunadeep 1")
              && proc.getCurrentProgram() == 1
              && proc.getProgramName(proc.getCurrentProgram()) == "BA Anjunadeep 1",
          "Front-panel Navigator '>' advances 1:1 -> 1:2 'BA Anjunadeep 1' and syncs wrapper program");

    // Master Dial mouse-wheel +1 CW -> 1:3 'BA Anjunadeep 2', then -1 CCW -> 1:2 'BA Anjunadeep 1'
    juce::MouseWheelDetails wheelUp{};
    wheelUp.deltaY = 0.25f;
    panel.mouseWheelMove(makeMouseEvent(panel, { 1142.0f, 215.0f }), wheelUp);
    pumpAudio(proc, 68);
    const auto stDialCw = proc.getUiState();
    CHECK(juce::String(stDialCw.hw.lcdRow1).contains("Anjunadeep 2")
              && proc.getCurrentProgram() == 2
              && proc.getProgramName(proc.getCurrentProgram()) == "BA Anjunadeep 2",
          "Master Program Dial CW scroll advances 1:2 -> 1:3 'BA Anjunadeep 2' and syncs wrapper");

    juce::MouseWheelDetails wheelDown{};
    wheelDown.deltaY = -0.25f;
    panel.mouseWheelMove(makeMouseEvent(panel, { 1142.0f, 215.0f }), wheelDown);
    pumpAudio(proc, 68);
    CHECK(juce::String(proc.getUiState().hw.lcdRow1).contains("Anjunadeep 1")
              && proc.getCurrentProgram() == 1,
          "Master Program Dial CCW scroll steps 1:3 -> 1:2 'BA Anjunadeep 1' in 1:1 parity");

    // Navigator '^' switches Bank 1 -> Bank 2 ('Alan M: NL2 for NL3') and syncs wrapper bank/program
    clickHwButton(nl3::hw::BTN_NAV_UP);
    const auto stBank2 = proc.getUiState();
    CHECK(juce::String(stBank2.hw.lcdRow0).startsWith("2:")
              && juce::String(stBank2.hw.lcdRow1).contains("BA Bass")
              && proc.getProgramName(proc.getCurrentProgram()).startsWith("BA Bass"),
          "Front-panel Navigator '^' switches to Bank 2 ('Alan M: NL2 for NL3') and syncs wrapper");

    // Navigator 'v' returns Bank 2 -> Bank 1, then wrapper setCurrentProgram(5) syncs hardware LCD pointer to 1:6
    clickHwButton(nl3::hw::BTN_NAV_DOWN);
    proc.setCurrentProgram(5);
    pumpAudio(proc, 24);
    CHECK(juce::String(proc.getUiState().hw.lcdRow0).startsWith("1:6")
              && juce::String(proc.getUiState().hw.lcdRow1).contains("BA DysonX"),
          "Wrapper setCurrentProgram(5) moves hardware LCD pointer to 1:6 'BA DysonX'");

    clickHwButton(nl3::hw::BTN_NAV_RIGHT);
    CHECK(juce::String(proc.getUiState().hw.lcdRow0).startsWith("1:7")
              && proc.getCurrentProgram() == 6
              && proc.getProgramName(proc.getCurrentProgram()) == "BA Eat Bass",
          "Front-panel Navigator '>' continues from wrapper-selected 1:6 -> 1:7 'BA Eat Bass'");

    // 3. Restoring a v1.5.0 state blob whose userFlashGz was all 0xFF preserves populated Flash for Navigator
    juce::MemoryBlock curState;
    proc.setCurrentProgram(0);
    pumpAudio(proc, 24);
    proc.getStateInformation(curState);
    auto v150Tree = juce::ValueTree::readFromData(curState.getData(), curState.getSize());
    juce::MemoryOutputStream emptyFlashGz;
    {
        std::vector<uint8_t> erased(nl3::Nl3Board::kFlashSize - 0x50000u, 0xFFu);
        juce::GZIPCompressorOutputStream gz(emptyFlashGz, 5);
        gz.write(erased.data(), erased.size());
    }
    v150Tree.setProperty("userFlashGz", juce::var(emptyFlashGz.getData(), emptyFlashGz.getDataSize()), nullptr);
    juce::MemoryBlock v150Blob;
    {
        juce::MemoryOutputStream mos(v150Blob, false);
        v150Tree.writeToStream(mos);
    }
    proc.setStateInformation(v150Blob.getData(), static_cast<int>(v150Blob.getSize()));
    pumpAudio(proc, 16);
    clickHwButton(nl3::hw::BTN_NAV_RIGHT);
    CHECK(juce::String(proc.getUiState().hw.lcdRow1).contains("Anjunadeep 1")
              && proc.getCurrentProgram() == 1,
          "Restoring legacy v1.5.0 all-0xFF userFlashGz preserves populated Flash for front-panel Navigator");
}

} // namespace

int main() {
#if JUCE_LINUX
    juce::JUCEApplicationBase::createInstance = []() -> juce::JUCEApplicationBase* { return nullptr; };
#endif
    juce::ScopedJuceInitialiser_GUI gui;
    testBundledPresetBanks();
    testAuxLookaheadAlignmentAndMidiClock();
    testStuckNotes();
    testHoverRepaintGating();
    testMidDragDestructorAndSecondaryClickSafety();
    testEditorQwertyLifecycleAndAspect();
    testUiBashRegressions();
    testHardwareCalibrationParity();
    testModWheelAndFrontPanelNavigator();

    std::cout << "\n=== UI Summary: " << (gFailures == 0 ? "ALL PASSED" : "FAILED")
              << " (" << gFailures << " failure(s)) ===\n";
    return gFailures == 0 ? 0 : 1;
}
