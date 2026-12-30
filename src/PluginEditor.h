#pragma once

#include "PluginProcessor.h"
#include "suite/ExtendedSettingsDialog.h"
#include "suite/PatchBrowserComponent.h"
#include "suite/SuiteToolbar.h"
#include "ui/Nl3Panel.h"

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <functional>
#include <memory>

class OpenNl3Editor : public juce::AudioProcessorEditor,
                      public juce::FileDragAndDropTarget,
                      private juce::Timer {
public:
    explicit OpenNl3Editor(OpenNl3Processor& processor);
    ~OpenNl3Editor() override;

    nl3ui::Nl3Panel& panel() { return panel_; }
    void setBrowserOverlayVisible(bool show);
    void setSettingsOverlayVisible(bool show);

    void paint(juce::Graphics& g) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress& key) override;
    bool keyStateChanged(bool isKeyDown) override;
    void focusLost(FocusChangeType cause) override;

    bool isInterestedInFileDrag(const juce::StringArray& files) override;
    void filesDropped(const juce::StringArray& files, int x, int y) override;

    // Testable QWERTY keybed state sync and release helpers
    bool syncQwertyKeys(const std::function<bool(int)>& isKeyDown);
    void releaseAllQwertyNotes();

private:
    static constexpr int kToolbarH = 28;
    static constexpr int kHoverH = 20;

    void timerCallback() override;
    void updateWindowAspect();
    void applyUiPreferences(const suite::ExtendedSettings& s);
    void stopBrowserAudition();
    bool isQwertyOrShortcutBlocked() const noexcept;
    void togglePatchBrowserOverlay();
    void toggleExtendedSettingsOverlay();

    OpenNl3Processor& processor_;
    nl3ui::Nl3Panel panel_;
    std::unique_ptr<suite::SuiteToolbar> suiteToolbar_;
    suite::HoverInfoBar hoverBar_;
    std::unique_ptr<suite::PatchBrowserComponent> patchBrowser_;
    std::unique_ptr<suite::ExtendedSettingsDialog> settingsDialog_;
    std::unique_ptr<juce::FileChooser> fileChooser_;
    juce::TooltipWindow tooltipWindow_{ this, 550 };
    suite::UiTheme uiTheme_ = suite::UiTheme::Original;
    bool qwertyEnabled_ = false;
    bool showHoverBar_ = true;
    bool wasLearningHover_ = false;
    bool auditionActive_ = false;
    uint64_t auditionGen_ = 0;
    std::array<bool, 128> qwertyHeld_{};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(OpenNl3Editor)
};
