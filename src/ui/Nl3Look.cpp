#include "ui/Nl3Look.h"

#include <algorithm>
#include <cmath>

namespace nl3ui {

namespace {

static constexpr uint8_t kFont5x7[95][7] = {
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00}, // ' '
    {0x04,0x04,0x04,0x04,0x00,0x00,0x04}, // '!'
    {0x0A,0x0A,0x0A,0x00,0x00,0x00,0x00}, // '"'
    {0x0A,0x0A,0x1F,0x0A,0x1F,0x0A,0x0A}, // '#'
    {0x04,0x0F,0x14,0x0E,0x05,0x1E,0x04}, // '$'
    {0x18,0x19,0x02,0x04,0x08,0x13,0x03}, // '%'
    {0x0C,0x12,0x14,0x08,0x15,0x12,0x0D}, // '&'
    {0x06,0x04,0x08,0x00,0x00,0x00,0x00}, // '''
    {0x02,0x04,0x08,0x08,0x08,0x04,0x02}, // '('
    {0x08,0x04,0x02,0x02,0x02,0x04,0x08}, // ')'
    {0x00,0x04,0x15,0x0E,0x15,0x04,0x00}, // '*'
    {0x00,0x04,0x04,0x1F,0x04,0x04,0x00}, // '+'
    {0x00,0x00,0x00,0x00,0x06,0x04,0x08}, // ','
    {0x00,0x00,0x00,0x1F,0x00,0x00,0x00}, // '-'
    {0x00,0x00,0x00,0x00,0x00,0x06,0x06}, // '.'
    {0x00,0x01,0x02,0x04,0x08,0x10,0x00}, // '/'
    {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}, // '0'
    {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}, // '1'
    {0x0E,0x11,0x01,0x02,0x04,0x08,0x1F}, // '2'
    {0x1F,0x02,0x04,0x02,0x01,0x11,0x0E}, // '3'
    {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}, // '4'
    {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}, // '5'
    {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E}, // '6'
    {0x1F,0x01,0x02,0x04,0x08,0x08,0x08}, // '7'
    {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}, // '8'
    {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C}, // '9'
    {0x00,0x06,0x06,0x00,0x06,0x06,0x00}, // ':'
    {0x00,0x06,0x06,0x00,0x06,0x04,0x08}, // ';'
    {0x02,0x04,0x08,0x10,0x08,0x04,0x02}, // '<'
    {0x00,0x00,0x1F,0x00,0x1F,0x00,0x00}, // '='
    {0x08,0x04,0x02,0x01,0x02,0x04,0x08}, // '>'
    {0x0E,0x11,0x01,0x02,0x04,0x00,0x04}, // '?'
    {0x0E,0x11,0x01,0x0D,0x15,0x15,0x0E}, // '@'
    {0x0E,0x11,0x11,0x11,0x1F,0x11,0x11}, // 'A'
    {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}, // 'B'
    {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}, // 'C'
    {0x1C,0x12,0x11,0x11,0x11,0x12,0x1C}, // 'D'
    {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}, // 'E'
    {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}, // 'F'
    {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}, // 'G'
    {0x11,0x11,0x11,0x1F,0x11,0x11,0x11}, // 'H'
    {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}, // 'I'
    {0x07,0x02,0x02,0x02,0x02,0x12,0x0C}, // 'J'
    {0x11,0x12,0x14,0x18,0x14,0x12,0x11}, // 'K'
    {0x10,0x10,0x10,0x10,0x10,0x10,0x1F}, // 'L'
    {0x11,0x1B,0x15,0x15,0x11,0x11,0x11}, // 'M'
    {0x11,0x11,0x19,0x15,0x13,0x11,0x11}, // 'N'
    {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}, // 'O'
    {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}, // 'P'
    {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}, // 'Q'
    {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}, // 'R'
    {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}, // 'S'
    {0x1F,0x04,0x04,0x04,0x04,0x04,0x04}, // 'T'
    {0x11,0x11,0x11,0x11,0x11,0x11,0x0E}, // 'U'
    {0x11,0x11,0x11,0x11,0x11,0x0A,0x04}, // 'V'
    {0x11,0x11,0x11,0x15,0x15,0x15,0x0A}, // 'W'
    {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}, // 'X'
    {0x11,0x11,0x11,0x0A,0x04,0x04,0x04}, // 'Y'
    {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}, // 'Z'
    {0x0E,0x08,0x08,0x08,0x08,0x08,0x0E}, // '['
    {0x00,0x10,0x08,0x04,0x02,0x01,0x00}, // '\'
    {0x0E,0x02,0x02,0x02,0x02,0x02,0x0E}, // ']'
    {0x04,0x0A,0x11,0x00,0x00,0x00,0x00}, // '^'
    {0x00,0x00,0x00,0x00,0x00,0x00,0x1F}, // '_'
    {0x08,0x04,0x02,0x00,0x00,0x00,0x00}, // '`'
    {0x00,0x00,0x0E,0x01,0x0F,0x11,0x0F}, // 'a'
    {0x10,0x10,0x16,0x19,0x11,0x11,0x1E}, // 'b'
    {0x00,0x00,0x0E,0x10,0x10,0x11,0x0E}, // 'c'
    {0x01,0x01,0x0D,0x13,0x11,0x11,0x0F}, // 'd'
    {0x00,0x00,0x0E,0x11,0x1F,0x10,0x0E}, // 'e'
    {0x06,0x09,0x08,0x1C,0x08,0x08,0x08}, // 'f'
    {0x00,0x0F,0x11,0x11,0x0F,0x01,0x0E}, // 'g'
    {0x10,0x10,0x16,0x19,0x11,0x11,0x11}, // 'h'
    {0x04,0x00,0x0C,0x04,0x04,0x04,0x0E}, // 'i'
    {0x02,0x00,0x06,0x02,0x02,0x12,0x0C}, // 'j'
    {0x10,0x10,0x12,0x14,0x18,0x14,0x12}, // 'k'
    {0x0C,0x04,0x04,0x04,0x04,0x04,0x0E}, // 'l'
    {0x00,0x00,0x1A,0x15,0x15,0x11,0x11}, // 'm'
    {0x00,0x00,0x16,0x19,0x11,0x11,0x11}, // 'n'
    {0x00,0x00,0x0E,0x11,0x11,0x11,0x0E}, // 'o'
    {0x00,0x00,0x1E,0x11,0x1E,0x10,0x10}, // 'p'
    {0x00,0x00,0x0D,0x13,0x0F,0x01,0x01}, // 'q'
    {0x00,0x00,0x16,0x19,0x10,0x10,0x10}, // 'r'
    {0x00,0x00,0x0E,0x10,0x0E,0x01,0x1E}, // 's'
    {0x08,0x08,0x1C,0x08,0x08,0x09,0x06}, // 't'
    {0x00,0x00,0x11,0x11,0x11,0x13,0x0D}, // 'u'
    {0x00,0x00,0x11,0x11,0x11,0x0A,0x04}, // 'v'
    {0x00,0x00,0x11,0x11,0x15,0x15,0x0A}, // 'w'
    {0x00,0x00,0x11,0x0A,0x04,0x0A,0x11}, // 'x'
    {0x00,0x00,0x11,0x11,0x0F,0x01,0x0E}, // 'y'
    {0x00,0x00,0x1F,0x02,0x04,0x08,0x1F}, // 'z'
    {0x02,0x04,0x04,0x08,0x04,0x04,0x02}, // '{'
    {0x04,0x04,0x04,0x04,0x04,0x04,0x04}, // '|'
    {0x08,0x04,0x04,0x02,0x04,0x04,0x08}, // '}'
    {0x00,0x00,0x08,0x15,0x02,0x00,0x00}  // '~'
};

void drawHexBolt(juce::Graphics& g, float cx, float cy, float r) {
    g.setColour(juce::Colours::black.withAlpha(0.65f));
    g.fillEllipse(cx - r - 0.8f, cy - r - 0.5f, (r + 0.8f) * 2.0f, (r + 0.8f) * 2.0f);
    juce::ColourGradient boltGrad(juce::Colour(0xFF4C4E58u), cx - r, cy - r,
                                  juce::Colour(0xFF1E2025u), cx + r, cy + r, true);
    g.setGradientFill(boltGrad);
    g.fillEllipse(cx - r, cy - r, r * 2.0f, r * 2.0f);
    // Countersunk hex socket
    juce::Path hex;
    float hr = r * 0.52f;
    for (int i = 0; i < 6; ++i) {
        float ang = float(i) * 1.04719755f + 0.52359877f;
        float px = cx + std::cos(ang) * hr;
        float py = cy + std::sin(ang) * hr;
        if (i == 0) hex.startNewSubPath(px, py); else hex.lineTo(px, py);
    }
    hex.closeSubPath();
    g.setColour(juce::Colour(0xFF0E0F12u));
    g.fillPath(hex);
}

void drawKnurledCap(juce::Graphics& g, float cx, float cy, float radius, float visualAngle,
                    bool hovered, bool dragging, bool isLargeDial) {
    // Soft ambient + directional cast shadow onto the collar well
    g.setColour(juce::Colours::black.withAlpha(0.55f));
    g.fillEllipse(cx - radius + 1.5f, cy - radius + 3.2f, radius * 2.0f, radius * 2.0f);

    // Outer knurled machined rim
    const int numTeeth = isLargeDial ? 32 : 22;
    g.setColour(juce::Colour(0xFF131317u));
    g.fillEllipse(cx - radius, cy - radius, radius * 2.0f, radius * 2.0f);
    for (int i = 0; i < numTeeth; ++i) {
        float ang = visualAngle + float(i) * (6.2831853f / float(numTeeth));
        float light = 0.5f + 0.5f * std::cos(ang + 2.35f);
        g.setColour(juce::Colour::fromFloatRGBA(0.24f + 0.16f * light,
                                                0.24f + 0.16f * light,
                                                0.28f + 0.17f * light, 0.78f));
        float x1 = cx + std::cos(ang) * (radius * 0.84f);
        float y1 = cy + std::sin(ang) * (radius * 0.84f);
        float x2 = cx + std::cos(ang) * (radius * 0.99f);
        float y2 = cy + std::sin(ang) * (radius * 0.99f);
        g.drawLine(x1, y1, x2, y2, isLargeDial ? 1.4f : 1.05f);
    }

    // Inner chamfered aluminum top cap
    float innerR = radius * 0.83f;
    juce::Colour topCol = dragging ? juce::Colour(0xFF3E4049u)
                        : (hovered ? juce::Colour(0xFF353740u) : juce::Colour(0xFF2B2C33u));
    juce::ColourGradient capGrad(topCol, cx - innerR * 0.55f, cy - innerR * 0.55f,
                                 juce::Colour(0xFF131418u), cx + innerR * 0.7f, cy + innerR * 0.7f, true);
    g.setGradientFill(capGrad);
    g.fillEllipse(cx - innerR, cy - innerR, innerR * 2.0f, innerR * 2.0f);

    // Crisp specular chamfer ring (studio key light from top-left)
    juce::ColourGradient rimGrad(juce::Colours::white.withAlpha(hovered || dragging ? 0.42f : 0.24f),
                                 cx - innerR, cy - innerR,
                                 juce::Colours::black.withAlpha(0.45f),
                                 cx + innerR, cy + innerR, false);
    g.setGradientFill(rimGrad);
    g.drawEllipse(cx - innerR + 0.6f, cy - innerR + 0.6f, innerR * 2.0f - 1.2f, innerR * 2.0f - 1.2f, 1.1f);

    // Concave matte center dish
    float dishR = innerR * 0.68f;
    juce::ColourGradient dishGrad(juce::Colour(0xFF18191Eu), cx - dishR * 0.4f, cy - dishR * 0.4f,
                                  juce::Colour(0xFF282A31u), cx + dishR * 0.5f, cy + dishR * 0.5f, true);
    g.setGradientFill(dishGrad);
    g.fillEllipse(cx - dishR, cy - dishR, dishR * 2.0f, dishR * 2.0f);

    // Tactile machined finger-dimple rotating smoothly with encoder motion
    float dr = isLargeDial ? (radius * 0.46f) : (radius * 0.48f);
    float dimpleR = isLargeDial ? 4.2f : 2.1f;
    float dx = cx + std::cos(visualAngle) * dr;
    float dy = cy + std::sin(visualAngle) * dr;
    g.setColour(juce::Colours::black.withAlpha(0.65f));
    g.fillEllipse(dx - dimpleR, dy - dimpleR, dimpleR * 2.0f, dimpleR * 2.0f);
    g.setColour(juce::Colours::white.withAlpha(0.18f));
    g.drawEllipse(dx - dimpleR + 0.4f, dy - dimpleR + 0.4f, dimpleR * 2.0f - 0.8f, dimpleR * 2.0f - 0.8f, 0.7f);
}

} // namespace

