#include "ui/Nl3Look.h"
#include "Nl3Fonts.h"

#include <algorithm>
#include <cmath>

namespace nl3ui {

namespace {

struct FontResources {
    juce::Typeface::Ptr michroma;
    juce::Typeface::Ptr archivoSemi;
    juce::Typeface::Ptr archivoCond;
    juce::Typeface::Ptr jostMed;
    juce::Typeface::Ptr jostSemi;
    juce::Typeface::Ptr mono;

    FontResources() {
        michroma = juce::Typeface::createSystemTypefaceFor(
            nl3fonts::MichromaRegular_ttf, nl3fonts::MichromaRegular_ttfSize);
        archivoSemi = juce::Typeface::createSystemTypefaceFor(
            nl3fonts::ArchivoSemiCondensedBold_ttf, nl3fonts::ArchivoSemiCondensedBold_ttfSize);
        archivoCond = juce::Typeface::createSystemTypefaceFor(
            nl3fonts::ArchivoCondensedBold_ttf, nl3fonts::ArchivoCondensedBold_ttfSize);
        jostMed = juce::Typeface::createSystemTypefaceFor(
            nl3fonts::JostMedium_ttf, nl3fonts::JostMedium_ttfSize);
        jostSemi = juce::Typeface::createSystemTypefaceFor(
            nl3fonts::JostSemiBold_ttf, nl3fonts::JostSemiBold_ttfSize);
        mono = juce::Typeface::createSystemTypefaceFor(
            nl3fonts::JetBrainsMonoMedium_ttf, nl3fonts::JetBrainsMonoMedium_ttfSize);
    }
};

juce::SharedResourcePointer<FontResources> gFonts;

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

struct LedPaletteTriplet {
    uint32_t core;
    uint32_t hot;
    uint32_t halo;
    uint32_t off;
};

LedPaletteTriplet resolveLedColors(LedColor color) {
    if (color == LedColor::Green) {
        return { Palette::kLedGrnCore, Palette::kLedGrnHot, Palette::kLedGrnHalo, Palette::kLedGrnOff };
    }
    if (color == LedColor::Amber) {
        return { Palette::kLedAmbCore, Palette::kLedAmbHot, Palette::kLedAmbHalo, Palette::kLedRedOff };
    }
    return { Palette::kLedRedCore, Palette::kLedRedHot, Palette::kLedRedHalo, Palette::kLedRedOff };
}

void drawFlutedCap(juce::Graphics& g, float cx, float cy, float radius,
                   float visualAngle, bool hovered, bool dragging,
                   bool isLargeDial, bool hasDimple = true) {
    // Grounded drop shadow cast toward bottom-right from top-left studio key light
    g.setColour(juce::Colours::black.withAlpha(0.58f));
    g.fillEllipse(cx - radius + 1.8f, cy - radius + 3.2f, radius * 2.0f, radius * 2.0f);

    // Fluted elastomer outer skirt
    g.setColour(juce::Colour(0xFF13151Au));
    g.fillEllipse(cx - radius, cy - radius, radius * 2.0f, radius * 2.0f);

    const int numRibs = isLargeDial ? 32 : 18;
    for (int i = 0; i < numRibs; ++i) {
        const float ang = visualAngle + float(i) * (6.2831853f / float(numRibs));
        const float light = 0.5f + 0.5f * std::cos(ang + 2.356f);
        const float shade = 0.16f + 0.19f * light;
        g.setColour(juce::Colour::fromFloatRGBA(shade, shade + 0.01f, shade + 0.03f, 0.85f));
        const float x1 = cx + std::cos(ang) * (radius * 0.81f);
        const float y1 = cy + std::sin(ang) * (radius * 0.81f);
        const float x2 = cx + std::cos(ang) * (radius * 0.99f);
        const float y2 = cy + std::sin(ang) * (radius * 0.99f);
        g.drawLine(x1, y1, x2, y2, isLargeDial ? 1.35f : 1.15f);
    }

    // Chamfered matte elastomer top face
    const float innerR = radius * 0.81f;
    uint32_t topHex = 0xFF282C34u;
    if (hovered) topHex = 0xFF343944u;
    if (dragging) topHex = 0xFF3E434Fu;

    juce::ColourGradient capGrad(juce::Colour(topHex), cx - innerR * 0.55f, cy - innerR * 0.55f,
                                 juce::Colour(0xFF131519u), cx + innerR * 0.72f, cy + innerR * 0.72f, true);
    g.setGradientFill(capGrad);
    g.fillEllipse(cx - innerR, cy - innerR, innerR * 2.0f, innerR * 2.0f);

    // Studio key-light rim bevel
    const float rimAlpha = (hovered || dragging) ? 0.46f : 0.28f;
    juce::ColourGradient rimGrad(juce::Colours::white.withAlpha(rimAlpha), cx - innerR, cy - innerR,
                                 juce::Colours::black.withAlpha(0.48f), cx + innerR, cy + innerR, false);
    g.setGradientFill(rimGrad);
    g.drawEllipse(cx - innerR + 0.6f, cy - innerR + 0.6f, innerR * 2.0f - 1.2f, innerR * 2.0f - 1.2f, 1.1f);

    if (!hasDimple) return;

    // Subtle concave dish
    const float dishR = innerR * 0.66f;
    juce::ColourGradient dishGrad(juce::Colour(0xFF16181Du), cx - dishR * 0.4f, cy - dishR * 0.4f,
                                  juce::Colour(0xFF252830u), cx + dishR * 0.5f, cy + dishR * 0.5f, true);
    g.setGradientFill(dishGrad);
    g.fillEllipse(cx - dishR, cy - dishR, dishR * 2.0f, dishR * 2.0f);

    // Rotating machined finger dimple
    const float dr = isLargeDial ? (radius * 0.48f) : (radius * 0.46f);
    const float dimpleR = isLargeDial ? 5.8f : 2.1f;
    const float dx = cx + std::cos(visualAngle) * dr;
    const float dy = cy + std::sin(visualAngle) * dr;
    g.setColour(juce::Colours::black.withAlpha(0.65f));
    g.fillEllipse(dx - dimpleR, dy - dimpleR, dimpleR * 2.0f, dimpleR * 2.0f);
    g.setColour(juce::Colours::white.withAlpha(0.18f));
    g.drawEllipse(dx - dimpleR + 0.4f, dy - dimpleR + 0.4f, dimpleR * 2.0f - 0.8f, dimpleR * 2.0f - 0.8f, 0.7f);
}

} // namespace

juce::Font makeFont(Face face, float heightPx, float tracking) {
    juce::Typeface::Ptr tf = gFonts->archivoSemi;
    if (face == Face::Michroma) tf = gFonts->michroma;
    if (face == Face::ArchivoCond) tf = gFonts->archivoCond;
    if (face == Face::JostMed) tf = gFonts->jostMed;
    if (face == Face::JostSemi) tf = gFonts->jostSemi;
    if (face == Face::Mono) tf = gFonts->mono;

    juce::FontOptions opts(tf);
    opts = opts.withHeight(heightPx);
    juce::Font font(opts);
    if (tracking != 0.0f) font.setExtraKerningFactor(tracking);
    return font;
}

std::array<uint8_t, 8> getHd44780Glyph(uint8_t ch, const std::array<uint8_t, 64>& cgram) {
    std::array<uint8_t, 8> out{};
    if (ch < 16) {
        const size_t base = size_t(ch & 7u) * 8u;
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

void drawPowderCoatedRed(juce::Graphics& g, juce::Rectangle<float> bounds) {
    // Satin RAL 3020 powder-coated aluminum illuminated from top-left
    juce::ColourGradient base(juce::Colour(Palette::kNordRedHi), bounds.getX(), bounds.getY(),
                              juce::Colour(Palette::kNordRedLo), bounds.getRight(), bounds.getBottom(), false);
    base.addColour(0.45, juce::Colour(Palette::kNordRedMid));
    g.setGradientFill(base);
    g.fillRect(bounds);

    // Deterministic powder-coat micro-grain (fixed seed preserves byte-identical snapshots)
    juce::Random rng(0x4E4C3026);
    const int speckCount = static_cast<int>((bounds.getWidth() * bounds.getHeight()) / 155.0f);
    for (int i = 0; i < speckCount; ++i) {
        const float rx = bounds.getX() + rng.nextFloat() * bounds.getWidth();
        const float ry = bounds.getY() + rng.nextFloat() * bounds.getHeight();
        const juce::Colour grain = rng.nextBool() ? juce::Colours::white.withAlpha(0.024f)
                                                  : juce::Colours::black.withAlpha(0.030f);
        g.setColour(grain);
        g.fillRect(rx, ry, 1.2f, 1.2f);
    }

    // Crisp top aluminum chamfer highlight & bottom overhang shadow
    g.setColour(juce::Colours::white.withAlpha(0.24f));
    g.fillRect(bounds.getX(), bounds.getY(), bounds.getWidth(), 1.6f);
    g.setColour(juce::Colour(Palette::kNordRedEdge).withAlpha(0.75f));
    g.fillRect(bounds.getX(), bounds.getBottom() - 2.0f, bounds.getWidth(), 2.0f);
}

void drawWoodEndCheek(juce::Graphics& g, juce::Rectangle<float> bounds, bool isLeft) {
    // Rich satin reddish-mahogany stained wood side panels harmonizing with Nord Signal Red
    const uint32_t leftCol  = isLeft ? 0xFF6B281Cu : 0xFF3E140Du;
    const uint32_t midCol   = 0xFF561D14u;
    const uint32_t rightCol = isLeft ? 0xFF36100Bu : 0xFF642419u;

    juce::ColourGradient wood(juce::Colour(leftCol), bounds.getX(), bounds.getY(),
                              juce::Colour(rightCol), bounds.getRight(), bounds.getY(), false);
    wood.addColour(0.45, juce::Colour(midCol));
    g.setGradientFill(wood);
    g.fillRect(bounds);

    // Subtle vertical mahogany grain streaks (fixed seed for determinism)
    g.saveState();
    g.reduceClipRegion(bounds.toNearestInt());
    juce::Random rng(isLeft ? 0x574F4F01 : 0x574F4F02);
    for (int i = 0; i < 42; ++i) {
        const float gx = bounds.getX() + rng.nextFloat() * bounds.getWidth();
        const float sway = (rng.nextFloat() - 0.5f) * 3.5f;
        const bool darkStreak = (i % 3 != 0);
        g.setColour(darkStreak ? juce::Colour(0xFF240905u).withAlpha(0.28f)
                               : juce::Colour(0xFFA84D38u).withAlpha(0.14f));
        g.drawLine(gx, bounds.getY(), gx + sway, bounds.getBottom(), darkStreak ? 1.4f : 1.0f);
    }
    // Gentle top-to-bottom studio falloff
    juce::ColourGradient sheen(juce::Colours::white.withAlpha(0.08f), bounds.getX(), bounds.getY(),
                               juce::Colours::black.withAlpha(0.24f), bounds.getX(), bounds.getBottom(), false);
    g.setGradientFill(sheen);
    g.fillRect(bounds);
    g.restoreState();

    // Outer edge bevel highlight & recessed shadow seam against metal chassis
    const float seamX = isLeft ? bounds.getRight() - 2.0f : bounds.getX();
    g.setColour(juce::Colours::black.withAlpha(0.75f));
    g.fillRect(seamX, bounds.getY(), 2.0f, bounds.getHeight());

    const float hiX = isLeft ? bounds.getX() + 1.2f : bounds.getRight() - 2.4f;
    g.setColour(juce::Colour(0xFFE09A7Cu).withAlpha(0.24f));
    g.fillRect(hiX, bounds.getY(), 1.2f, bounds.getHeight());
}

void drawChassisScrew(juce::Graphics& g, float cx, float cy, float r) {
    g.setColour(juce::Colours::black.withAlpha(0.58f));
    g.fillEllipse(cx - r - 0.8f, cy - r - 0.6f, (r + 0.8f) * 2.0f, (r + 0.8f) * 2.0f);
    juce::ColourGradient grad(juce::Colour(0xFF555B66u), cx - r, cy - r,
                              juce::Colour(0xFF1D2026u), cx + r, cy + r, false);
    g.setGradientFill(grad);
    g.fillEllipse(cx - r, cy - r, r * 2.0f, r * 2.0f);
    g.setColour(juce::Colour(0xFF0C0E12u));
    g.drawLine(cx - r * 0.55f, cy, cx + r * 0.55f, cy, 1.3f);
    g.drawLine(cx, cy - r * 0.55f, cx, cy + r * 0.55f, 1.3f);
}

void drawModuleFrame(juce::Graphics& g, juce::Rectangle<float> r,
                     const juce::String& title, float tabWidth, bool fillGrey) {
    constexpr float kRad = 9.0f;
    constexpr float kStroke = 2.6f;

    if (fillGrey) {
        juce::ColourGradient fill(juce::Colour(Palette::kModuleGreyHi), r.getX(), r.getY(),
                                  juce::Colour(Palette::kModuleGreyLo), r.getX(), r.getBottom(), false);
        g.setGradientFill(fill);
        g.fillRoundedRectangle(r, kRad);
    }

    g.setColour(juce::Colour(Palette::kAmber));
    g.drawRoundedRectangle(r.reduced(kStroke * 0.5f), kRad, kStroke);

    if (title.isEmpty() || tabWidth <= 0.0f) return;

    const float tabH = 16.5f;
    juce::Path tab;
    tab.startNewSubPath(r.getX(), r.getY() + tabH);
    tab.lineTo(r.getX(), r.getY() + kRad);
    tab.quadraticTo(r.getX(), r.getY(), r.getX() + kRad, r.getY());
    tab.lineTo(r.getX() + tabWidth, r.getY());
    tab.lineTo(r.getX() + tabWidth - 5.5f, r.getY() + tabH);
    tab.closeSubPath();
    g.setColour(juce::Colour(Palette::kAmber));
    g.fillPath(tab);

    g.setColour(juce::Colour(Palette::kInkShiftGrey));
    g.setFont(makeFont(Face::Michroma, 10.6f, 0.03f));
    g.drawText(title, juce::Rectangle<float>(r.getX() + 7.0f, r.getY() + 0.5f, tabWidth - 13.0f, tabH),
               juce::Justification::centredLeft, false);
}

void drawAmberSubBar(juce::Graphics& g, juce::Rectangle<float> bounds, const juce::String& title) {
    g.setColour(juce::Colour(Palette::kAmber));
    g.fillRoundedRectangle(bounds, 4.0f);
    g.setColour(juce::Colour(Palette::kInkShiftGrey));
    g.setFont(makeFont(Face::ArchivoSemi, 10.6f, 0.02f));
    g.drawText(title, bounds, juce::Justification::centred, false);
}

void drawDarkPill(juce::Graphics& g, juce::Rectangle<float> bounds, const juce::String& text) {
    g.setColour(juce::Colour(Palette::kPillDark));
    g.fillRoundedRectangle(bounds, 4.0f);
    g.setColour(juce::Colour(Palette::kInkWhite));
    g.setFont(makeFont(Face::ArchivoCond, 9.5f, 0.01f));
    g.drawText(text, bounds, juce::Justification::centred, false);
}

void drawLedDot(juce::Graphics& g, float cx, float cy, float radius, bool isOn, LedColor color) {
    const auto pal = resolveLedColors(color);

    // Recessed dark bezel ring
    g.setColour(juce::Colour(0xFF101318u));
    g.fillEllipse(cx - radius - 1.2f, cy - radius - 1.2f, (radius + 1.2f) * 2.0f, (radius + 1.2f) * 2.0f);

    if (!isOn) {
        juce::ColourGradient offLens(juce::Colour(pal.off).brighter(0.18f), cx - radius * 0.3f, cy - radius * 0.3f,
                                     juce::Colour(pal.off).darker(0.35f), cx + radius, cy + radius, true);
        g.setGradientFill(offLens);
        g.fillEllipse(cx - radius, cy - radius, radius * 2.0f, radius * 2.0f);
        g.setColour(juce::Colours::white.withAlpha(0.14f));
        g.fillEllipse(cx - radius * 0.38f, cy - radius * 0.44f, radius * 0.42f, radius * 0.42f);
        return;
    }

    const juce::Colour haloCol(pal.halo);
    juce::ColourGradient bloom(haloCol.withAlpha(0.50f), cx, cy,
                               haloCol.withAlpha(0.0f), cx + radius * 3.4f, cy, true);
    g.setGradientFill(bloom);
    g.fillEllipse(cx - radius * 3.4f, cy - radius * 3.4f, radius * 6.8f, radius * 6.8f);

    juce::ColourGradient core(juce::Colour(pal.hot), cx - radius * 0.28f, cy - radius * 0.28f,
                              juce::Colour(pal.core), cx + radius, cy + radius, true);
    g.setGradientFill(core);
    g.fillEllipse(cx - radius, cy - radius, radius * 2.0f, radius * 2.0f);

    g.setColour(juce::Colours::white.withAlpha(0.75f));
    g.fillEllipse(cx - radius * 0.42f, cy - radius * 0.48f, radius * 0.50f, radius * 0.50f);
}

void drawEncoderWithLedRing(juce::Graphics& g, float cx, float cy,
                            float capRadius, float ringRadius,
                            uint16_t mask15, RingColorMode colorMode,
                            float visualAngle, bool hovered, bool dragging) {
    // Authentic Nord Lead 3 flat-bottomed dark circular LED collar housing
    const float collarR = ringRadius + 4.4f;
    const float chordY = cy + collarR * 0.78f;

    g.saveState();
    juce::Path collarClip;
    collarClip.addRectangle(cx - collarR - 2.0f, cy - collarR - 2.0f,
                            (collarR + 2.0f) * 2.0f, (chordY - (cy - collarR - 2.0f)));
    g.reduceClipRegion(collarClip);

    g.setColour(juce::Colour(0xFF16191Fu));
    g.fillEllipse(cx - collarR, cy - collarR, collarR * 2.0f, collarR * 2.0f);

    const float floorR = collarR - 1.4f;
    g.setColour(juce::Colour(0xFF0E1015u));
    g.fillEllipse(cx - floorR, cy - floorR, floorR * 2.0f, floorR * 2.0f);

    juce::Colour rimCol = juce::Colours::white.withAlpha(0.18f);
    if (hovered) rimCol = juce::Colour(Palette::kAmber).withAlpha(0.75f);
    if (dragging) rimCol = juce::Colour(Palette::kLedRedCore).withAlpha(0.92f);
    g.setColour(rimCol);
    g.drawEllipse(cx - collarR + 0.6f, cy - collarR + 0.6f, collarR * 2.0f - 1.2f, collarR * 2.0f - 1.2f,
                  dragging ? 1.5f : 0.95f);
    g.restoreState();

    // Flat bottom bevel edge along chord cut
    const float halfChord = std::sqrt(std::max(0.0f, collarR * collarR - (chordY - cy) * (chordY - cy)));
    g.setColour(juce::Colours::white.withAlpha(0.16f));
    g.drawLine(cx - halfChord, chordY, cx + halfChord, chordY, 1.0f);

    // 15 discrete radial rectangular LED diffuser bars at exact 18-deg steps (-126 deg to +126 deg)
    constexpr float kDegToRad = 0.0174532925f;
    const float rIn = ringRadius - 2.9f;
    const float rOut = ringRadius + 2.7f;
    const float barHalfW = 1.75f;

    for (int i = 0; i < 15; ++i) {
        const float deg = -126.0f + float(i) * 18.0f;
        const float rad = (deg - 90.0f) * kDegToRad;
        const float ca = std::cos(rad);
        const float sa = std::sin(rad);
        const float px = -sa;
        const float py = ca;

        const bool isGreenSlot = (colorMode == RingColorMode::ZeroGreen && i == 0) ||
                                 (colorMode == RingColorMode::CenterGreen && i == 7);
        const bool isOn = (mask15 & (1u << i)) != 0;

        juce::Path bar;
        bar.startNewSubPath(cx + ca * rIn - px * (barHalfW * 0.78f), cy + sa * rIn - py * (barHalfW * 0.78f));
        bar.lineTo(cx + ca * rOut - px * barHalfW, cy + sa * rOut - py * barHalfW);
        bar.lineTo(cx + ca * rOut + px * barHalfW, cy + sa * rOut + py * barHalfW);
        bar.lineTo(cx + ca * rIn + px * (barHalfW * 0.78f), cy + sa * rIn + py * (barHalfW * 0.78f));
        bar.closeSubPath();

        if (!isOn) {
            g.setColour(juce::Colour(0xFF47413Cu));
            g.fillPath(bar);
            continue;
        }

        const auto pal = resolveLedColors(isGreenSlot ? LedColor::Green : LedColor::Red);
        const float midR = 0.5f * (rIn + rOut);
        const float lx = cx + ca * midR;
        const float ly = cy + sa * midR;

        juce::ColourGradient bloom(juce::Colour(pal.halo).withAlpha(0.56f), lx, ly,
                                   juce::Colour(pal.halo).withAlpha(0.0f), lx + 9.2f, ly, true);
        g.setGradientFill(bloom);
        g.fillEllipse(lx - 9.2f, ly - 9.2f, 18.4f, 18.4f);

        g.setColour(juce::Colour(pal.core));
        g.fillPath(bar);

        // Hot luminous core stripe inside bar
        g.setColour(juce::Colour(pal.hot).withAlpha(0.92f));
        g.drawLine(cx + ca * (rIn + 0.7f), cy + sa * (rIn + 0.7f),
                   cx + ca * (rOut - 0.7f), cy + sa * (rOut - 0.7f), 1.45f);
    }

    drawFlutedCap(g, cx, cy, capRadius, visualAngle, hovered, dragging, false);
}

void drawTriLedWindow2x3(juce::Graphics& g, juce::Point<float> center, int activeIndex) {
    // Signature Nord Lead 3 recessed 2x3 triangular LED window (left col points '<', right col points '>')
    const juce::Rectangle<float> win(center.x - 13.5f, center.y - 21.0f, 27.0f, 42.0f);
    g.setColour(juce::Colour(0xFF0E1014u));
    g.fillRoundedRectangle(win.expanded(1.2f), 3.2f);
    g.setColour(juce::Colour(0xFF1A1E24u));
    g.fillRoundedRectangle(win, 2.5f);
    g.setColour(juce::Colours::white.withAlpha(0.12f));
    g.drawRoundedRectangle(win, 2.5f, 0.8f);

    // U-loop hardware indexing: 0=BL, 1=ML, 2=TL (pointing left), 3=TR, 4=MR, 5=BR (pointing right)
    const float rowY[3] = { center.y + 12.5f, center.y, center.y - 12.5f };
    const float colX[2] = { center.x - 5.6f, center.x + 5.6f };

    for (int idx = 0; idx < 6; ++idx) {
        const bool isRight = (idx >= 3);
        const int row = isRight ? (2 - (idx - 3)) : idx;
        const float tx = colX[isRight ? 1 : 0];
        const float ty = rowY[row];
        const float dir = isRight ? 1.0f : -1.0f;

        juce::Path tri;
        tri.startNewSubPath(tx + dir * 4.2f, ty);
        tri.lineTo(tx - dir * 3.0f, ty - 3.7f);
        tri.lineTo(tx - dir * 3.0f, ty + 3.7f);
        tri.closeSubPath();

        if (idx != activeIndex) {
            g.setColour(juce::Colour(0xFF433F3Bu));
            g.fillPath(tri);
            continue;
        }

        juce::ColourGradient bloom(juce::Colour(Palette::kLedGrnHalo).withAlpha(0.55f), tx, ty,
                                   juce::Colour(Palette::kLedGrnHalo).withAlpha(0.0f), tx + 10.0f, ty, true);
        g.setGradientFill(bloom);
        g.fillEllipse(tx - 10.0f, ty - 10.0f, 20.0f, 20.0f);

        g.setColour(juce::Colour(Palette::kLedGrnCore));
        g.fillPath(tri);
        g.setColour(juce::Colour(Palette::kLedGrnHot).withAlpha(0.82f));
        g.fillEllipse(tx - 1.5f, ty - 1.5f, 3.0f, 3.0f);
    }
}

void drawMasterDial(juce::Graphics& g, float cx, float cy, float radius,
                    float visualAngle, bool hovered, bool dragging) {
    const float wellR = radius + 4.5f;
    g.setColour(juce::Colour(0xFF101318u));
    g.fillEllipse(cx - wellR, cy - wellR, wellR * 2.0f, wellR * 2.0f);
    const juce::Colour rim = (hovered || dragging) ? juce::Colour(Palette::kAmber).withAlpha(0.75f)
                                                   : juce::Colours::white.withAlpha(0.18f);
    g.setColour(rim);
    g.drawEllipse(cx - wellR + 0.6f, cy - wellR + 0.6f, wellR * 2.0f - 1.2f, wellR * 2.0f - 1.2f, 1.1f);

    drawFlutedCap(g, cx, cy, radius, visualAngle, hovered, dragging, true);
}

void drawAnalogPot(juce::Graphics& g, float cx, float cy, float radius,
                   float norm0To1, bool hovered, bool dragging, bool masterWedgeArc) {
    constexpr float kStart = -2.3561945f - 1.5707963f;
    constexpr float kSpan  =  4.7123890f;

    if (masterWedgeArc) {
        // Authentic Nord Lead 3 curved tapered dark-slate wedge arc around MASTER LEVEL
        juce::Path arc;
        constexpr int kSteps = 28;
        for (int i = 0; i <= kSteps; ++i) {
            const float u = float(i) / float(kSteps);
            const float a = kStart + u * kSpan;
            const float rOut = radius + 4.2f + u * 5.2f;
            const float px = cx + std::cos(a) * rOut;
            const float py = cy + std::sin(a) * rOut;
            if (i == 0) arc.startNewSubPath(px, py);
            if (i > 0) arc.lineTo(px, py);
        }
        for (int i = kSteps; i >= 0; --i) {
            const float u = float(i) / float(kSteps);
            const float a = kStart + u * kSpan;
            const float rIn = radius + 3.4f;
            arc.lineTo(cx + std::cos(a) * rIn, cy + std::sin(a) * rIn);
        }
        arc.closeSubPath();
        g.setColour(juce::Colour(Palette::kSlateMid));
        g.fillPath(arc);
    }

    if (!masterWedgeArc) {
        for (int i = 0; i <= 10; ++i) {
            const float ang = kStart + (float(i) / 10.0f) * kSpan;
            const bool major = (i == 0 || i == 5 || i == 10);
            const float r0 = radius + 2.8f;
            const float r1 = radius + (major ? 6.6f : 4.8f);
            g.setColour(juce::Colour(Palette::kInkWhite).withAlpha(major ? 0.85f : 0.45f));
            g.drawLine(cx + std::cos(ang) * r0, cy + std::sin(ang) * r0,
                       cx + std::cos(ang) * r1, cy + std::sin(ang) * r1, major ? 1.2f : 0.95f);
        }
    }

    const float clamped = std::clamp(norm0To1, 0.0f, 1.0f);
    const float ang = kStart + clamped * kSpan;
    drawFlutedCap(g, cx, cy, radius, ang, hovered, dragging, false, false);

    // Crisp Clavia angled white pointer stripe running across cap and bevel
    const float x1 = cx + std::cos(ang) * (radius * 0.10f);
    const float y1 = cy + std::sin(ang) * (radius * 0.10f);
    const float x2 = cx + std::cos(ang) * (radius * 0.90f);
    const float y2 = cy + std::sin(ang) * (radius * 0.90f);
    g.setColour(juce::Colour(Palette::kInkWhite));
    g.drawLine(x1, y1, x2, y2, 2.5f);
}

void drawTactButton(juce::Graphics& g, juce::Rectangle<float> b,
                    const juce::String& label, const juce::String& shiftSubLabel,
                    bool pressed, bool hovered, bool latched,
                    bool hasLed, bool ledOn, LedColor ledColor,
                    ButtonStyle style, bool onDarkSlate) {
    if (hasLed) {
        drawLedDot(g, b.getCentreX(), b.getY() - 8.5f, 3.1f, ledOn, ledColor);
    }

    // Recessed dark bezel pocket
    const float rad = 4.2f;
    g.setColour(juce::Colour(0xFF0E1015u));
    g.fillRoundedRectangle(b.expanded(1.4f), rad + 1.0f);

    uint32_t topHex = 0xFF343842u;
    uint32_t botHex = 0xFF1F2229u;
    uint32_t txtHex = Palette::kInkWhite;
    if (style == ButtonStyle::StoreRed) {
        topHex = 0xFFE23834u;
        botHex = 0xFFB01E1Cu;
    }
    if (style == ButtonStyle::ShiftGrey) {
        topHex = 0xFFD2D6DEu;
        botHex = 0xFF9EA4AEu;
        txtHex = Palette::kInkShiftGrey;
    }

    juce::Colour topCol(topHex);
    juce::Colour botCol(botHex);
    if (hovered && !pressed) {
        topCol = topCol.brighter(0.14f);
        botCol = botCol.brighter(0.08f);
    }
    if (pressed) {
        topCol = topCol.darker(0.18f);
        botCol = botCol.brighter(0.06f);
    }

    const auto cap = pressed ? b.translated(0.0f, 1.0f) : b;
    juce::ColourGradient grad(topCol, cap.getX(), cap.getY(), botCol, cap.getX(), cap.getBottom(), false);
    g.setGradientFill(grad);
    g.fillRoundedRectangle(cap, rad);

    // Subtle molded inner stadium crown highlight
    const auto crown = cap.reduced(2.2f, 2.0f);
    g.setColour(juce::Colours::white.withAlpha(style == ButtonStyle::ShiftGrey ? 0.28f : 0.08f));
    g.fillRoundedRectangle(crown, rad - 1.5f);

    juce::Colour borderCol = juce::Colours::white.withAlpha(hovered ? 0.36f : 0.16f);
    if (ledOn) borderCol = juce::Colour(resolveLedColors(ledColor).core).withAlpha(0.32f);
    if (latched) borderCol = juce::Colour(Palette::kAmber).withAlpha(0.95f);
    g.setColour(borderCol);
    g.drawRoundedRectangle(cap, rad, latched ? 1.55f : 0.95f);

    // Draw crisp geometric arrows for 4-way Navigator caps ("^", "v", "<", ">")
    if (label == "^" || label == "v" || label == "<" || label == ">") {
        const float cx = cap.getCentreX();
        const float cy = cap.getCentreY();
        juce::Path arr;
        if (label == "^") arr.addTriangle(cx, cy - 3.6f, cx - 4.4f, cy + 3.2f, cx + 4.4f, cy + 3.2f);
        if (label == "v") arr.addTriangle(cx, cy + 3.6f, cx - 4.4f, cy - 3.2f, cx + 4.4f, cy - 3.2f);
        if (label == "<") arr.addTriangle(cx - 4.0f, cy, cx + 3.4f, cy - 4.0f, cx + 3.4f, cy + 4.0f);
        if (label == ">") arr.addTriangle(cx + 4.0f, cy, cx - 3.4f, cy - 4.0f, cx - 3.4f, cy + 4.0f);
        g.setColour(juce::Colour(txtHex));
        g.fillPath(arr);
    }
    if (label.isNotEmpty() && label != "^" && label != "v" && label != "<" && label != ">") {
        g.setColour(juce::Colour(txtHex));
        float fontH = 9.4f;
        if (b.getWidth() < 36.0f) fontH = 8.4f;
        if (b.getHeight() >= 48.0f) fontH = 10.4f;
        const Face face = (b.getWidth() < 36.0f) ? Face::ArchivoCond : Face::ArchivoSemi;
        g.setFont(makeFont(face, fontH, 0.01f));
        g.drawText(label, cap, juce::Justification::centred, false);
    }

    if (shiftSubLabel.isNotEmpty()) {
        const uint32_t subHex = onDarkSlate ? Palette::kInkShiftSlate : Palette::kInkShiftGrey;
        g.setColour(juce::Colour(subHex));
        g.setFont(makeFont(Face::ArchivoCond, 9.2f, 0.0f));
        g.drawText(shiftSubLabel, b.withY(b.getBottom() + 1.5f).withHeight(11.5f),
                   juce::Justification::centred, false);
    }
}

void drawEncoderScale(juce::Graphics& g, juce::Point<float> center, float radius,
                      const std::initializer_list<std::pair<float, const char*>>& marks) {
    constexpr float kDegToRad = 0.0174532925f;
    g.setColour(juce::Colour(Palette::kInkWhite).withAlpha(0.86f));
    g.setFont(makeFont(Face::ArchivoCond, 8.2f, -0.02f));
    for (const auto& m : marks) {
        const float rad = (m.first - 90.0f) * kDegToRad;
        const float tx = center.x + std::cos(rad) * radius;
        const float ty = center.y + std::sin(rad) * radius;
        g.drawText(m.second, juce::Rectangle<float>(tx - 16.0f, ty - 5.5f, 32.0f, 11.0f),
                   juce::Justification::centred, false);
    }
}

void drawLfoWaveIcons(juce::Graphics& g, juce::Point<float> winCenter) {
    // 0=Tri (BL), 1=DownSaw (ML), 2=Square (TL), 3=Stepped S&H (TR), 4=Smooth Rand (MR), 5=Special (BR)
    const float rowY[3] = { winCenter.y + 12.5f, winCenter.y, winCenter.y - 12.5f };
    const float xL = winCenter.x - 24.5f;
    const float xR = winCenter.x + 24.5f;
    const float iw = 15.0f;
    const float ih = 6.2f;
    g.setColour(juce::Colour(Palette::kInkWhite));
    const juce::PathStrokeType st(1.4f, juce::PathStrokeType::mitered, juce::PathStrokeType::rounded);

    // 0: Triangle (bottom-left)
    {
        juce::Path p;
        p.startNewSubPath(xL - iw * 0.5f, rowY[0]);
        p.lineTo(xL - iw * 0.25f, rowY[0] - ih * 0.5f);
        p.lineTo(xL + iw * 0.25f, rowY[0] + ih * 0.5f);
        p.lineTo(xL + iw * 0.5f, rowY[0]);
        g.strokePath(p, st);
    }
    // 1: Downward Saw (mid-left)
    {
        juce::Path p;
        p.startNewSubPath(xL - iw * 0.5f, rowY[1] - ih * 0.48f);
        p.lineTo(xL, rowY[1] + ih * 0.48f);
        p.lineTo(xL, rowY[1] - ih * 0.48f);
        p.lineTo(xL + iw * 0.5f, rowY[1] + ih * 0.48f);
        g.strokePath(p, st);
    }
    // 2: Square (top-left)
    {
        juce::Path p;
        p.startNewSubPath(xL - iw * 0.5f, rowY[2] + ih * 0.45f);
        p.lineTo(xL - iw * 0.28f, rowY[2] + ih * 0.45f);
        p.lineTo(xL - iw * 0.28f, rowY[2] - ih * 0.45f);
        p.lineTo(xL + iw * 0.22f, rowY[2] - ih * 0.45f);
        p.lineTo(xL + iw * 0.22f, rowY[2] + ih * 0.45f);
        p.lineTo(xL + iw * 0.5f, rowY[2] + ih * 0.45f);
        g.strokePath(p, st);
    }
    // 3: Stepped S&H (top-right)
    {
        juce::Path p;
        p.startNewSubPath(xR - iw * 0.5f, rowY[2] + ih * 0.35f);
        p.lineTo(xR - iw * 0.18f, rowY[2] + ih * 0.35f);
        p.lineTo(xR - iw * 0.18f, rowY[2] - ih * 0.48f);
        p.lineTo(xR + iw * 0.18f, rowY[2] - ih * 0.48f);
        p.lineTo(xR + iw * 0.18f, rowY[2] + ih * 0.10f);
        p.lineTo(xR + iw * 0.5f, rowY[2] + ih * 0.10f);
        g.strokePath(p, st);
    }
    // 4: Smooth Random (mid-right)
    {
        juce::Path p;
        p.startNewSubPath(xR - iw * 0.5f, rowY[1] + ih * 0.3f);
        p.cubicTo(xR - iw * 0.22f, rowY[1] - ih * 0.72f, xR + iw * 0.05f, rowY[1] + ih * 0.72f,
                  xR + iw * 0.5f, rowY[1] - ih * 0.35f);
        g.strokePath(p, st);
    }
    // 5: Special 3-peak (bottom-right)
    {
        juce::Path p;
        for (int i = 0; i <= 16; ++i) {
            const float u = float(i) / 16.0f;
            const float a = 6.2831853f * u;
            const float y = (std::sin(a) + 0.5f * std::sin(2.0f * a) + std::sin(3.0f * a)) / 2.02f;
            const float xx = xR - iw * 0.5f + u * iw;
            const float yy = rowY[0] - y * ih * 0.52f;
            if (i == 0) p.startNewSubPath(xx, yy);
            if (i > 0) p.lineTo(xx, yy);
        }
        g.strokePath(p, st);
    }
}

void drawOscWaveIcons(juce::Graphics& g, juce::Point<float> winCenter) {
    // 0=Saw (BL), 1=Pulse (ML), 2=Tri (TL), 3=Sine (TR), 4=Noise (MR), 5=Dual Sine (BR)
    const float rowY[3] = { winCenter.y + 12.5f, winCenter.y, winCenter.y - 12.5f };
    const float xL = winCenter.x - 24.5f;
    const float xR = winCenter.x + 24.5f;
    const float iw = 15.0f;
    const float ih = 6.2f;
    g.setColour(juce::Colour(Palette::kInkWhite));
    const juce::PathStrokeType st(1.4f, juce::PathStrokeType::mitered, juce::PathStrokeType::rounded);

    // 0: Sawtooth (bottom-left)
    {
        juce::Path p;
        p.startNewSubPath(xL - iw * 0.5f, rowY[0] + ih * 0.48f);
        p.lineTo(xL, rowY[0] - ih * 0.48f);
        p.lineTo(xL, rowY[0] + ih * 0.48f);
        p.lineTo(xL + iw * 0.5f, rowY[0] - ih * 0.48f);
        g.strokePath(p, st);
    }
    // 1: Pulse (mid-left)
    {
        juce::Path p;
        p.startNewSubPath(xL - iw * 0.5f, rowY[1] + ih * 0.45f);
        p.lineTo(xL - iw * 0.30f, rowY[1] + ih * 0.45f);
        p.lineTo(xL - iw * 0.30f, rowY[1] - ih * 0.45f);
        p.lineTo(xL + iw * 0.08f, rowY[1] - ih * 0.45f);
        p.lineTo(xL + iw * 0.08f, rowY[1] + ih * 0.45f);
        p.lineTo(xL + iw * 0.5f, rowY[1] + ih * 0.45f);
        g.strokePath(p, st);
    }
    // 2: Triangle (top-left)
    {
        juce::Path p;
        p.startNewSubPath(xL - iw * 0.5f, rowY[2]);
        p.lineTo(xL - iw * 0.25f, rowY[2] - ih * 0.5f);
        p.lineTo(xL + iw * 0.25f, rowY[2] + ih * 0.5f);
        p.lineTo(xL + iw * 0.5f, rowY[2]);
        g.strokePath(p, st);
    }
    // 3: Sine (top-right)
    {
        juce::Path p;
        for (int i = 0; i <= 12; ++i) {
            const float u = float(i) / 12.0f;
            const float xx = xR - iw * 0.5f + u * iw;
            const float yy = rowY[2] - std::sin(6.2831853f * u) * ih * 0.52f;
            if (i == 0) p.startNewSubPath(xx, yy);
            if (i > 0) p.lineTo(xx, yy);
        }
        g.strokePath(p, st);
    }
    // 4: Noise (mid-right)
    {
        static constexpr float kNoiseY[7] = { 0.20f, -0.48f, 0.42f, -0.38f, 0.50f, -0.44f, 0.15f };
        juce::Path p;
        for (int i = 0; i < 7; ++i) {
            const float xx = xR - iw * 0.5f + (float(i) / 6.0f) * iw;
            const float yy = rowY[1] + kNoiseY[i] * ih;
            if (i == 0) p.startNewSubPath(xx, yy);
            if (i > 0) p.lineTo(xx, yy);
        }
        g.strokePath(p, st);
    }
    // 5: Dual Sine (bottom-right)
    {
        for (int k = 0; k < 2; ++k) {
            const float yOff = (k == 0) ? -ih * 0.28f : ih * 0.28f;
            juce::Path p;
            for (int i = 0; i <= 10; ++i) {
                const float u = float(i) / 10.0f;
                const float xx = xR - iw * 0.5f + u * iw;
                const float yy = rowY[0] + yOff - std::sin(6.2831853f * u) * ih * 0.26f;
                if (i == 0) p.startNewSubPath(xx, yy);
                if (i > 0) p.lineTo(xx, yy);
            }
            g.strokePath(p, juce::PathStrokeType(1.2f));
        }
    }
}

void drawMultiFilterIcons(juce::Graphics& g, juce::Point<float> winCenter) {
    // 6 miniature white Multi-Filter response graphs:
    // Left (BL->TL): 0=LP+BP Par, 1=LP+HP Par, 2=HP+LP Ser
    // Right (TR->BR): 3=BP+BP Par, 4=Multi Peak, 5=Multi Notch
    const float rowY[3] = { winCenter.y + 12.5f, winCenter.y, winCenter.y - 12.5f };
    const float xL = winCenter.x - 24.5f;
    const float xR = winCenter.x + 24.5f;
    const float iw = 15.0f;
    const float ih = 6.2f;
    g.setColour(juce::Colour(Palette::kInkWhite));
    const juce::PathStrokeType st(1.3f, juce::PathStrokeType::mitered, juce::PathStrokeType::rounded);

    // 0 (BL): LP + BP Parallel
    {
        juce::Path p;
        p.startNewSubPath(xL - iw * 0.5f, rowY[0] - ih * 0.42f);
        p.lineTo(xL - iw * 0.12f, rowY[0] - ih * 0.42f);
        p.lineTo(xL + iw * 0.08f, rowY[0] + ih * 0.45f);
        p.lineTo(xL + iw * 0.28f, rowY[0] - ih * 0.42f);
        p.lineTo(xL + iw * 0.5f, rowY[0] + ih * 0.45f);
        g.strokePath(p, st);
    }
    // 1 (ML): LP + HP Parallel (wide notch)
    {
        juce::Path p;
        p.startNewSubPath(xL - iw * 0.5f, rowY[1] - ih * 0.42f);
        p.lineTo(xL - iw * 0.22f, rowY[1] - ih * 0.42f);
        p.lineTo(xL, rowY[1] + ih * 0.45f);
        p.lineTo(xL + iw * 0.22f, rowY[1] - ih * 0.42f);
        p.lineTo(xL + iw * 0.5f, rowY[1] - ih * 0.42f);
        g.strokePath(p, st);
    }
    // 2 (TL): HP + LP Series (flat-top bandpass)
    {
        juce::Path p;
        p.startNewSubPath(xL - iw * 0.5f, rowY[2] + ih * 0.45f);
        p.lineTo(xL - iw * 0.22f, rowY[2] - ih * 0.42f);
        p.lineTo(xL + iw * 0.22f, rowY[2] - ih * 0.42f);
        p.lineTo(xL + iw * 0.5f, rowY[2] + ih * 0.45f);
        g.strokePath(p, st);
    }
    // 3 (TR): BP + BP Parallel (dual peak)
    {
        juce::Path p;
        p.startNewSubPath(xR - iw * 0.5f, rowY[2] + ih * 0.45f);
        p.lineTo(xR - iw * 0.24f, rowY[2] - ih * 0.45f);
        p.lineTo(xR, rowY[2] + ih * 0.35f);
        p.lineTo(xR + iw * 0.24f, rowY[2] - ih * 0.45f);
        p.lineTo(xR + iw * 0.5f, rowY[2] + ih * 0.45f);
        g.strokePath(p, st);
    }
    // 4 (MR): Multi Peak (3 resonant peaks)
    {
        juce::Path p;
        p.startNewSubPath(xR - iw * 0.5f, rowY[1] + ih * 0.40f);
        p.lineTo(xR - iw * 0.33f, rowY[1] - ih * 0.45f);
        p.lineTo(xR - iw * 0.16f, rowY[1] + ih * 0.35f);
        p.lineTo(xR, rowY[1] - ih * 0.45f);
        p.lineTo(xR + iw * 0.16f, rowY[1] + ih * 0.35f);
        p.lineTo(xR + iw * 0.33f, rowY[1] - ih * 0.45f);
        p.lineTo(xR + iw * 0.5f, rowY[1] + ih * 0.40f);
        g.strokePath(p, st);
    }
    // 5 (BR): Multi Notch (3 dips)
    {
        juce::Path p;
        p.startNewSubPath(xR - iw * 0.5f, rowY[0] - ih * 0.40f);
        p.lineTo(xR - iw * 0.33f, rowY[0] + ih * 0.45f);
        p.lineTo(xR - iw * 0.16f, rowY[0] - ih * 0.35f);
        p.lineTo(xR, rowY[0] + ih * 0.45f);
        p.lineTo(xR + iw * 0.16f, rowY[0] - ih * 0.35f);
        p.lineTo(xR + iw * 0.33f, rowY[0] + ih * 0.45f);
        p.lineTo(xR + iw * 0.5f, rowY[0] - ih * 0.40f);
        g.strokePath(p, st);
    }
}

void drawExpCurveIcon(juce::Graphics& g, juce::Point<float> c) {
    juce::Path p;
    p.startNewSubPath(c.x - 5.5f, c.y + 3.2f);
    p.quadraticTo(c.x + 1.8f, c.y + 3.0f, c.x + 5.5f, c.y - 3.4f);
    g.setColour(juce::Colour(Palette::kInkShiftGrey));
    g.strokePath(p, juce::PathStrokeType(1.3f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

void drawAdsrIcon(juce::Graphics& g, juce::Point<float> c, bool inverted) {
    const float w = 22.0f;
    const float h = 10.0f;
    const float dir = inverted ? -1.0f : 1.0f;
    const float yBase = c.y + dir * h * 0.45f;
    const float yPeak = c.y - dir * h * 0.45f;
    const float ySus  = c.y - dir * h * 0.05f;
    juce::Path p;
    p.startNewSubPath(c.x - w * 0.5f, yBase);
    p.lineTo(c.x - w * 0.25f, yPeak);
    p.lineTo(c.x, ySus);
    p.lineTo(c.x + w * 0.25f, ySus);
    p.lineTo(c.x + w * 0.5f, yBase);
    g.setColour(inverted ? juce::Colour(Palette::kInkShiftGrey) : juce::Colour(Palette::kInkWhite).withAlpha(0.88f));
    g.strokePath(p, juce::PathStrokeType(1.35f, juce::PathStrokeType::mitered, juce::PathStrokeType::rounded));
}

void drawFilterCutoffIcon(juce::Graphics& g, juce::Point<float> c) {
    juce::Path p;
    p.startNewSubPath(c.x - 7.0f, c.y - 3.2f);
    p.lineTo(c.x + 1.0f, c.y - 3.2f);
    p.lineTo(c.x + 7.0f, c.y + 4.0f);
    g.setColour(juce::Colour(Palette::kInkWhite).withAlpha(0.85f));
    g.strokePath(p, juce::PathStrokeType(1.35f));
}

void drawFilterResIcon(juce::Graphics& g, juce::Point<float> c) {
    juce::Path p;
    p.startNewSubPath(c.x - 8.0f, c.y + 2.5f);
    p.lineTo(c.x - 2.0f, c.y + 2.5f);
    p.lineTo(c.x, c.y - 4.8f);
    p.lineTo(c.x + 2.8f, c.y + 4.2f);
    p.lineTo(c.x + 8.0f, c.y + 4.2f);
    g.setColour(juce::Colour(Palette::kInkWhite).withAlpha(0.85f));
    g.strokePath(p, juce::PathStrokeType(1.35f));
}

void drawNoiseFilterIcons(juce::Graphics& g, juce::Point<float> knobCenter, float r) {
    g.setColour(juce::Colour(Palette::kInkShiftGrey));
    const juce::PathStrokeType st(1.3f);
    // LP at 8 o'clock
    {
        const float cx = knobCenter.x - r * 1.15f;
        const float cy = knobCenter.y + r * 0.65f;
        juce::Path p;
        p.startNewSubPath(cx - 4.0f, cy - 2.2f);
        p.lineTo(cx, cy - 2.2f);
        p.lineTo(cx + 4.0f, cy + 2.8f);
        g.strokePath(p, st);
    }
    // BP at 12 o'clock
    {
        const float cx = knobCenter.x;
        const float cy = knobCenter.y - r * 1.18f;
        juce::Path p;
        p.startNewSubPath(cx - 4.5f, cy + 2.4f);
        p.lineTo(cx, cy - 2.8f);
        p.lineTo(cx + 4.5f, cy + 2.4f);
        g.strokePath(p, st);
    }
    // HP at 4 o'clock
    {
        const float cx = knobCenter.x + r * 1.15f;
        const float cy = knobCenter.y + r * 0.65f;
        juce::Path p;
        p.startNewSubPath(cx - 4.0f, cy + 2.8f);
        p.lineTo(cx, cy - 2.2f);
        p.lineTo(cx + 4.0f, cy - 2.2f);
        g.strokePath(p, st);
    }
}

void drawVibratoIcon(juce::Graphics& g, juce::Point<float> c) {
    juce::Path p;
    const float w = 28.0f;
    for (int i = 0; i <= 24; ++i) {
        const float u = float(i) / 24.0f;
        const float xx = c.x - w * 0.5f + u * w;
        const float yy = c.y - std::sin(u * 18.84955f) * (2.0f + u * 4.2f);
        if (i == 0) p.startNewSubPath(xx, yy);
        if (i > 0) p.lineTo(xx, yy);
    }
    g.setColour(juce::Colour(Palette::kInkWhite).withAlpha(0.75f));
    g.strokePath(p, juce::PathStrokeType(1.35f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

void drawSevenSegDigit(juce::Graphics& g, juce::Rectangle<float> r, uint8_t rawActiveLow) {
    const uint8_t on = static_cast<uint8_t>(~rawActiveLow);
    const float x = r.getX(), y = r.getY(), w = r.getWidth(), h = r.getHeight();
    const float t = std::max(2.3f, w * 0.18f);
    const float hm = h * 0.5f;
    const float gap = 1.0f;

    auto makeHoriz = [&](float sx, float sy, float sw) {
        juce::Path p;
        const float hh = t * 0.5f;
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
        const float hw = t * 0.5f;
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
        makeHoriz(x + t * 0.5f + gap, y, w - t - gap * 2.0f),
        makeVert(x + w - t, y + t * 0.5f + gap, hm - t * 0.5f - gap * 1.5f),
        makeVert(x + w - t, y + hm + gap * 0.5f, hm - t * 0.5f - gap * 1.5f),
        makeHoriz(x + t * 0.5f + gap, y + h - t, w - t - gap * 2.0f),
        makeVert(x, y + hm + gap * 0.5f, hm - t * 0.5f - gap * 1.5f),
        makeVert(x, y + t * 0.5f + gap, hm - t * 0.5f - gap * 1.5f),
        makeHoriz(x + t * 0.5f + gap, y + hm - t * 0.5f, w - t - gap * 2.0f)
    };

    // Subtle 5-deg hardware italic slant matching real Clavia LED digit geometry
    const auto slant = juce::AffineTransform::shear(-0.085f, 0.0f)
                           .translated(r.getCentreY() * 0.085f, 0.0f);

    for (int i = 0; i < 7; ++i) {
        juce::Path s = segs[i];
        s.applyTransform(slant);
        const bool lit = (on & (1u << i)) != 0;
        if (!lit) {
            g.setColour(juce::Colour(0xFF3A141Bu));
            g.fillPath(s);
            continue;
        }
        g.setColour(juce::Colour(Palette::kLedRedHalo).withAlpha(0.38f));
        g.strokePath(s, juce::PathStrokeType(4.0f));
        g.setColour(juce::Colour(Palette::kLedRedCore));
        g.fillPath(s);
        g.setColour(juce::Colour(Palette::kLedRedHot).withAlpha(0.55f));
        g.strokePath(s, juce::PathStrokeType(0.8f));
    }

    const bool dotOn = (on & 0x80u) != 0;
    const float dotX = x + w + 2.4f;
    const float dotY = y + h - t * 0.55f;
    if (dotOn) {
        g.setColour(juce::Colour(Palette::kLedRedHalo).withAlpha(0.42f));
        g.fillEllipse(dotX - t, dotY - t, t * 2.0f, t * 2.0f);
        g.setColour(juce::Colour(Palette::kLedRedCore));
        g.fillEllipse(dotX - t * 0.45f, dotY - t * 0.45f, t * 0.9f, t * 0.9f);
        return;
    }
    g.setColour(juce::Colour(0xFF3A141Bu));
    g.fillEllipse(dotX - t * 0.45f, dotY - t * 0.45f, t * 0.9f, t * 0.9f);
}

void drawHd44780Lcd(juce::Graphics& g, juce::Rectangle<float> bezelBounds,
                    const std::array<uint8_t, 16>& raw0,
                    const std::array<uint8_t, 16>& raw1,
                    const std::array<uint8_t, 64>& cgram,
                    bool romLoaded) {
    // Signature Nord Lead 3 thick chamfered Signal-Red bezel around the backlit green LCD
    g.setColour(juce::Colours::black.withAlpha(0.48f));
    g.fillRoundedRectangle(bezelBounds.translated(1.5f, 2.2f), 6.0f);

    juce::ColourGradient bezelGrad(juce::Colour(Palette::kNordRedHi), bezelBounds.getX(), bezelBounds.getY(),
                                   juce::Colour(Palette::kNordRedLo), bezelBounds.getRight(), bezelBounds.getBottom(), false);
    g.setGradientFill(bezelGrad);
    g.fillRoundedRectangle(bezelBounds, 6.0f);
    g.setColour(juce::Colours::white.withAlpha(0.28f));
    g.drawRoundedRectangle(bezelBounds.reduced(0.6f), 6.0f, 1.1f);

    const auto recess = bezelBounds.reduced(7.5f, 7.5f);
    g.setColour(juce::Colour(0xFF0A0D09u));
    g.fillRoundedRectangle(recess, 3.2f);

    const auto screen = recess.reduced(3.0f);
    juce::ColourGradient bl(juce::Colour(Palette::kLcdGlassHi),
                            screen.getCentreX(), screen.getCentreY(),
                            juce::Colour(Palette::kLcdGlassLo),
                            screen.getX(), screen.getY(), true);
    g.setGradientFill(bl);
    g.fillRoundedRectangle(screen, 2.2f);

    if (!romLoaded) {
        g.setColour(juce::Colour(Palette::kLcdPixelOn));
        g.setFont(makeFont(Face::Mono, 13.5f));
        g.drawText("NO ROM LOADED", screen.withHeight(screen.getHeight() * 0.52f), juce::Justification::centred);
        g.setFont(makeFont(Face::ArchivoSemi, 11.0f));
        g.drawText("Click Load ROM or Drop OS .zip",
                   screen.withY(screen.getY() + screen.getHeight() * 0.46f).withHeight(screen.getHeight() * 0.50f),
                   juce::Justification::centred);
    }

    if (romLoaded) {
        const auto inner = screen.reduced(8.0f, 7.0f);
        const float cellW = inner.getWidth() / 16.0f;
        const float cellH = inner.getHeight() / 2.0f;
        const float pxW   = (cellW - 2.3f) / 5.0f;
        const float pxH   = (cellH - 3.6f) / 8.0f;

        for (int row = 0; row < 2; ++row) {
            const auto& line = (row == 0) ? raw0 : raw1;
            for (int col = 0; col < 16; ++col) {
                const auto glyph = getHd44780Glyph(line[size_t(col)], cgram);
                const float cx = inner.getX() + float(col) * cellW + 1.0f;
                const float cy = inner.getY() + float(row) * cellH + 1.8f;
                for (int r = 0; r < 8; ++r) {
                    for (int c = 0; c < 5; ++c) {
                        const bool lit = (glyph[size_t(r)] & (1u << (4 - c))) != 0;
                        g.setColour(juce::Colour(lit ? Palette::kLcdPixelOn : Palette::kLcdPixelOff));
                        g.fillRect(cx + float(c) * pxW, cy + float(r) * pxH, pxW - 0.45f, pxH - 0.45f);
                    }
                }
            }
        }
    }

    // Inner glass cast shadow + faint diagonal studio reflection
    g.setColour(juce::Colours::black.withAlpha(0.32f));
    g.drawRoundedRectangle(screen, 2.2f, 1.5f);
    juce::ColourGradient glass(juce::Colours::white.withAlpha(0.11f), screen.getX(), screen.getY(),
                               juce::Colours::transparentWhite, screen.getX(), screen.getY() + screen.getHeight() * 0.44f, false);
    g.setGradientFill(glass);
    g.fillRect(screen.getX(), screen.getY(), screen.getWidth(), screen.getHeight() * 0.44f);
}

void drawWoodenPitchStick(juce::Graphics& g, juce::Rectangle<float> b, float normMinus1To1, bool dragging) {
    // Authentic Clavia Nord Lead 3 VERTICAL sculpted Scandinavian honey-beech Pitch Stick
    // protruding from a deep recessed horizontal black slot and tilting/deflecting left/right
    const float slotW = std::min(b.getWidth() - 4.0f, 96.0f);
    const float slotH = 26.0f;
    const juce::Rectangle<float> slotFrame(b.getCentreX() - slotW * 0.5f, b.getCentreY() + 14.0f, slotW, slotH);

    // Outer recessed milled aluminum bezel around horizontal travel slot
    g.setColour(juce::Colour(0xFF0A0C10u));
    g.fillRoundedRectangle(slotFrame.expanded(2.0f), 5.0f);
    g.setColour(juce::Colours::white.withAlpha(0.16f));
    g.drawRoundedRectangle(slotFrame.expanded(2.0f), 5.0f, 0.9f);

    juce::ColourGradient slotGrad(juce::Colour(0xFF020305u), slotFrame.getX(), slotFrame.getY(),
                                  juce::Colour(0xFF181B22u), slotFrame.getX(), slotFrame.getBottom(), false);
    g.setGradientFill(slotGrad);
    g.fillRoundedRectangle(slotFrame, 3.5f);

    // Subtle brass center-zero tick & delicate left/right deflection chevrons below slot
    const float tickY = slotFrame.getBottom() + 7.5f;
    g.setColour(juce::Colour(Palette::kAmber).withAlpha(0.82f));
    g.fillRect(b.getCentreX() - 0.9f, tickY - 3.5f, 1.8f, 7.0f);

    g.setColour(juce::Colour(Palette::kInkMuted).withAlpha(0.55f));
    juce::Path arrL, arrR;
    arrL.addTriangle(slotFrame.getX() + 2.0f, tickY, slotFrame.getX() + 7.5f, tickY - 3.0f, slotFrame.getX() + 7.5f, tickY + 3.0f);
    arrR.addTriangle(slotFrame.getRight() - 2.0f, tickY, slotFrame.getRight() - 7.5f, tickY - 3.0f, slotFrame.getRight() - 7.5f, tickY + 3.0f);
    g.fillPath(arrL);
    g.fillPath(arrR);

    // Sculpted vertical Scandinavian beechwood paddle geometry (taller than wide, contoured hourglass waist)
    const float clamped = std::clamp(normMinus1To1, -1.0f, 1.0f);
    const float maxTravel = (slotW - 40.0f) * 0.44f;
    const float baseCx = slotFrame.getCentreX() + clamped * (maxTravel * 0.55f);
    const float topCx  = slotFrame.getCentreX() + clamped * maxTravel;
    const float baseY  = slotFrame.getBottom() - 2.5f;
    const float topY   = b.getY() + 6.0f;
    const float midY   = topY + (baseY - topY) * 0.48f;
    const float neckY  = slotFrame.getY() + 2.0f;

    auto makeStickPath = [&](float dx, float dy) {
        juce::Path p;
        // Flared wood shoulder seated inside horizontal slot -> contoured waist -> smooth sculpted top crown
        p.startNewSubPath(baseCx - 19.0f + dx, baseY + dy);
        p.lineTo(baseCx - 19.0f + dx, neckY + 4.5f + dy);
        p.quadraticTo(baseCx - 12.5f + dx, neckY + dy, baseCx - 11.4f + dx, midY + 4.0f + dy);
        p.quadraticTo(topCx - 10.6f + dx, topY + 14.0f + dy, topCx - 13.8f + dx, topY + 4.0f + dy);
        p.quadraticTo(topCx + dx, topY - 1.2f + dy, topCx + 13.8f + dx, topY + 4.0f + dy);
        p.quadraticTo(topCx + 10.6f + dx, topY + 14.0f + dy, baseCx + 11.4f + dx, midY + 4.0f + dy);
        p.quadraticTo(baseCx + 12.5f + dx, neckY + dy, baseCx + 19.0f + dx, neckY + 4.5f + dy);
        p.lineTo(baseCx + 19.0f + dx, baseY + dy);
        p.closeSubPath();
        return p;
    };

    // Grounded 3D cast shadow shifting realistically with stick deflection
    g.setColour(juce::Colours::black.withAlpha(0.56f));
    g.fillPath(makeStickPath(4.0f - clamped * 2.5f, 4.5f));

    const juce::Path woodPath = makeStickPath(0.0f, 0.0f);
    const auto woodBounds = woodPath.getBounds();

    // Warm golden Scandinavian beechwood body shading (lit from top-left, warmer deep amber at base)
    const uint32_t hiHex  = dragging ? 0xFFF5CC94u : 0xFFEBC286u;
    const uint32_t midHex = dragging ? 0xFFDC9E5Eu : 0xFFD29454u;
    const uint32_t loHex  = 0xFF8C5222u;
    juce::ColourGradient woodGrad(juce::Colour(hiHex), woodBounds.getX(), woodBounds.getY(),
                                  juce::Colour(loHex), woodBounds.getRight(), woodBounds.getBottom(), false);
    woodGrad.addColour(0.40, juce::Colour(midHex));
    woodGrad.addColour(0.76, juce::Colour(0xFFA86A32u));
    g.setGradientFill(woodGrad);
    g.fillPath(woodPath);

    // Sculpted concave thumb scoop & natural vertical beechwood grain clipped to stick silhouette
    g.saveState();
    g.reduceClipRegion(woodPath);

    // Fine vertical natural beechwood grain streaks
    for (int i = 0; i < 14; ++i) {
        const float u = float(i) / 13.0f;
        const float gxTop = topCx - 14.5f + u * 29.0f;
        const float gxBot = baseCx - 18.5f + u * 37.0f;
        g.setColour((i & 1) ? juce::Colour(0xFF663612u).withAlpha(0.22f)
                            : juce::Colour(0xFFFFE8C0u).withAlpha(0.17f));
        g.drawLine(gxTop, topY, gxBot, baseY, (i % 3 == 0) ? 1.25f : 0.9f);
    }

    // Smooth curved concave thumb cradle shading (organic wood dish, no harsh straight line)
    const juce::Rectangle<float> headScoop(topCx - 12.0f, topY + 1.5f, 24.0f, 28.0f);
    juce::ColourGradient scoopGrad(juce::Colour(0xFFFFEAC4u).withAlpha(0.46f), headScoop.getX(), headScoop.getY(),
                                   juce::Colour(0xFF7B441Au).withAlpha(0.32f), headScoop.getRight(), headScoop.getBottom(), false);
    scoopGrad.addColour(0.62, juce::Colours::transparentBlack);
    g.setGradientFill(scoopGrad);
    g.fillRoundedRectangle(headScoop, 8.0f);

    // Soft curved top lip catchlight & sculpted saddle contour highlight
    juce::Path crownHighlight;
    crownHighlight.startNewSubPath(topCx - 11.5f, topY + 2.8f);
    crownHighlight.quadraticTo(topCx, topY + 0.5f, topCx + 11.5f, topY + 2.8f);
    g.setColour(juce::Colour(0xFFFFF4DCu).withAlpha(0.55f));
    g.strokePath(crownHighlight, juce::PathStrokeType(1.4f));

    juce::Path saddleGlow;
    saddleGlow.startNewSubPath(topCx - 9.8f, topY + 27.5f);
    saddleGlow.quadraticTo(topCx, topY + 30.2f, topCx + 9.8f, topY + 27.5f);
    g.setColour(juce::Colour(0xFFFFE8C2u).withAlpha(0.32f));
    g.strokePath(saddleGlow, juce::PathStrokeType(1.6f));

    // Deep bevel shadow where flared wood shoulder enters recessed slot
    juce::ColourGradient slotDip(juce::Colours::transparentBlack, baseCx, neckY - 3.0f,
                                 juce::Colours::black.withAlpha(0.46f), baseCx, baseY, false);
    g.setGradientFill(slotDip);
    g.fillRect(woodBounds.getX(), neckY - 3.0f, woodBounds.getWidth(), baseY - neckY + 5.0f);
    g.restoreState();

    // Subtle crisp edge outline grounding wood against dark slate cheek
    g.setColour(juce::Colour(0xFF4E270Cu).withAlpha(0.78f));
    g.strokePath(woodPath, juce::PathStrokeType(1.0f));
}

void drawStoneModWheel(juce::Graphics& g, juce::Rectangle<float> b, float norm0To1, bool dragging) {
    // Authentic Clavia Nord Lead 3 speckled grey granite Stone Modulation Wheel
    g.setColour(juce::Colour(0xFF07090Cu));
    g.fillRoundedRectangle(b.expanded(1.5f), 8.0f);
    g.setColour(juce::Colours::white.withAlpha(0.16f));
    g.drawRoundedRectangle(b.expanded(1.5f), 8.0f, 0.95f);

    const auto wheel = b.reduced(4.0f, 4.5f);
    const float wRad = 6.5f;

    // Granite cylindrical wheel lighting (luminous convex crown, deep top/bottom roll-off into recess)
    const uint32_t peakHex = dragging ? 0xFFDEDFE4u : 0xFFCED2D8u;
    juce::ColourGradient cyl(juce::Colour(0xFF3E4249u), wheel.getX(), wheel.getY(),
                             juce::Colour(0xFF2B2E34u), wheel.getX(), wheel.getBottom(), false);
    cyl.addColour(0.16, juce::Colour(0xFF9EA3ACu));
    cyl.addColour(0.36, juce::Colour(peakHex));
    cyl.addColour(0.62, juce::Colour(0xFFA8ADB6u));
    cyl.addColour(0.86, juce::Colour(0xFF595E67u));
    g.setGradientFill(cyl);
    g.fillRoundedRectangle(wheel, wRad);

    // Horizontal cylindrical side curvature shading
    juce::ColourGradient sideGrad(juce::Colours::black.withAlpha(0.34f), wheel.getX(), wheel.getY(),
                                  juce::Colours::black.withAlpha(0.34f), wheel.getRight(), wheel.getY(), false);
    sideGrad.addColour(0.30, juce::Colours::white.withAlpha(0.18f));
    sideGrad.addColour(0.62, juce::Colours::transparentWhite);
    g.setGradientFill(sideGrad);
    g.fillRoundedRectangle(wheel, wRad);

    // Rich natural granite mineral speckles that scroll authentically with wheel rotation
    g.saveState();
    juce::Path clipP;
    clipP.addRoundedRectangle(wheel, wRad);
    g.reduceClipRegion(clipP);
    const float clamped = std::clamp(norm0To1, 0.0f, 1.0f);
    const float scrollY = (1.0f - clamped) * 72.0f;
    for (int i = 0; i < 160; ++i) {
        const uint32_t h = static_cast<uint32_t>(i * 747796405u + 2891336453u);
        const float fx = float(h & 255u) / 255.0f;
        const float fy = float((h >> 8) & 255u) / 255.0f;
        const float px = wheel.getX() + 1.2f + fx * (wheel.getWidth() - 2.4f);
        const float py = wheel.getY() + std::fmod(fy * wheel.getHeight() + scrollY, wheel.getHeight());
        const uint32_t kind = (h >> 16) & 3u;
        juce::Colour speck = juce::Colour(0xFF282B31u).withAlpha(0.45f);
        if (kind == 1u) speck = juce::Colours::white.withAlpha(0.36f);
        if (kind == 2u) speck = juce::Colour(0xFF565B64u).withAlpha(0.40f);
        g.setColour(speck);
        const float sz = (h & 0x40000u) ? 1.9f : 1.15f;
        g.fillEllipse(px, py, sz, sz);
    }

    // Iconic sculpted chamfered concave finger notch across the granite wheel
    const float markerY = wheel.getBottom() - 16.0f - clamped * (wheel.getHeight() - 32.0f);
    const juce::Rectangle<float> notch(wheel.getX() + 1.0f, markerY - 5.0f, wheel.getWidth() - 2.0f, 10.0f);
    juce::ColourGradient notchGrad(juce::Colour(0xFF22252Bu).withAlpha(0.72f), notch.getX(), notch.getY(),
                                   juce::Colours::white.withAlpha(0.42f), notch.getX(), notch.getBottom(), false);
    notchGrad.addColour(0.55, juce::Colour(0xFF60656Fu).withAlpha(0.55f));
    g.setGradientFill(notchGrad);
    g.fillRoundedRectangle(notch, 2.5f);

    // Crisp horizontal top & bottom bevel lines defining the tactile granite ridge
    g.setColour(juce::Colours::black.withAlpha(0.55f));
    g.fillRect(wheel.getX() + 1.5f, markerY - 5.2f, wheel.getWidth() - 3.0f, 1.4f);
    g.setColour(juce::Colours::white.withAlpha(0.68f));
    g.fillRect(wheel.getX() + 1.5f, markerY + 4.0f, wheel.getWidth() - 3.0f, 1.3f);
    g.restoreState();

    // Inner slot cast shadow at top and bottom of wheel opening
    juce::ColourGradient topLip(juce::Colours::black.withAlpha(0.62f), wheel.getX(), wheel.getY(),
                                juce::Colours::transparentBlack, wheel.getX(), wheel.getY() + 10.0f, false);
    g.setGradientFill(topLip);
    g.fillRoundedRectangle(wheel, wRad);

    g.setColour(juce::Colours::black.withAlpha(0.55f));
    g.drawRoundedRectangle(wheel, wRad, 0.9f);
}

void drawSegmentedMeter(juce::Graphics& g, juce::Rectangle<float> bounds, float level0To1, int numSegments) {
    const float lvl = std::clamp(level0To1, 0.0f, 1.0f);
    const int litCount = static_cast<int>(std::lround(lvl * float(numSegments)));
    const float gap = 1.8f;
    const float segW = (bounds.getWidth() - gap * float(numSegments - 1)) / float(numSegments);

    for (int i = 0; i < numSegments; ++i) {
        const float sx = bounds.getX() + float(i) * (segW + gap);
        const juce::Rectangle<float> sr(sx, bounds.getY(), segW, bounds.getHeight());
        const float frac = float(i) / float(std::max(1, numSegments - 1));
        uint32_t colHex = 0xFF42E678u;
        if (frac >= 0.65f) colHex = 0xFFFFB628u;
        if (frac >= 0.86f) colHex = 0xFFFF3428u;
        const juce::Colour onCol(colHex);
        g.setColour((i < litCount) ? onCol : onCol.withMultipliedAlpha(0.16f));
        g.fillRoundedRectangle(sr, 1.2f);
    }
}

void drawOscilloscope(juce::Graphics& g, juce::Rectangle<float> bounds,
                      const std::array<float, 256>& scopeL,
                      const std::array<float, 256>& scopeR,
                      float gainScale) {
    g.setColour(juce::Colour(0xFF080A0Du));
    g.fillRoundedRectangle(bounds, 4.0f);

    g.setColour(juce::Colour(0xFF1A2228u));
    g.drawHorizontalLine(int(bounds.getCentreY()), bounds.getX() + 2.0f, bounds.getRight() - 2.0f);
    for (int q = 1; q < 4; ++q) {
        const float vx = bounds.getX() + bounds.getWidth() * (float(q) * 0.25f);
        g.drawVerticalLine(int(vx), bounds.getY() + 2.0f, bounds.getBottom() - 2.0f);
    }

    juce::Path waveL, waveR;
    const float cy = bounds.getCentreY();
    const float amp = bounds.getHeight() * 0.44f;
    for (size_t i = 0; i < 256; ++i) {
        const float x = bounds.getX() + 2.0f + (float(i) / 255.0f) * (bounds.getWidth() - 4.0f);
        const float yL = cy - std::clamp(scopeL[i] * gainScale, -0.96f, 0.96f) * amp;
        const float yR = cy - std::clamp(scopeR[i] * gainScale, -0.96f, 0.96f) * amp;
        if (i == 0) {
            waveL.startNewSubPath(x, yL);
            waveR.startNewSubPath(x, yR);
            continue;
        }
        waveL.lineTo(x, yL);
        waveR.lineTo(x, yR);
    }

    g.setColour(juce::Colour(0xFFFF5244u).withAlpha(0.24f));
    g.strokePath(waveR, juce::PathStrokeType(3.0f, juce::PathStrokeType::curved));
    g.setColour(juce::Colour(0xFFFF6655u).withAlpha(0.78f));
    g.strokePath(waveR, juce::PathStrokeType(1.2f, juce::PathStrokeType::curved));

    g.setColour(juce::Colour(0xFF72F288u).withAlpha(0.26f));
    g.strokePath(waveL, juce::PathStrokeType(3.4f, juce::PathStrokeType::curved));
    g.setColour(juce::Colour(0xFF9BFF7Eu));
    g.strokePath(waveL, juce::PathStrokeType(1.4f, juce::PathStrokeType::curved));

    g.setColour(juce::Colours::white.withAlpha(0.14f));
    g.drawRoundedRectangle(bounds, 4.0f, 0.85f);
}

} // namespace nl3ui
