#pragma once

#include "PluginProcessor.h"
#include "ui/Nl3Panel.h"

#include <juce_audio_processors/juce_audio_processors.h>

class OpenNl3Editor : public juce::AudioProcessorEditor {
public:
    explicit OpenNl3Editor(OpenNl3Processor& processor);
    ~OpenNl3Editor() override = default;

    nl3ui::Nl3Panel& panel() { return panel_; }

    void paint(juce::Graphics& g) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress& key) override;
    bool keyStateChanged(bool isKeyDown) override;

private:
    OpenNl3Processor& processor_;
    nl3ui::Nl3Panel panel_;
    std::array<bool, 128> qwertyHeld_{};

    void updateWindowAspect();

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(OpenNl3Editor)
};