std::array<uint8_t, 8> getHd44780Glyph(uint8_t ch, const std::array<uint8_t, 64>& cgram) {
    std::array<uint8_t, 8> out{};
    if (ch < 16) {
        size_t base = size_t(ch & 7u) * 8u;
        for (size_t r = 0; r < 8; ++r) out[r] = cgram[base + r] & 0x1Fu;
        return out;
    }
    if (ch >= 0x20 && ch <= 0x7E) {
        for (size_t r = 0; r < 7; ++r) out[r] = kFont5x7[ch - 0x20][r];
        out[7] = 0;
        return out;
    }
    return out;
}

void drawBrushedChassis(juce::Graphics& g, juce::Rectangle<float> bounds) {
    // Rich anodized Nord crimson base gradient with soft studio overhead illumination
    juce::ColourGradient base(juce::Colour(Palette::kNordRedTop), bounds.getX(), bounds.getY(),
                              juce::Colour(Palette::kNordRedBot), bounds.getX(), bounds.getBottom(), false);
    base.addColour(0.45, juce::Colour(Palette::kNordRedMid));
    g.setGradientFill(base);
    g.fillRect(bounds);

    // Subtle radial overhead studio spotlight across center-upper faceplate
    juce::ColourGradient spot(juce::Colours::white.withAlpha(0.085f),
                              bounds.getCentreX(), bounds.getY() + bounds.getHeight() * 0.12f,
                              juce::Colours::transparentWhite,
                              bounds.getCentreX(), bounds.getBottom() * 1.05f, true);
    g.setGradientFill(spot);
    g.fillRect(bounds);

    // Subtle horizontal brushed-aluminum micro-grain lines
    for (int y = int(bounds.getY()); y < int(bounds.getBottom()); y += 2) {
        uint32_t h = static_cast<uint32_t>(y * 2654435761u);
        float alpha = ((h & 15u) < 7u) ? 0.018f : 0.010f;
        g.setColour((h & 16u) ? juce::Colours::white.withAlpha(alpha)
                              : juce::Colours::black.withAlpha(alpha * 1.4f));
        g.drawHorizontalLine(y, bounds.getX(), bounds.getRight());
    }

    // Top anodized metallic lip highlight + bottom recessed deck shadow
    g.setColour(juce::Colours::white.withAlpha(0.24f));
    g.fillRect(bounds.getX(), bounds.getY(), bounds.getWidth(), 1.5f);
    juce::ColourGradient botShade(juce::Colours::transparentBlack, 0.0f, bounds.getBottom() - 18.0f,
                                  juce::Colours::black.withAlpha(0.42f), 0.0f, bounds.getBottom(), false);
    g.setGradientFill(botShade);
    g.fillRect(bounds.getX(), bounds.getBottom() - 18.0f, bounds.getWidth(), 18.0f);
}

