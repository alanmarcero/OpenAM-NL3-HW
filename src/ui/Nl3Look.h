#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include <array>
#include <cstdint>

namespace nl3ui {

struct Palette {
    // Authentic Clavia Nord Lead 3 Anodized Crimson Aluminum & Studio Charcoal Palette
    static constexpr uint32_t kNordRedTop     = 0xFFCC2028u;
    static constexpr uint32_t kNordRedMid     = 0xFFB01820u;
    static constexpr uint32_t kNordRedBot     = 0xFF881117u;
    static constexpr uint32_t kNordRedRecess  = 0xFF6B0C11u;

    static constexpr uint32_t kCheekDark      = 0xFF151518u;
    static constexpr uint32_t kCheekMid       = 0xFF232329u;
    static constexpr uint32_t kTopBarBg       = 0xFF111215u;
    static constexpr uint32_t kTopBarBorder   = 0xFF282A32u;

    static constexpr uint32_t kSilkscreen     = 0xFFF4EFEBu;
    static constexpr uint32_t kSilkMuted      = 0xFFD9B8B8u;
    static constexpr uint32_t kSilkShift      = 0xFFFFD8A6u;

    static constexpr uint32_t kLedCore        = 0xFFFF3626u;
    static constexpr uint32_t kLedHot         = 0xFFFFD4B8u;
    static constexpr uint32_t kLedHalo        = 0xFFFF2414u;
    static constexpr uint32_t kLedOff         = 0xFF2C0D0Fu;
    static constexpr uint32_t kAmberCore      = 0xFFFFB830u;

    static constexpr uint32_t kLcdBacklightHi = 0xFFA2C442u;
    static constexpr uint32_t kLcdBacklightLo = 0xFF7B9B2Au;
    static constexpr uint32_t kLcdPixelOn     = 0xFF162406u;
    static constexpr uint32_t kLcdPixelOff    = 0xFF83A430u;
};

// Return 5x8 HD44780 dot-matrix glyph (8 rows, bits 4..0 = cols 0..4)
std::array<uint8_t, 8> getHd44780Glyph(uint8_t ch, const std::array<uint8_t, 64>& cgram);

// High-craft hardware drawing primitives
void drawBrushedChassis(juce::Graphics& g, juce::Rectangle<float> bounds);
void drawEndCheek(juce::Graphics& g, juce::Rectangle<float> bounds, bool isLeft);
void drawSectionFrame(juce::Graphics& g, juce::Rectangle<float> bounds, const juce::String& title);

void drawLedDot(juce::Graphics& g, float cx, float cy, float radius, bool isOn, bool amber = false);
void drawEncoderWithLedRing(juce::Graphics& g, float cx, float cy,
                            float capRadius, float ringRadius,
                            uint16_t mask15, float visualAngle,
                            bool hovered, bool dragging);
void drawMasterDial(juce::Graphics& g, float cx, float cy, float radius, float visualAngle, bool hovered, bool dragging);
void drawAnalogPot(juce::Graphics& g, float cx, float cy, float radius, float norm0To1, bool hovered, bool dragging);
void drawTactButton(juce::Graphics& g, juce::Rectangle<float> bounds,
                    const juce::String& label, const juce::String& shiftSubLabel,
                    bool pressed, bool hovered, bool hasLed, bool ledOn,
                    bool isSlot = false, bool isShift = false);

void drawSevenSegDigit(juce::Graphics& g, juce::Rectangle<float> bounds, uint8_t rawActiveLow);
void drawHd44780Lcd(juce::Graphics& g, juce::Rectangle<float> bounds,
                    const std::array<uint8_t, 16>& raw0,
                    const std::array<uint8_t, 16>& raw1,
                    const std::array<uint8_t, 64>& cgram,
                    bool romLoaded);

void drawWoodenPitchStick(juce::Graphics& g, juce::Rectangle<float> bounds, float normMinus1To1, bool dragging);
void drawStoneModWheel(juce::Graphics& g, juce::Rectangle<float> bounds, float norm0To1, bool dragging);
void drawSegmentedMeter(juce::Graphics& g, juce::Rectangle<float> bounds, float level0To1, int numSegments = 16);
void drawOscilloscope(juce::Graphics& g, juce::Rectangle<float> bounds,
                      const std::array<float, 256>& scopeL,
                      const std::array<float, 256>& scopeR,
                      float gainScale = 3.8f);

} // namespace nl3ui
