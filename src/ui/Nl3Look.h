#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include <array>
#include <cstdint>

namespace nl3ui {

enum class Face {
    Michroma,
    ArchivoSemi,
    ArchivoCond,
    JostMed,
    JostSemi,
    Mono
};

enum class LedColor {
    Red,
    Green,
    Amber
};

enum class RingColorMode {
    AllRed,
    ZeroGreen,
    CenterGreen
};

enum class ButtonStyle {
    Standard,
    StoreRed,
    ShiftGrey,
    Slot
};

struct Palette {
    // Measured Clavia Nord Lead 3 physical surface palette (RAL 3020 red, slate Lexan, steel grey, ochre gold)
    static constexpr uint32_t kNordRedHi     = 0xFFD62A36u;
    static constexpr uint32_t kNordRedMid    = 0xFFC61E2Bu;
    static constexpr uint32_t kNordRedLo     = 0xFF9C141Fu;
    static constexpr uint32_t kNordRedEdge   = 0xFF6B0B13u;

    static constexpr uint32_t kSlateHi       = 0xFF333D4Cu;
    static constexpr uint32_t kSlateMid      = 0xFF2C3542u;
    static constexpr uint32_t kSlateDeep     = 0xFF1F2630u;
    static constexpr uint32_t kSlateBorder   = 0xFF141920u;

    static constexpr uint32_t kModuleGreyHi  = 0xFF7B8897u;
    static constexpr uint32_t kModuleGreyMid = 0xFF717D8Bu;
    static constexpr uint32_t kModuleGreyLo  = 0xFF636F7Du;

    static constexpr uint32_t kAmber         = 0xFFE2A34Cu;
    static constexpr uint32_t kAmberDark     = 0xFFB87E32u;

    static constexpr uint32_t kTopBarHi      = 0xFF1C1E24u;
    static constexpr uint32_t kTopBarLo      = 0xFF111216u;
    static constexpr uint32_t kTopBarBorder  = 0xFF2B2E38u;

    static constexpr uint32_t kInkWhite      = 0xFFF4F6F8u;
    static constexpr uint32_t kInkMuted      = 0xFFD2DAE3u;
    static constexpr uint32_t kInkShiftGrey  = 0xFF1B2638u;
    static constexpr uint32_t kInkShiftSlate = 0xFF96AFC7u;
    static constexpr uint32_t kPillDark      = 0xFF232A34u;

    static constexpr uint32_t kLedRedCore    = 0xFFFF2436u;
    static constexpr uint32_t kLedRedHot     = 0xFFFFA8AEu;
    static constexpr uint32_t kLedRedHalo    = 0xFFE61424u;
    static constexpr uint32_t kLedRedOff     = 0xFF492226u;

    static constexpr uint32_t kLedGrnCore    = 0xFFB8EB36u;
    static constexpr uint32_t kLedGrnHot     = 0xFFF2FFBCu;
    static constexpr uint32_t kLedGrnHalo    = 0xFF7EC41Au;
    static constexpr uint32_t kLedGrnOff     = 0xFF3E4434u;

    static constexpr uint32_t kLedAmbCore    = 0xFFFFB62Eu;
    static constexpr uint32_t kLedAmbHot     = 0xFFFFE6A8u;
    static constexpr uint32_t kLedAmbHalo    = 0xFFE87E10u;