void drawEndCheek(juce::Graphics& g, juce::Rectangle<float> bounds, bool isLeft) {
    // Deep satin obsidian-walnut aluminum side cheeks
    juce::ColourGradient grad(juce::Colour(isLeft ? 0xFF282830u : 0xFF141418u), bounds.getX(), bounds.getY(),
                              juce::Colour(isLeft ? 0xFF121216u : 0xFF25252Du), bounds.getRight(), bounds.getY(), false);
    g.setGradientFill(grad);
    g.fillRect(bounds);

    // Chamfer highlight along inner seam next to crimson faceplate
    float seamX = isLeft ? bounds.getRight() - 1.5f : bounds.getX();
    g.setColour(juce::Colours::black.withAlpha(0.75f));
    g.fillRect(seamX, bounds.getY(), 1.5f, bounds.getHeight());
    float hiX = isLeft ? bounds.getX() + 2.0f : bounds.getRight() - 3.0f;
    g.setColour(juce::Colours::white.withAlpha(0.08f));
    g.fillRect(hiX, bounds.getY(), 1.2f, bounds.getHeight());

    // Countersunk chassis hex bolts
    float bx = bounds.getCentreX();
    drawHexBolt(g, bx, bounds.getY() + 34.0f, 4.4f);
    drawHexBolt(g, bx, bounds.getBottom() - 36.0f, 4.4f);
}

