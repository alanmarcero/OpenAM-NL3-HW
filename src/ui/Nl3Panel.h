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
    static constexpr int kLogicalW      = 1600;
    static constexpr int kLogicalHBase  = 960;
    static constexpr int kLogicalHInsp  = 1096;
    static constexpr int kBtnUnisonEnsOn    = -10;
    static constexpr int kBtnUnisonEnsModel = -11;

    explicit Nl3Panel(OpenNl3Processor& processor);
    ~Nl3Panel() override;

    void setInspectorVisible(bool show);
    bool isInspectorVisible() const { return showInspector_; }
    int  desiredLogicalHeight() const { return showInspector_ ? kLogicalHInsp : kLogicalHBase; }
    std::function<void()> onLayoutChanged;
    std::function<void(const juce::String&, const juce::String&, int, bool, bool, const juce::String&)> onHoverInfo;
    void setScrollWheelEnabled(bool enabled) noexcept { scrollWheelEnabled_ = enabled; }
    void setInjectedState(const OpenNl3Processor::UiState& s) {
        injectedState_ = true;
        state_ = s;
        repaint();
    }

    void refreshState();
    bool releaseActiveDrag(bool deferShiftRelease);
    juce::Rectangle<float> pitchStickBounds() const noexcept { return pitchStickRect_; }
    juce::Rectangle<float> keybedBounds() const noexcept { return keybedRect_; }

    // Exposed for headless layout verification
    size_t encoderCount() const { return encoders_.size(); }
    size_t buttonCount() const { return buttons_.size(); }
    size_t triWindowCount() const { return triWindows_.size(); }
    juce::Rectangle<float> buttonBoundsForHwId(int hwBtnId) const noexcept {
        for (const auto& b : buttons_)
            if (b.hwBtnId == hwBtnId) return b.bounds;
        return {};
    }
    juce::Point<float> encoderCenterForHwId(int hwEncId) const noexcept {
        for (const auto& enc : encoders_)
            if (enc.hwEncId == hwEncId) return enc.center;
        return {};
    }

    void paint(juce::Graphics& g) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent& e) override;
    void mouseDoubleClick(const juce::MouseEvent& e) override;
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
        RingColorMode colorMode = RingColorMode::AllRed;
        juce::Point<float> center;
        float visualAngle = 0.0f;
        int lastDir = 0;
        const char* paramId = nullptr;
    };

    struct PotCtrl {
        juce::String label;
        int potId = 0; // 0=Master, 1=ArpRate, 2=GlideRate, 3=UnisonAmt
        float radius = 16.5f;
        bool masterWedgeArc = false;
        juce::Point<float> center;
    };

    struct ButtonCtrl {
        juce::String label;
        juce::String shiftSub;
        int hwBtnId = 0;
        uint16_t ledId = 0xFFFFu;
        LedColor ledColor = LedColor::Red;
        ButtonStyle style = ButtonStyle::Standard;
        bool onDarkSlate = false;
        bool latchable = false;
        bool isMorphBtn = false;
        juce::Rectangle<float> bounds;
    };

    struct TriLedWindowCtrl {
        uint16_t groupBase = 0;
        juce::Point<float> center;
    };

    struct StatusLedCtrl {
        uint16_t ledId = 0;
        float x = 0.0f;
        float y = 0.0f;
        float radius = 2.8f;
        LedColor color = LedColor::Red;
        int morphBtnId = -1;
    };

    struct UtilBtn {
        juce::String label;
        int id = 0;
        juce::Rectangle<float> bounds;
    };

    OpenNl3Processor& processor_;
    OpenNl3Processor::UiState state_;

    std::vector<EncoderCtrl> encoders_;
    std::vector<PotCtrl> pots_;
    std::vector<ButtonCtrl> buttons_;
    std::vector<TriLedWindowCtrl> triWindows_;
    std::vector<StatusLedCtrl> statusLeds_;
    std::vector<UtilBtn> utilBtns_;
    std::unique_ptr<juce::FileChooser> fileChooser_;

    juce::Rectangle<float> topBarRect_;
    juce::Rectangle<float> topScopeRect_;
    juce::Rectangle<float> topMeterLRect_;
    juce::Rectangle<float> topMeterRRect_;
    juce::Rectangle<float> lcdBezelRect_;
    juce::Rectangle<float> sevenSegRect_;
    juce::Point<float>     dialCenter_;
    float                  dialAngle_ = -0.8f;
    bool                   hasPaintedInitialState_ = false;
    juce::Rectangle<float> modWheelRect_;
    juce::Rectangle<float> pitchStickRect_;
    juce::Rectangle<float> keybedRect_;
    juce::Rectangle<float> inspectorRect_;

    juce::Image staticBg_;
    float staticBgScale_ = 0.0f;
    bool staticBgDirty_ = true;

    struct HoverState {
        int  enc  = -1;
        int  pot  = -1;
        int  btn  = -1;
        int  util = -1;
        bool dial = false;

        bool operator==(const HoverState& o) const {
            return enc == o.enc && pot == o.pot && btn == o.btn && util == o.util && dial == o.dial;
        }
        bool operator!=(const HoverState& o) const { return !(*this == o); }
    };

    enum class DragKind { None, Encoder, Dial, Pot, PitchStick, ModWheel, Keybed, Button };
    DragKind dragKind_ = DragKind::None;
    int   dragIndex_   = -1;
    float dragLastY_   = 0.0f;
    float dragLastX_   = 0.0f;
    float dragAccum_   = 0.0f;
    HoverState hover_;
    int   activeNote_  = -1;
    bool  dragHoverFile_ = false;
    bool  showInspector_ = false;
    bool  shiftLatched_  = false;
    int   latchedMorphBtnId_ = -1;
    bool  scrollWheelEnabled_ = true;
    bool  injectedState_ = false;
    uint64_t lastUnisonUiHash_ = 0;
    juce::String activeGestureParamId_;

    void buildLayout();
    void ensureStaticBackground(float physicalScale);
    void timerCallback() override;
    void openRomPicker();
    void openSysexPicker();
    HoverState hitTestHover(juce::Point<float> pos) const;
    void releaseLatchedMorph();
    void releaseLatchedShift(bool deferAfterCombo = false);
    int  hitTestKeybed(juce::Point<float> pos) const;
    int  velocityForKeyPos(int midiNote, juce::Point<float> pos) const;
    float getPotValue(int potId) const;
    void setPotValue(int potId, float v);
    void showUnisonModelMenu();

    void paintStaticFaceplate(juce::Graphics& g);
    void paintTopBar(juce::Graphics& g);
    void paintDynamicDisplaysAndBrandLeds(juce::Graphics& g);
    void paintPitchAndMod(juce::Graphics& g);
    void paintKeybed(juce::Graphics& g);
    void paintInspector(juce::Graphics& g);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Nl3Panel)
};

} // namespace nl3ui