    static constexpr uint32_t kLcdGlassHi    = 0xFF9DC248u;
    static constexpr uint32_t kLcdGlassLo    = 0xFF7FA430u;
    static constexpr uint32_t kLcdPixelOn    = 0xFF172512u;
    static constexpr uint32_t kLcdPixelOff   = 0xFF7DA232u;
};

juce::Font makeFont(Face face, float heightPx, float tracking = 0.0f);

// Return 5x8 HD44780 dot-matrix glyph (8 rows, bits 4..0 = cols 0..4)
std::array<uint8_t, 8> getHd44780Glyph(uint8_t ch, const std::array<uint8_t, 64>& cgram);

enum class BloomTint { Red, Green, Amber, Lcd };

// Convolved point-spread bloom, blitted over LEDs, the LCD, and the pitch window.
void paintLedBloom(juce::Graphics& g, float cx, float cy, float diameter, BloomTint tint, float alpha = 1.0f);
// Top-left satin, edge falloff, and an optional powder-coat brush.
void shadeSurface(juce::Graphics& g, juce::Rectangle<float> bounds, bool powderBrush = false);
void paintCapCatchlight(juce::Graphics& g, float cx, float cy, float radius);

// Structural surfaces & hardware framing
void drawPowderCoatedRed(juce::Graphics& g, juce::Rectangle<float> bounds);
void drawWoodEndCheek(juce::Graphics& g, juce::Rectangle<float> bounds, bool isLeft);
void drawChassisScrew(juce::Graphics& g, float cx, float cy, float radius);
void drawModuleFrame(juce::Graphics& g, juce::Rectangle<float> bounds,
                     const juce::String& title, float tabWidth, bool fillGrey = true);
void drawAmberSubBar(juce::Graphics& g, juce::Rectangle<float> bounds, const juce::String& title);
void drawDarkPill(juce::Graphics& g, juce::Rectangle<float> bounds, const juce::String& text);

// Hardware indicators & controls
void drawLedDot(juce::Graphics& g, float cx, float cy, float radius, bool isOn, LedColor color = LedColor::Red);
void drawEncoderWithLedRing(juce::Graphics& g, float cx, float cy,
                            float capRadius, float ringRadius,
                            uint16_t mask15, RingColorMode colorMode,
                            float visualAngle, bool hovered, bool dragging);
void drawTriLedWindow2x3(juce::Graphics& g, juce::Point<float> center, int activeIndex);
void drawMasterDial(juce::Graphics& g, float cx, float cy, float radius,
                    float visualAngle, bool hovered, bool dragging);
void drawAnalogPot(juce::Graphics& g, float cx, float cy, float radius,
                   float norm0To1, bool hovered, bool dragging, bool masterWedgeArc = false);
void drawTactButton(juce::Graphics& g, juce::Rectangle<float> bounds,
                    const juce::String& label, const juce::String& shiftSubLabel,
                    bool pressed, bool hovered, bool latched,
                    bool hasLed, bool ledOn, LedColor ledColor,
                    ButtonStyle style, bool onDarkSlate = false);

// Vector silkscreen icons & radial scale marks
void drawEncoderScale(juce::Graphics& g, juce::Point<float> center, float radius,
                      const std::initializer_list<std::pair<float, const char*>>& marks);
void drawLfoWaveIcons(juce::Graphics& g, juce::Point<float> winCenter);
void drawOscWaveIcons(juce::Graphics& g, juce::Point<float> winCenter);
void drawMultiFilterIcons(juce::Graphics& g, juce::Point<float> winCenter);
void drawExpCurveIcon(juce::Graphics& g, juce::Point<float> center);
void drawAdsrIcon(juce::Graphics& g, juce::Point<float> center, bool inverted = false);
void drawFilterCutoffIcon(juce::Graphics& g, juce::Point<float> center);
void drawFilterResIcon(juce::Graphics& g, juce::Point<float> center);
void drawNoiseFilterIcons(juce::Graphics& g, juce::Point<float> knobCenter, float radius);
void drawVibratoIcon(juce::Graphics& g, juce::Point<float> center);

// Displays & authentic left-cheek performance controllers
void drawSevenSegDigit(juce::Graphics& g, juce::Rectangle<float> bounds, uint8_t rawActiveLow);
void drawHd44780Lcd(juce::Graphics& g, juce::Rectangle<float> outerBezelBounds,
                    const std::array<uint8_t, 16>& raw0,
                    const std::array<uint8_t, 16>& raw1,
                    const std::array<uint8_t, 64>& cgram,
                    bool romLoaded);
void drawWoodenPitchStick(juce::Graphics& g, juce::Rectangle<float> bounds, float normMinus1To1, bool dragging);
void drawStoneModWheel(juce::Graphics& g, juce::Rectangle<float> bounds, float norm0To1, bool dragging);

// Telemetry meters & oscilloscope
void drawSegmentedMeter(juce::Graphics& g, juce::Rectangle<float> bounds, float level0To1, int numSegments = 16);
void drawOscilloscope(juce::Graphics& g, juce::Rectangle<float> bounds,
                      const std::array<float, 256>& scopeL,
                      const std::array<float, 256>& scopeR,
                      float gainScale = 3.8f);

} // namespace nl3ui