void drawSectionFrame(juce::Graphics& g, juce::Rectangle<float> r, const juce::String& title) {
    // Subtle recessed crimson tint inside each functional group
    g.setColour(juce::Colours::black.withAlpha(0.14f));
    g.fillRoundedRectangle(r, 7.0f);

    // Crisp authentic Clavia silkscreen hairline border
    g.setColour(juce::Colour(Palette::kSilkscreen).withAlpha(0.68f));
    g.drawRoundedRectangle(r, 7.0f, 1.15f);

    // Authentic Nord silkscreen header pill breaking the top border
    juce::Font headerFont(juce::FontOptions(10.5f, juce::Font::bold));
    g.setFont(headerFont);
    float textW = std::ceil(juce::GlyphArrangement::getStringWidth(headerFont, title)) + 16.0f;
    juce::Rectangle<float> pill(r.getX() + 12.0f, r.getY() - 7.5f, textW, 15.0f);

    g.setColour(juce::Colour(Palette::kNordRedRecess));
    g.fillRoundedRectangle(pill, 3.0f);
    g.setColour(juce::Colour(Palette::kSilkscreen).withAlpha(0.55f));
    g.drawRoundedRectangle(pill, 3.0f, 0.8f);
    g.setColour(juce::Colour(Palette::kSilkscreen));
    g.drawText(title, pill, juce::Justification::centred);
}

void drawLedDot(juce::Graphics& g, float cx, float cy, float radius, bool isOn, bool amber) {
    // Subtle recessed chrome/black bezel
    g.setColour(juce::Colours::black.withAlpha(0.55f));
    g.fillEllipse(cx - radius - 0.9f, cy - radius - 0.9f, (radius + 0.9f) * 2.0f, (radius + 0.9f) * 2.0f);

    if (isOn) {
        juce::Colour core = amber ? juce::Colour(Palette::kAmberCore) : juce::Colour(Palette::kLedCore);
        juce::Colour halo = amber ? juce::Colour(0xFFFF8800u) : juce::Colour(Palette::kLedHalo);

        // Multi-layer optical bloom halo
        juce::ColourGradient outerBloom(halo.withAlpha(0.55f), cx, cy,
                                        halo.withAlpha(0.0f), cx + radius * 3.4f, cy, true);
        g.setGradientFill(outerBloom);
        g.fillEllipse(cx - radius * 3.4f, cy - radius * 3.4f, radius * 6.8f, radius * 6.8f);

        juce::ColourGradient innerGlow(juce::Colour(Palette::kLedHot), cx - radius * 0.25f, cy - radius * 0.25f,
                                       core, cx + radius, cy + radius, true);
        g.setGradientFill(innerGlow);
        g.fillEllipse(cx - radius, cy - radius, radius * 2.0f, radius * 2.0f);

        // Specular glint
        g.setColour(juce::Colours::white.withAlpha(0.75f));
        g.fillEllipse(cx - radius * 0.45f, cy - radius * 0.50f, radius * 0.55f, radius * 0.55f);
    } else {
        // Dark translucent unlit ruby LED lens
        juce::ColourGradient offLens(juce::Colour(0xFF47181Cu), cx - radius * 0.3f, cy - radius * 0.3f,
                                     juce::Colour(Palette::kLedOff), cx + radius, cy + radius, true);
        g.setGradientFill(offLens);
        g.fillEllipse(cx - radius, cy - radius, radius * 2.0f, radius * 2.0f);
        g.setColour(juce::Colours::white.withAlpha(0.14f));
        g.fillEllipse(cx - radius * 0.38f, cy - radius * 0.44f, radius * 0.42f, radius * 0.42f);
    }
}

void drawEncoderWithLedRing(juce::Graphics& g, float cx, float cy,
                            float capRadius, float ringRadius,
                            uint16_t mask15, float visualAngle,
                            bool hovered, bool dragging) {
    // 1. Signature Nord Lead 3 recessed black circular LED collar well!
    float collarR = ringRadius + 5.2f;
    g.setColour(juce::Colour(0xFF141113u));
    g.fillEllipse(cx - collarR, cy - collarR, collarR * 2.0f, collarR * 2.0f);

    // Subtle machined bevel on collar edge (highlights when hovered/dragged)
    juce::Colour collarRim = dragging ? juce::Colour(Palette::kLedCore).withAlpha(0.85f)
                           : (hovered ? juce::Colour(Palette::kSilkscreen).withAlpha(0.55f)
                                      : juce::Colours::white.withAlpha(0.16f));
    g.setColour(collarRim);
    g.drawEllipse(cx - collarR + 0.5f, cy - collarR + 0.5f, collarR * 2.0f - 1.0f, collarR * 2.0f - 1.0f,
                  dragging ? 1.5f : 0.9f);

    // Inner recessed shadow ring around knob shaft
    float innerWellR = capRadius + 2.5f;
    g.setColour(juce::Colours::black.withAlpha(0.75f));
    g.fillEllipse(cx - innerWellR, cy - innerWellR, innerWellR * 2.0f, innerWellR * 2.0f);

    // 2. 15 Luminous Hardware SMD LEDs driven live from $13B840!
    constexpr float kStartRad = -2.3561945f; // -135 deg from 12 o'clock
    constexpr float kEndRad   =  2.3561945f; // +135 deg from 12 o'clock
    for (int i = 0; i < 15; ++i) {
        float t = float(i) / 14.0f;
        float ang = kStartRad + t * (kEndRad - kStartRad) - 1.5707963f;
        float lx = cx + std::cos(ang) * ringRadius;
        float ly = cy + std::sin(ang) * ringRadius;
        bool on = (mask15 & (1u << i)) != 0;
        drawLedDot(g, lx, ly, on ? 2.65f : 2.15f, on, false);
    }

    // 3. Machined Knurled Aluminum Encoder Cap
    drawKnurledCap(g, cx, cy, capRadius, visualAngle, hovered, dragging, false);
}

