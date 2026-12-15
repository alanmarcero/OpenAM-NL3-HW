#pragma once

#include "PluginProcessor.h"
#include "ui/Nl3Look.h"

#include <juce_gui_basics/juce_gui_basics.h>
#include <array>
#include <functional>
#include <memory>
#include <vector>

namespace nl3ui {

class Nl3Panel : public juce::Component,
                 public juce::FileDragAndDropTarget,
                 private juce::Timer {
public:
    static constexpr int kLogicalW      = 1440;
    static constexpr int kLogicalHBase  = 780;
    static constexpr int kLogicalHInsp  = 910;

    explicit Nl3Panel(OpenNl3Processor& processor);
    ~Nl3Panel() override;

    void setInspectorVisible(bool show);
    bool isInspectorVisible() const { return showInspector_; }
    int  desiredLogicalHeight() const { return showInspector_ ? kLogicalHInsp : kLogicalHBase; }
    std::function<void()> onLayoutChanged;

    void refreshState();

    void paint(juce::Graphics& g) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent& e) override;
    void mouseDrag(const juce::MouseEvent& e) override;
    void mouseUp(const juce::MouseEvent& e) override;
    void mouseMove(const juce::MouseEvent& e) override;
    void mouseExit(const juce::MouseEvent& e) override;
    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override;

    // FileDragAndDropTarget (drag-and-drop ROM .zip/.exe or .syx banks)
    bool isInterestedInFileDrag(const juce::StringArray& files) override;
    void fileDragEnter(const juce::StringArray& files, int x, int y) override;
    void fileDragExit(const juce::StringArray& files) override;
    void filesDropped(const juce::StringArray& files, int x, int y) override;

private:
    struct EncoderCtrl {
        juce::String label;
        int hwEncId = 0;
        uint16_t ringBase = 0;
        juce::Point<float> center;
        float visualAngle = 0.0f;
    };

    struct PotCtrl {
        juce::String label;
        int potId = 0; // 0=Master, 1=ArpRate, 2=GlideRate, 3=UnisonAmt
        juce::Point<float> center;
    };

    struct ButtonCtrl {
        juce::String label;
        juce::String shiftSub;
        int hwBtnId = 0;
        uint16_t ledId = 0xFFFFu;
        juce::Rectangle<float> bounds;
        bool isSlot = false;
        bool isShift = false;
    };

    struct LedGroup {
        uint16_t groupBase = 0;
        int count = 6;
        bool horizontal = false;
        std::array<const char*, 6> labels{};
        juce::Point<float> origin;
        float step = 14.0f;
    };

    OpenNl3Processor& processor_;
    OpenNl3Processor::UiState state_;

    std::vector<EncoderCtrl> encoders_;
    std::vector<PotCtrl> pots_;
    std::vector<ButtonCtrl> buttons_;
    std::vector<LedGroup> ledGroups_;

    juce::Rectangle<float> topBarRect_;
    juce::Rectangle<float> displayWindowRect_;
    juce::Rectangle<float> lcdRect_;
    juce::Rectangle<float> sevenSegRect_;
    juce::Point<float>     dialCenter_;
    float                  dialAngle_ = -0.8f;
    juce::Rectangle<float> pitchStickRect_;
    juce::Rectangle<float> modWheelRect_;
    juce::Rectangle<float> faceMonitorRect_;
    juce::Rectangle<float> keybedRect_;
    juce::Rectangle<float> inspectorRect_;

    struct UtilBtn {
        juce::String label;
        int id = 0;
        juce::Rectangle<float> bounds;
    };
    std::vector<UtilBtn> utilBtns_;
    std::unique_ptr<juce::FileChooser> fileChooser_;

    enum class DragKind { None, Encoder, Dial, Pot, PitchStick, ModWheel, Keybed, Button };
    DragKind dragKind_ = DragKind::None;
    int   dragIndex_   = -1;
    float dragLastY_   = 0.0f;
    float dragLastX_   = 0.0f;
    float dragAccum_   = 0.0f;
    int   hoveredEnc_  = -1;
    int   hoveredPot_  = -1;
    int   hoveredBtn_  = -1;
    int   hoveredUtil_ = -1;
    bool  hoveredDial_ = false;
    int   activeNote_  = -1;
    bool  dragHoverFile_ = false;
    bool  showInspector_ = false;

    void buildLayout();
    void timerCallback() override;
    void openRomPicker();
    void openSysexPicker();
    int  hitTestKeybed(juce::Point<float> pos) const;
    float getPotValue(int potId) const;
    void setPotValue(int potId, float v);

    void paintTopBar(juce::Graphics& g);
    void paintChassisAndSections(juce::Graphics& g);
    void paintFaceplateBrandAndMonitor(juce::Graphics& g);
    void paintPitchAndMod(juce::Graphics& g);
    void paintKeybed(juce::Graphics& g);
    void paintInspector(juce::Graphics& g);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Nl3Panel)
};

} // namespace nl3ui
