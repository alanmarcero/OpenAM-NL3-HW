#include "PluginEditor.h"

namespace {
// Musical QWERTY typing keyboard (Z..M = C3..B3, Q..U = C4..B4)
struct KeyMapEntry { int keyCode; int midiNote; };
static constexpr KeyMapEntry kQwertyMap[] = {
    { 'Z', 48 }, { 'S', 49 }, { 'X', 50 }, { 'D', 51 }, { 'C', 52 },
    { 'V', 53 }, { 'G', 54 }, { 'B', 55 }, { 'H', 56 }, { 'N', 57 },
    { 'J', 58 }, { 'M', 59 },
    { 'Q', 60 }, { '2', 61 }, { 'W', 62 }, { '3', 63 }, { 'E', 64 },
    { 'R', 65 }, { '5', 66 }, { 'T', 67 }, { '6', 68 }, { 'Y', 69 },
    { '7', 70 }, { 'U', 71 }, { 'I', 72 }
};
} // namespace

OpenNl3Editor::OpenNl3Editor(OpenNl3Processor& processor)
    : AudioProcessorEditor(&processor), processor_(processor), panel_(processor) {
    addAndMakeVisible(panel_);
    setWantsKeyboardFocus(true);

    panel_.onLayoutChanged = [this]() {
        updateWindowAspect();
    };

    setResizable(true, true);
    updateWindowAspect();
}

void OpenNl3Editor::updateWindowAspect() {
    const int logW = nl3ui::Nl3Panel::kLogicalW;
    const int logH = panel_.desiredLogicalHeight();
    // Open at ergonomic 0.80x VSTi scale (1280x768) while preserving user scale across Inspector toggles
    getConstrainer()->setFixedAspectRatio(double(logW) / double(logH));
    setResizeLimits(logW * 55 / 100, logH * 55 / 100, logW * 150 / 100, logH * 150 / 100);

    const float scale = (getWidth() > 200) ? (float(getWidth()) / float(logW)) : 0.80f;
    const int newW = juce::roundToInt(float(logW) * scale);
    const int newH = juce::roundToInt(float(logH) * scale);
    setSize(newW, newH);
}

void OpenNl3Editor::paint(juce::Graphics& g) {
    g.fillAll(juce::Colour(0xFF101013u));
}

void OpenNl3Editor::resized() {
    const int logW = nl3ui::Nl3Panel::kLogicalW;
    const int logH = panel_.desiredLogicalHeight();
    panel_.setBounds(0, 0, logW, logH);
    const float sx = float(getWidth()) / float(logW);
    const float sy = float(getHeight()) / float(logH);
    panel_.setTransform(juce::AffineTransform::scale(sx, sy));
    if (resizableCorner != nullptr) {
        resizableCorner->setBounds(getWidth() - 10, getHeight() - 10, 10, 10);
        resizableCorner->setAlpha(0.35f);
    }
}

bool OpenNl3Editor::keyPressed(const juce::KeyPress& key) {
    if (key == juce::KeyPress::escapeKey) {
        processor_.sendAllNotesOff();
        return true;
    }
    return false;
}

bool OpenNl3Editor::keyStateChanged(bool /*isKeyDown*/) {
    bool handled = false;
    for (const auto& entry : kQwertyMap) {
        bool down = juce::KeyPress::isKeyCurrentlyDown(entry.keyCode);
        if (down != qwertyHeld_[size_t(entry.midiNote)]) {
            qwertyHeld_[size_t(entry.midiNote)] = down;
            processor_.sendVirtualNote(entry.midiNote, down, 102);
            handled = true;
        }
    }
    return handled;
}