void drawMasterDial(juce::Graphics& g, float cx, float cy, float radius, float visualAngle, bool hovered, bool dragging) {
    float wellR = radius + 4.5f;
    g.setColour(juce::Colour(0xFF121216u));
    g.fillEllipse(cx - wellR, cy - wellR, wellR * 2.0f, wellR * 2.0f);
    g.setColour(hovered || dragging ? juce::Colour(Palette::kSilkscreen).withAlpha(0.55f)
                                    : juce::Colours::white.withAlpha(0.18f));
    g.drawEllipse(cx - wellR + 0.5f, cy - wellR + 0.5f, wellR * 2.0f - 1.0f, wellR * 2.0f - 1.0f, 1.0f);

    // Subtle radial calibration ticks around the Master Program Dial
    for (int i = 0; i < 16; ++i) {
        float ang = float(i) * (6.2831853f / 16.0f);
        g.setColour(juce::Colour(Palette::kSilkscreen).withAlpha(0.32f));
        g.drawLine(cx + std::cos(ang) * (wellR + 2.0f), cy + std::sin(ang) * (wellR + 2.0f),
                   cx + std::cos(ang) * (wellR + 4.5f), cy + std::sin(ang) * (wellR + 4.5f), 0.9f);
    }

    drawKnurledCap(g, cx, cy, radius, visualAngle, hovered, dragging, true);
}

void drawAnalogPot(juce::Graphics& g, float cx, float cy, float radius, float norm0To1, bool hovered, bool dragging) {
    // Silkscreen calibration tick marks around analog pot (-135 to +135 deg)
    constexpr float kStart = -2.3561945f - 1.5707963f;
    constexpr float kSpan  =  4.7123890f;
    for (int i = 0; i <= 10; ++i) {
        float ang = kStart + (float(i) / 10.0f) * kSpan;
        float r0 = radius + 3.0f;
        float r1 = radius + ((i == 0 || i == 5 || i == 10) ? 6.8f : 5.0f);
        g.setColour(juce::Colour(Palette::kSilkscreen).withAlpha((i == 0 || i == 5 || i == 10) ? 0.78f : 0.42f));
        g.drawLine(cx + std::cos(ang) * r0, cy + std::sin(ang) * r0,
                   cx + std::cos(ang) * r1, cy + std::sin(ang) * r1, 1.0f);
    }

    float ang = kStart + std::clamp(norm0To1, 0.0f, 1.0f) * kSpan;
    drawKnurledCap(g, cx, cy, radius, ang, hovered, dragging, false);

    // High-contrast Clavia ivory pointer line on cap
    float x1 = cx + std::cos(ang) * (radius * 0.20f);
    float y1 = cy + std::sin(ang) * (radius * 0.20f);
    float x2 = cx + std::cos(ang) * (radius * 0.88f);
    float y2 = cy + std::sin(ang) * (radius * 0.88f);
    g.setColour(juce::Colour(Palette::kSilkscreen));
    g.drawLine(x1, y1, x2, y2, 2.3f);
}

void drawTactButton(juce::Graphics& g, juce::Rectangle<float> b,
                    const juce::String& label, const juce::String& shiftSubLabel,
                    bool pressed, bool hovered, bool hasLed, bool ledOn,
                    bool isSlot, bool isShift) {
    // Integrated LED light-pipe cleanly centered above the switch
    if (hasLed) {
        drawLedDot(g, b.getCentreX(), b.getY() - 6.5f, 2.65f, ledOn, false);
    }

    // Recessed bezel shadow
    g.setColour(juce::Colours::black.withAlpha(0.55f));
    g.fillRoundedRectangle(b.expanded(0.8f).translated(0.0f, 1.3f), 3.6f);

    // Molded Clavia rubber/ABS tact keycap
    juce::Colour topCol = isShift ? juce::Colour(0xFF4B4236u)
                        : (isSlot ? juce::Colour(0xFF33353Du) : juce::Colour(0xFF2A2B32u));
    juce::Colour botCol = isShift ? juce::Colour(0xFF2D2720u)
                        : (isSlot ? juce::Colour(0xFF1C1D22u) : juce::Colour(0xFF17181Cu));
    if (pressed) {
        topCol = topCol.darker(0.18f);
        botCol = botCol.brighter(0.10f);
    } else if (hovered) {
        topCol = topCol.brighter(0.16f);
        botCol = botCol.brighter(0.08f);
    }

    auto cap = pressed ? b.translated(0.0f, 0.8f) : b;
    juce::ColourGradient grad(topCol, cap.getX(), cap.getY(), botCol, cap.getX(), cap.getBottom(), false);
    g.setGradientFill(grad);
    g.fillRoundedRectangle(cap, 3.2f);

    // Top bevel highlight + active crimson accent border when LED is lit
    g.setColour(ledOn ? juce::Colour(Palette::kLedCore).withAlpha(0.90f)
                      : (isShift ? juce::Colour(Palette::kSilkShift).withAlpha(0.45f)
                                 : juce::Colours::white.withAlpha(hovered ? 0.34f : 0.16f)));
    g.drawRoundedRectangle(cap, 3.2f, ledOn ? 1.25f : 0.85f);

    // Crisp silkscreen keycap legend
    g.setColour(isShift ? juce::Colour(Palette::kSilkShift) : juce::Colour(Palette::kSilkscreen));
    g.setFont(juce::FontOptions(9.0f, juce::Font::bold));
    g.drawText(label, cap, juce::Justification::centred);

    // Authentic Clavia Shift secondary legend printed directly beneath button on crimson panel!
    if (shiftSubLabel.isNotEmpty()) {
        g.setColour(juce::Colour(Palette::kSilkShift).withAlpha(0.86f));
        g.setFont(juce::FontOptions(7.8f, juce::Font::bold));
        g.drawText(shiftSubLabel, b.withY(b.getBottom() + 1.5f).withHeight(10.0f), juce::Justification::centred);
    }
}

