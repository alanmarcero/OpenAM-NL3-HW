// Headless verification & high-resolution PNG screenshot renderer for OpenAM-NL3-HW.
// Boots the real Clavia Nord Lead 3 OS v1.20 firmware (MC68331 + 6x Motorola DSP56362),
// initializes an audible patch via hardware Shift+Synth, shapes Filter 1 + Unison,
// plays a lush 5-note chord across multiple DSP56362 chips, and captures crisp PNGs.

#include "PluginEditor.h"
#include "PluginProcessor.h"

#include <cstdio>
#include <cstdlib>
#include <memory>

int main(int argc, char** argv) {
    juce::ScopedJuceInitialiser_GUI gui;
    juce::String mainOut = "docs/screenshots/opennl3-main.png";
    juce::String inspOut = "docs/screenshots/opennl3-inspector.png";
    juce::String romArg;

    int positional = 0;
    for (int i = 1; i < argc; ++i) {
        const juce::String arg(argv[i]);
        if (arg == "--rom" && i + 1 < argc) {
            romArg = argv[++i];
            continue;
        }
        if (positional == 0) mainOut = arg;
        if (positional == 1) inspOut = arg;
        ++positional;
    }

    if (romArg.isEmpty()) {
        if (const char* envRom = std::getenv("OPENNL3_ROM_PATH")) {
            romArg = envRom;
        }
    }

    OpenNl3Processor proc;
    if (romArg.isNotEmpty()) {
        const juce::File romFile(romArg);
        if (romFile.existsAsFile()) {
            proc.loadRomFromFile(romFile, false);
        }
    }

    proc.setPlayConfigDetails(0, 2, 48000.0, 512);
    proc.prepareToPlay(48000.0, 512);

    juce::AudioBuffer<float> buf(2, 512);
    auto pumpBlocks = [&](int numBlocks, juce::MidiBuffer* midi = nullptr) {
        for (int b = 0; b < numBlocks; ++b) {
            buf.clear();
            juce::MidiBuffer m;
            if (b == 0 && midi != nullptr) m = *midi;
            proc.processBlock(buf, m);
        }
    };

    // Sculpt a classic Nord Lead 3 supersaw/unison tone so LED rings & status LEDs glow vividly
    proc.setPanelButton(nl3::hw::BTN_UNISON, true);
    pumpBlocks(4);
    proc.setPanelButton(nl3::hw::BTN_UNISON, false);
    pumpBlocks(4);

    // Adjust Filter 1 Cutoff, Resonance, Env Amt, Osc Mix, LFO1, Amp Release, and Mod Wheel
    proc.setModWheel(0.42f);
    proc.setPitchStick(0.18f);
    proc.turnEncoder(nl3::hw::ENC_OSC_MIX, +26);
    proc.turnEncoder(nl3::hw::ENC_LFO1_RATE, +28);
    proc.turnEncoder(nl3::hw::ENC_LFO1_AMT, +16);
    proc.turnEncoder(nl3::hw::ENC_FLT_RES, +22);
    proc.turnEncoder(nl3::hw::ENC_FLT_ENV_AMT, +28);
    proc.turnEncoder(nl3::hw::ENC_AMP_REL, +22);
    proc.turnEncoder(nl3::hw::ENC_FLT1_FREQ, -28);
    pumpBlocks(30);

    // Play a lush 5-note Cm9 chord (C3, G3, Bb3, D4, G4) across multiple DSP56362 chips
    juce::MidiBuffer chord;
    static constexpr int kNotes[5] = { 48, 55, 58, 62, 67 };
    for (int n : kNotes) {
        chord.addEvent(juce::MidiMessage::noteOn(1, n, static_cast<juce::uint8>(104)), 0);
    }
    pumpBlocks(36, &chord);

    auto renderPng = [&](const juce::String& path, bool showInspector) -> bool {
        const auto st = proc.getUiState();
        std::printf("Snapshot [%s] (inspector=%d): ROM=%d LCD='%s' / '%s' 7Seg='%c%c%c' peakL=%.4f peakR=%.4f D0=%.3f D1=%.3f\n",
                    path.toRawUTF8(), showInspector ? 1 : 0, st.hw.romLoaded ? 1 : 0,
                    st.hw.lcdRow0.c_str(), st.hw.lcdRow1.c_str(),
                    st.hw.sevenSegChars[0], st.hw.sevenSegChars[1], st.hw.sevenSegChars[2],
                    st.hw.outputPeakL, st.hw.outputPeakR,
                    st.hw.dspActivity[0], st.hw.dspActivity[1]);

        std::unique_ptr<OpenNl3Editor> ed(static_cast<OpenNl3Editor*>(proc.createEditor()));
        ed->panel().setInspectorVisible(showInspector);
        const int w = nl3ui::Nl3Panel::kLogicalW;
        const int h = ed->panel().desiredLogicalHeight();
        ed->setSize(w, h);
        ed->panel().refreshState();

        if (ed->panel().encoderCount() != 26) {
            std::printf("ERROR: expected 26 encoders, got %zu\n", ed->panel().encoderCount());
            return false;
        }
        if (ed->panel().triWindowCount() != 10) {
            std::printf("ERROR: expected 10 2x3 LED windows, got %zu\n", ed->panel().triWindowCount());
            return false;
        }

        juce::Image img(juce::Image::ARGB, w, h, true);
        {
            juce::Graphics g(img);
            ed->paintEntireComponent(g, false);
        }

        const juce::File outFile = juce::File::getCurrentWorkingDirectory().getChildFile(path);
        outFile.getParentDirectory().createDirectory();
        juce::FileOutputStream fos(outFile);
        if (!fos.openedOk()) {
            std::printf("ERROR: failed to open %s\n", outFile.getFullPathName().toRawUTF8());
            return false;
        }
        fos.setPosition(0);
        fos.truncate();
        juce::PNGImageFormat png;
        const bool ok = png.writeImageToStream(img, fos);
        std::printf("Wrote screenshot (%dx%d): %s [%s]\n",
                    img.getWidth(), img.getHeight(), outFile.getFullPathName().toRawUTF8(),
                    ok ? "OK" : "FAIL");
        return ok;
    };

    const bool ok1 = renderPng(mainOut, false);
    const bool ok2 = renderPng(inspOut, true);
    return (ok1 && ok2) ? 0 : 1;
}