void drawSevenSegDigit(juce::Graphics& g, juce::Rectangle<float> r, uint8_t rawActiveLow) {
    uint8_t on = static_cast<uint8_t>(~rawActiveLow);
    const float x = r.getX(), y = r.getY(), w = r.getWidth(), h = r.getHeight();
    const float t = std::max(2.2f, w * 0.17f);
    const float hm = h * 0.5f;
    const float gap = 1.0f;

    auto makeHoriz = [&](float sx, float sy, float sw) {
        juce::Path p;
        float hh = t * 0.5f;
        p.startNewSubPath(sx + hh, sy);
        p.lineTo(sx + sw - hh, sy);
        p.lineTo(sx + sw, sy + hh);
        p.lineTo(sx + sw - hh, sy + t);
        p.lineTo(sx + hh, sy + t);
        p.lineTo(sx, sy + hh);
        p.closeSubPath();
        return p;
    };
    auto makeVert = [&](float sx, float sy, float sh) {
        juce::Path p;
        float hw = t * 0.5f;
        p.startNewSubPath(sx + hw, sy);
        p.lineTo(sx + t, sy + hw);
        p.lineTo(sx + t, sy + sh - hw);
        p.lineTo(sx + hw, sy + sh);
        p.lineTo(sx, sy + sh - hw);
        p.lineTo(sx, sy + hw);
        p.closeSubPath();
        return p;
    };

    juce::Path segs[7] = {
        makeHoriz(x + t * 0.5f + gap, y, w - t - gap * 2.0f),                          // a
        makeVert(x + w - t, y + t * 0.5f + gap, hm - t * 0.5f - gap * 1.5f),           // b
        makeVert(x + w - t, y + hm + gap * 0.5f, hm - t * 0.5f - gap * 1.5f),          // c
        makeHoriz(x + t * 0.5f + gap, y + h - t, w - t - gap * 2.0f),                  // d
        makeVert(x, y + hm + gap * 0.5f, hm - t * 0.5f - gap * 1.5f),                  // e
        makeVert(x, y + t * 0.5f + gap, hm - t * 0.5f - gap * 1.5f),                   // f
        makeHoriz(x + t * 0.5f + gap, y + hm - t * 0.5f, w - t - gap * 2.0f)           // g
    };

    // Subtle crimson bloom behind lit segments
    for (int i = 0; i < 7; ++i) {
        bool lit = (on & (1u << i)) != 0;
        if (lit) {
            g.setColour(juce::Colour(Palette::kLedHalo).withAlpha(0.32f));
            g.strokePath(segs[i], juce::PathStrokeType(3.5f));
            g.setColour(juce::Colour(Palette::kLedCore));
            g.fillPath(segs[i]);
        } else {
            g.setColour(juce::Colour(0xFF26090Bu));
            g.fillPath(segs[i]);
        }
    }

    bool dotOn = (on & 0x80u) != 0;
    float dotX = x + w + 2.8f, dotY = y + h - t * 0.5f;
    if (dotOn) {
        g.setColour(juce::Colour(Palette::kLedHalo).withAlpha(0.35f));
        g.fillEllipse(dotX - t, dotY - t, t * 2.0f, t * 2.0f);
        g.setColour(juce::Colour(Palette::kLedCore));
    } else {
        g.setColour(juce::Colour(0xFF26090Bu));
    }
    g.fillEllipse(dotX - t * 0.45f, dotY - t * 0.45f, t * 0.9f, t * 0.9f);
}

void drawHd44780Lcd(juce::Graphics& g, juce::Rectangle<float> bounds,
                    const std::array<uint8_t, 16>& raw0,
                    const std::array<uint8_t, 16>& raw1,
                    const std::array<uint8_t, 64>& cgram,
                    bool romLoaded) {
    // Deep recessed anodized frame
    g.setColour(juce::Colour(0xFF0A0C09u));
    g.fillRoundedRectangle(bounds, 4.0f);

    auto screen = bounds.reduced(3.5f);
    // Warm chartreuse/emerald LED backlight radial vignette
    juce::ColourGradient bl(juce::Colour(Palette::kLcdBacklightHi),
                            screen.getCentreX(), screen.getCentreY(),
                            juce::Colour(Palette::kLcdBacklightLo),
                            screen.getX(), screen.getY(), true);
    g.setGradientFill(bl);
    g.fillRoundedRectangle(screen, 2.5f);

    if (!romLoaded) {
        g.setColour(juce::Colour(Palette::kLcdPixelOn));
        g.setFont(juce::FontOptions(13.0f, juce::Font::bold));
        g.drawText("NO ROM LOADED", screen.withHeight(screen.getHeight() * 0.52f), juce::Justification::centred);
        g.setFont(juce::FontOptions(10.5f));
        g.drawText("Click Load ROM or Drop .zip", screen.withY(screen.getY() + screen.getHeight() * 0.48f).withHeight(screen.getHeight() * 0.48f), juce::Justification::centred);
    } else {
        auto inner = screen.reduced(8.0f, 6.0f);
        const float cellW = inner.getWidth() / 16.0f;
        const float cellH = inner.getHeight() / 2.0f;
        const float pxW   = (cellW - 2.4f) / 5.0f;
        const float pxH   = (cellH - 3.6f) / 8.0f;

        for (int row = 0; row < 2; ++row) {
            const auto& line = (row == 0) ? raw0 : raw1;
            for (int col = 0; col < 16; ++col) {
                auto glyph = getHd44780Glyph(line[size_t(col)], cgram);
                float cx = inner.getX() + col * cellW + 1.0f;
                float cy = inner.getY() + row * cellH + 1.6f;
                for (int r = 0; r < 8; ++r) {
                    for (int c = 0; c < 5; ++c) {
                        bool lit = (glyph[size_t(r)] & (1u << (4 - c))) != 0;
                        g.setColour(juce::Colour(lit ? Palette::kLcdPixelOn : Palette::kLcdPixelOff));
                        g.fillRect(cx + c * pxW, cy + r * pxH, pxW - 0.45f, pxH - 0.45f);
                    }
                }
            }
        }
    }

    // Inner bezel cast shadow + subtle diagonal glass sheen
    g.setColour(juce::Colours::black.withAlpha(0.32f));
    g.drawRoundedRectangle(screen, 2.5f, 1.5f);
    juce::Path sheen;
    sheen.addRectangle(screen.getX(), screen.getY(), screen.getWidth(), screen.getHeight() * 0.42f);
    juce::ColourGradient glass(juce::Colours::white.withAlpha(0.11f), screen.getX(), screen.getY(),
                               juce::Colours::transparentWhite, screen.getX(), screen.getY() + screen.getHeight() * 0.45f, false);
    g.setGradientFill(glass);
    g.fillPath(sheen);
}

void drawWoodenPitchStick(juce::Graphics& g, juce::Rectangle<float> b, float normMinus1To1, bool dragging) {
    // Deep machined recessed pitch-stick trough
    g.setColour(juce::Colour(0xFF100E10u));
    g.fillRoundedRectangle(b, 7.0f);
    g.setColour(juce::Colours::white.withAlpha(0.14f));
    g.drawRoundedRectangle(b, 7.0f, 1.0f);

    auto well = b.reduced(8.0f, 12.0f);
    juce::ColourGradient wellGrad(juce::Colour(0xFF060607u), well.getX(), well.getY(),
                                  juce::Colour(0xFF1A181Cu), well.getX(), well.getBottom(), false);
    g.setGradientFill(wellGrad);
    g.fillRoundedRectangle(well, 5.0f);

    // Subtle brass center-detent tick marks above & below stick
    g.setColour(juce::Colour(0xFFC49A64u).withAlpha(0.7f));
    g.fillRect(b.getCentreX() - 1.0f, b.getY() + 3.5f, 2.0f, 6.0f);
    g.fillRect(b.getCentreX() - 1.0f, b.getBottom() - 9.5f, 2.0f, 6.0f);

    // Sculpted Clavia Mahogany Wooden Pitch Stick (ergonomic curved paddle)
    float offsetX = std::clamp(normMinus1To1, -1.0f, 1.0f) * (well.getWidth() * 0.30f);
    float stickCx = well.getCentreX() + offsetX;
    juce::Rectangle<float> wood(stickCx - 13.0f, well.getY() + 8.0f, 26.0f, well.getHeight() - 16.0f);

    // Cast shadow inside trough
    g.setColour(juce::Colours::black.withAlpha(0.65f));
    g.fillRoundedRectangle(wood.translated(3.0f, 4.0f), 8.0f);

    // Rich curved mahogany gradient with specular ridge
    juce::ColourGradient woodGrad(juce::Colour(0xFF6B3214u), wood.getX(), wood.getY(),
                                  juce::Colour(0xFF421C09u), wood.getRight(), wood.getY(), false);
    woodGrad.addColour(0.32, juce::Colour(dragging ? 0xFFB86634u : 0xFFA4582Au));
    woodGrad.addColour(0.55, juce::Colour(0xFF833F1Au));
    g.setGradientFill(woodGrad);
    g.fillRoundedRectangle(wood, 8.0f);

    // Subtle organic wood grain streaks
    g.saveState();
    juce::Path clipP;
    clipP.addRoundedRectangle(wood, 8.0f);
    g.reduceClipRegion(clipP);
    for (int i = 0; i < 6; ++i) {
        float gx = wood.getX() + 3.0f + float(i) * 3.8f;
        g.setColour((i & 1) ? juce::Colour(0xFF2B1004u).withAlpha(0.28f)
                            : juce::Colour(0xFFD88A52u).withAlpha(0.16f));
        g.drawLine(gx, wood.getY(), gx + (i % 3 - 1) * 1.5f, wood.getBottom(), 1.1f);
    }
    // Curved ergonomic thumb scoop shading in center
    juce::ColourGradient scoop(juce::Colours::black.withAlpha(0.22f), wood.getCentreX(), wood.getCentreY(),
                               juce::Colours::transparentBlack, wood.getCentreX(), wood.getY() + 8.0f, true);
    g.setGradientFill(scoop);
    g.fillEllipse(wood.reduced(3.0f, 18.0f));
    g.restoreState();

    // Warm varnished edge sheen
    g.setColour(juce::Colour(0xFFE6A876u).withAlpha(0.35f));
    g.drawRoundedRectangle(wood, 8.0f, 0.9f);
}

void drawStoneModWheel(juce::Graphics& g, juce::Rectangle<float> b, float norm0To1, bool dragging) {
    // Machined recessed mod-wheel housing
    g.setColour(juce::Colour(0xFF100E10u));
    g.fillRoundedRectangle(b, 7.0f);
    g.setColour(juce::Colours::white.withAlpha(0.14f));
    g.drawRoundedRectangle(b, 7.0f, 1.0f);

    auto slot = b.reduced(13.0f, 11.0f);
    g.setColour(juce::Colour(0xFF050507u));
    g.fillRoundedRectangle(slot.expanded(2.0f), 5.0f);

    // Iconic Clavia Grey Speckled Stone cylindrical wheel shading
    juce::ColourGradient cyl(juce::Colour(0xFF3A3C42u), slot.getX(), slot.getY(),
                             juce::Colour(0xFF282A30u), slot.getX(), slot.getBottom(), false);
    cyl.addColour(0.26, juce::Colour(dragging ? 0xFFA4A7B2u : 0xFF9396A0u));
    cyl.addColour(0.50, juce::Colour(0xFF7B7E88u));
    cyl.addColour(0.78, juce::Colour(0xFF494B53u));
    g.setGradientFill(cyl);
    g.fillRoundedRectangle(slot, 4.5f);

    // Mineral granite speckles that scroll vertically with mod wheel motion!
    g.saveState();
    juce::Path clipP;
    clipP.addRoundedRectangle(slot, 4.5f);
    g.reduceClipRegion(clipP);
    float scrollY = norm0To1 * 48.0f;
    for (int i = 0; i < 64; ++i) {
        uint32_t h = static_cast<uint32_t>(i * 747796405u + 2891336453u);
        float fx = float(h & 255u) / 255.0f;
        float fy = float((h >> 8) & 255u) / 255.0f;
        float px = slot.getX() + 2.0f + fx * (slot.getWidth() - 4.0f);
        float py = slot.getY() + std::fmod(fy * slot.getHeight() + scrollY, slot.getHeight());
        g.setColour((h & 0x10000u) ? juce::Colours::white.withAlpha(0.24f)
                                   : juce::Colours::black.withAlpha(0.32f));
        float sz = (h & 0x20000u) ? 2.0f : 1.3f;
        g.fillEllipse(px, py, sz, sz);
    }

    // Recessed tactile white-ivory index groove on stone wheel
    float markerY = slot.getBottom() - 9.0f - std::clamp(norm0To1, 0.0f, 1.0f) * (slot.getHeight() - 18.0f);
    g.setColour(juce::Colours::black.withAlpha(0.55f));
    g.fillRoundedRectangle(slot.getX() + 4.0f, markerY - 2.5f, slot.getWidth() - 8.0f, 5.5f, 2.0f);
    g.setColour(juce::Colour(0xFFF5F3EEu));
    g.fillRoundedRectangle(slot.getX() + 5.0f, markerY - 1.5f, slot.getWidth() - 10.0f, 3.0f, 1.2f);
    g.restoreState();

    // Subtle glossy rim
    g.setColour(juce::Colours::white.withAlpha(0.20f));
    g.drawRoundedRectangle(slot, 4.5f, 0.8f);
}

void drawSegmentedMeter(juce::Graphics& g, juce::Rectangle<float> bounds, float level0To1, int numSegments) {
    float lvl = std::clamp(level0To1, 0.0f, 1.0f);
    int litCount = static_cast<int>(std::lround(lvl * float(numSegments)));
    const float gap = 2.0f;
    const float segW = (bounds.getWidth() - gap * float(numSegments - 1)) / float(numSegments);

    for (int i = 0; i < numSegments; ++i) {
        float sx = bounds.getX() + float(i) * (segW + gap);
        juce::Rectangle<float> sr(sx, bounds.getY(), segW, bounds.getHeight());
        float frac = float(i) / float(std::max(1, numSegments - 1));
        juce::Colour onCol = (frac >= 0.86f) ? juce::Colour(0xFFFF3428u)
                           : (frac >= 0.65f) ? juce::Colour(0xFFFFB628u)
                                             : juce::Colour(0xFF42E678u);
        bool lit = i < litCount;
        g.setColour(lit ? onCol : onCol.withMultipliedAlpha(0.14f));
        g.fillRoundedRectangle(sr, 1.3f);
    }
}

void drawOscilloscope(juce::Graphics& g, juce::Rectangle<float> bounds,
                      const std::array<float, 256>& scopeL,
                      const std::array<float, 256>& scopeR,
                      float gainScale) {
    g.setColour(juce::Colour(0xFF080A0Du));
    g.fillRoundedRectangle(bounds, 4.0f);

    // Subtle phosphor instrument graticule
    g.setColour(juce::Colour(0xFF1A2228u));
    g.drawHorizontalLine(int(bounds.getCentreY()), bounds.getX() + 2.0f, bounds.getRight() - 2.0f);
    for (int q = 1; q < 4; ++q) {
        float vx = bounds.getX() + bounds.getWidth() * (float(q) * 0.25f);
        g.drawVerticalLine(int(vx), bounds.getY() + 2.0f, bounds.getBottom() - 2.0f);
    }

    juce::Path waveL, waveR;
    const float cy = bounds.getCentreY();
    const float amp = bounds.getHeight() * 0.44f;
    for (size_t i = 0; i < 256; ++i) {
        float x = bounds.getX() + 2.0f + (float(i) / 255.0f) * (bounds.getWidth() - 4.0f);
        float yL = cy - std::clamp(scopeL[i] * gainScale, -0.96f, 0.96f) * amp;
        float yR = cy - std::clamp(scopeR[i] * gainScale, -0.96f, 0.96f) * amp;
        if (i == 0) { waveL.startNewSubPath(x, yL); waveR.startNewSubPath(x, yR); }
        else        { waveL.lineTo(x, yL); waveR.lineTo(x, yR); }
    }

    // Soft phosphor glow + crisp core trace (Right = crimson-coral, Left = mint-chartreuse)
    g.setColour(juce::Colour(0xFFFF5244u).withAlpha(0.22f));
    g.strokePath(waveR, juce::PathStrokeType(3.4f, juce::PathStrokeType::curved));
    g.setColour(juce::Colour(0xFFFF6655u).withAlpha(0.75f));
    g.strokePath(waveR, juce::PathStrokeType(1.25f, juce::PathStrokeType::curved));

    g.setColour(juce::Colour(0xFF72F288u).withAlpha(0.26f));
    g.strokePath(waveL, juce::PathStrokeType(3.8f, juce::PathStrokeType::curved));
    g.setColour(juce::Colour(0xFF9BFF7Eu));
    g.strokePath(waveL, juce::PathStrokeType(1.5f, juce::PathStrokeType::curved));

    g.setColour(juce::Colours::white.withAlpha(0.12f));
    g.drawRoundedRectangle(bounds, 4.0f, 0.85f);
}

} // namespace nl3ui
