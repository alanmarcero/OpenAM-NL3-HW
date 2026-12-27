// Headless verification & high-resolution PNG screenshot renderer for OpenAM-NL3-HW.
#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "suite/MidiOutFramer.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>

namespace {

OpenNl3Processor::UiState makeDemoState() {
    OpenNl3Processor::UiState st;
    st.hw.romLoaded = true;
    st.hw.booted = true;
    st.hw.allDspsRunning = true;
    st.hw.romVersion = "OS v1.20";
    st.hw.lcdRow0 = "1:01 ClassicPad ";
    st.hw.lcdRow1 = "A:Lead  B:Pad   ";
    for (size_t i = 0; i < 16; ++i) {
        st.hw.lcdRaw0[i] = static_cast<uint8_t>(st.hw.lcdRow0[i]);
        st.hw.lcdRaw1[i] = static_cast<uint8_t>(st.hw.lcdRow1[i]);
    }
    st.hw.sevenSegRaw = { 0xC0u, 0xF9u, 0xC0u };
    st.hw.sevenSegChars = { '0', '1', '0' };
    st.hw.ledBytes.fill(0xFFu);
    auto lightLed = [&](uint16_t id) {
        const uint32_t b = id >> 3;
        if (b < 84) st.hw.ledBytes[b] &= static_cast<uint8_t>(~(1u << (id & 7u)));
    };
    lightLed(nl3::hw::LED_SLOT_A);
    lightLed(nl3::hw::LED_UNISON);
    lightLed(nl3::hw::LED_OCT_0);
    lightLed(nl3::hw::LED_FLT_SLOPE_24);
    st.masterLevel = 0.90f;
    st.arpRate = 0.45f;
    st.glideRate = 0.18f;
    st.unisonAmt = 0.42f;
    st.modWheel = 0.42f;
    st.pitchStick = 0.18f;
    st.peakL = 0.62f;
    st.peakR = 0.58f;
    st.hw.outputPeakL = 0.24f;
    st.hw.outputPeakR = 0.22f;
    st.hw.dacMeters = { 0.22f, 0.20f, 0.16f, 0.14f };
    st.hw.dspActivity = { 0.18f, 0.15f, 0.12f, 0.08f, 0.04f, 0.02f };
    for (int n : { 48, 55, 58, 62, 67 }) st.heldNotes[size_t(n)] = true;
    for (size_t i = 0; i < 256; ++i) {
        const float t = float(i) / 255.0f;
        st.hw.scopeL[i] = 0.18f * std::sin(t * 25.1327f) + 0.08f * std::sin(t * 50.2655f);
        st.hw.scopeR[i] = 0.17f * std::sin(t * 25.1327f + 0.4f) + 0.07f * std::cos(t * 50.2655f);
    }
    return st;
}

int runAutomatedChecks() {
    int fails = 0;
    auto check = [&](bool cond, const char* msg) {
        if (!cond) {
            std::printf("FAIL: %s\n", msg);
            ++fails;
        }
    };

    // 1. Real program exposure + thread-safe state round-trip (even without userFlashGz)
    {
        OpenNl3Processor p1;
        p1.prepareToPlay(48000.0, 256);
        check(p1.getNumPrograms() == 128, "getNumPrograms returns 128 real programs");
        check(p1.getCurrentProgram() == 0, "Fresh startup current program is 0");
        check(p1.getProgramName(0).contains("BA Andy Moor"), "Fresh startup program 0 is 'BA Andy Moor'");
        // Program 0 values differ from the defaults.
        const bool romLoaded = p1.getUiState().hw.romLoaded;
        auto& oscMod = *p1.apvts().getRawParameterValue("oscMod");
        check(!romLoaded || (*p1.apvts().getRawParameterValue("oscMix") == 16.0f && oscMod == 66.0f
                             && *p1.apvts().getRawParameterValue("flt1Freq") == 83.0f),
              "Fresh program 0 shows its stored Osc Mix, Osc Mod Amount and Filter 1 Freq");
        const juce::String secondBundled = p1.patchManager().banks()[0].patches[1].name;
        p1.setCurrentProgram(1);
        check(p1.getCurrentProgram() == 1 && p1.getProgramName(1) == secondBundled,
              "setCurrentProgram(1) stays in Alan M: NL3 rev3 bank");
        auto* oscModParam = p1.apvts().getParameter("oscMod");
        oscModParam->setValueNotifyingHost(oscModParam->convertTo0to1(20.0f));
        juce::MemoryBlock bundledState;
        p1.getStateInformation(bundledState);
        p1.midiCc().setLocked("oscMod", true);
        p1.setCurrentProgram(0);
        check(!romLoaded || oscMod == 20.0f, "A locked Osc Mod Amount keeps its value across a program change");
        p1.midiCc().setLocked("oscMod", false);

        p1.selectBankAndProgram(3, 42);
        check(p1.getProgramName(42) == "B4-043", "selectBankAndProgram(3, 42) switches to B4-043");
        p1.setMasterLevel(0.72f);
        p1.setArpRate(0.61f);
        p1.setGlideRate(0.33f);
        p1.setUnisonAmt(0.84f);

        auto ext = p1.getExtendedSettings();
        ext.rt.ignoreProgramChange = true;
        ext.rt.midiChannelFilter = 2;
        ext.rt.turboMidi = false;
        p1.applyExtendedSettings(ext);

        juce::AudioBuffer<float> buf(2, 256);
        juce::MidiBuffer midi;
        p1.processBlock(buf, midi);

        juce::MemoryBlock state;
        p1.getStateInformation(state);
        check(state.getSize() > 64, "State serialization non-empty");

        OpenNl3Processor p2;
        p2.prepareToPlay(48000.0, 256);
        p2.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
        buf.clear();
        midi.clear();
        p2.processBlock(buf, midi);

        const auto st = p2.getUiState();
        check(p2.getCurrentProgram() == 42, "Current program restored");
        check(st.currentBank == 3, "Current bank restored");
        check(p2.getProgramName(42) == "B4-043", "Hardware bank program name B4-043 restored");
        check(std::abs(st.masterLevel - 0.72f) < 0.01f, "masterLevel restored under mutex");
        check(std::abs(st.arpRate - 0.61f) < 0.01f, "arpRate restored under mutex");
        check(std::abs(st.glideRate - 0.33f) < 0.01f, "glideRate restored under mutex");
        check(std::abs(st.unisonAmt - 0.84f) < 0.01f, "unisonAmt restored under mutex");
        check(p2.getExtendedSettings().rt.ignoreProgramChange == true, "ExtendedSettings restored");

        // Regression: lockMasterSection preserves master volume & limiter across setStateInformation()
        auto lockExt = p2.getExtendedSettings();
        lockExt.rt.lockMasterSection = true;
        lockExt.rt.masterVolumeDb = -5.5f;
        lockExt.rt.limiterMode = 2;
        p2.applyExtendedSettings(lockExt);
        p2.setMasterLevel(0.37f);
        p2.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
        buf.clear();
        midi.clear();
        p2.processBlock(buf, midi);
        const auto lockedSt = p2.getUiState();
        const auto afterExt = p2.getExtendedSettings();
        check(afterExt.rt.lockMasterSection
                  && std::abs(afterExt.rt.masterVolumeDb - (-5.5f)) < 0.01f
                  && afterExt.rt.limiterMode == 2
                  && std::abs(lockedSt.masterLevel - 0.37f) < 0.01f,
              "lockMasterSection preserves master volume & limiter across setStateInformation()");

        // Regression: pastePatchFromClipboard preserves locked masterLevel & locked parameters
        p2.setMasterLevel(0.88f);
        p2.copyPatchToClipboard();
        p2.setMasterLevel(0.24f);
        p2.setArpRate(0.73f);
        p2.midiCc().setLocked("arpRate", true);
        p2.pastePatchFromClipboard();
        buf.clear();
        midi.clear();
        p2.processBlock(buf, midi);
        const auto pastedSt = p2.getUiState();
        check(std::abs(pastedSt.masterLevel - 0.24f) < 0.01f && std::abs(pastedSt.arpRate - 0.73f) < 0.01f,
              "pastePatchFromClipboard preserves locked masterLevel and locked parameters");
        p2.midiCc().setLocked("arpRate", false);

        // Regression: sendAllNotesOff() uses keyboardState.reset() so next block does not inject stale NoteOff
        p2.keyboardState.noteOn(1, 60, 0.85f);
        p2.sendAllNotesOff();
        juce::MidiBuffer postPanicMidi;
        postPanicMidi.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)), 0);
        p2.keyboardState.processNextMidiBuffer(postPanicMidi, 0, 128, true);
        bool hadStaleNoteOff = false;
        for (const auto meta : postPanicMidi)
            if (meta.getMessage().isNoteOff()) hadStaleNoteOff = true;
        check(!hadStaleNoteOff, "sendAllNotesOff() does not inject stale MidiKeyboardState NoteOff on next block");

        // Regression: mono 1-channel 2048-sample buffer under stereo bus layout never reads OOB
        juce::AudioBuffer<float> monoBuf(1, 2048);
        monoBuf.clear();
        juce::MidiBuffer mm;
        mm.addEvent(juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(100)), 0);
        p2.processBlock(monoBuf, mm);
        bool allFinite = true;
        for (int i = 0; i < monoBuf.getNumSamples(); ++i) {
            if (!std::isfinite(monoBuf.getSample(0, i))) allFinite = false;
        }
        check(allFinite, "mono 1-ch 2048-sample buffer renders safely under stereo bus layout");

        p2.setStateInformation(bundledState.getData(), static_cast<int>(bundledState.getSize()));
        check(p2.getCurrentProgram() == 1 && p2.getProgramName(1) == secondBundled,
              "Bundled bank round-trips through getStateInformation/setStateInformation");
        check(!romLoaded || *p2.apvts().getRawParameterValue("oscMod") == 20.0f,
              "A state restore keeps the saved Osc Mod Amount over the program's stored 0");
    }

    // 2. Legacy state blob without userFlashGz still applies masterLevel/arpRate/glideRate/unisonAmt
    {
        juce::ValueTree legacy("OpenNL3State");
        legacy.setProperty("version", 2, nullptr);
        legacy.setProperty("masterLevel", 0.55f, nullptr);
        legacy.setProperty("arpRate", 0.77f, nullptr);
        legacy.setProperty("glideRate", 0.44f, nullptr);
        legacy.setProperty("unisonAmt", 0.66f, nullptr);
        juce::MemoryBlock mb;
        juce::MemoryOutputStream mos(mb, false);
        legacy.writeToStream(mos);

        OpenNl3Processor p;
        p.prepareToPlay(48000.0, 256);
        p.setStateInformation(mb.getData(), static_cast<int>(mb.getSize()));
        juce::AudioBuffer<float> buf(2, 256);
        juce::MidiBuffer midi;
        p.processBlock(buf, midi);
        const auto st = p.getUiState();
        check(std::abs(st.masterLevel - 0.55f) < 0.01f, "Legacy blob without userFlashGz applies masterLevel");
        check(std::abs(st.arpRate - 0.77f) < 0.01f, "Legacy blob without userFlashGz applies arpRate");
        check(p.getCurrentProgram() == 0 && p.getProgramName(0) == "B1-001",
              "Legacy v2 state without activeBankId overrides back to hardware B1-001");
    }

    // 3. Zero-alloc MidiOutFramer preserves SysEx (previously 100% dropped on 0xF7)
    {
        suite::MidiOutFramer<> framer;
        juce::MidiBuffer out;
        const uint8_t bytes[] = { 0xF0, 0x33, 0x00, 0x09, 0xF8, 0x01, 0x02, 0xF7, 0xB0, 0x4A, 0x55 };
        for (uint8_t b : bytes) framer.pushByteToMidiBuffer(b, 0, out);
        int syx = 0, clk = 0, cc = 0;
        for (const auto m : out) {
            if (m.getMessage().isSysEx()) ++syx;
            else if (m.getMessage().isMidiClock()) ++clk;
            else if (m.getMessage().isController()) ++cc;
        }
        check(syx == 1 && clk == 1 && cc == 1, "MidiOutFramer emits SysEx + interleaved clock + CC");
    }

    // 4. Multi-output bus support & editor overlay + QWERTY default OFF
    {
        OpenNl3Processor p;
        check(p.apvts().getRawParameterValue("openam_unison_on") != nullptr
                  && p.apvts().getRawParameterValue("openam_unison_on")->load() < 0.5f
                  && std::lround(p.apvts().getRawParameterValue("openam_unison_model")->load()) == 1
                  && std::lround(p.apvts().getRawParameterValue("openam_unison_voices")->load()) == 4
                  && std::fabs(p.apvts().getRawParameterValue("openam_unison_detune")->load() - 14.0f) < 0.05f
                  && std::fabs(p.apvts().getRawParameterValue("openam_unison_spread")->load() - 75.0f) < 0.05f,
              "Analog Unison APVTS parameters default to off, model=1, voices=4, detune=14ct, spread=75%");
        check(p.getBusCount(false) == 2, "Main Out A/B + Aux Out C/D buses exposed");
        std::unique_ptr<OpenNl3Editor> ed(static_cast<OpenNl3Editor*>(p.createEditor()));
        check(ed != nullptr, "Editor instantiated");
        {
            const auto children = ed->getChildren();
            const auto match = std::find_if(children.begin(), children.end(), [](juce::Component* child) {
                return dynamic_cast<suite::HoverInfoBar*>(child) != nullptr;
            });
            suite::HoverInfoBar* hoverBar = nullptr;
            if (match != children.end())
                hoverBar = dynamic_cast<suite::HoverInfoBar*>(*match);
            check(hoverBar != nullptr && hoverBar->versionText() == juce::String("v" JucePlugin_VersionString),
                  "HoverInfoBar defaults to v<JucePlugin_VersionString>");
            if (hoverBar != nullptr) {
                const auto defaultVersion = hoverBar->versionText();
                hoverBar->setVersionText("v9.9.9");
                check(hoverBar->versionText() == "v9.9.9", "HoverInfoBar::setVersionText updates versionText()");
                hoverBar->setVersionText(defaultVersion);
            }
        }
        check(!ed->getWantsKeyboardFocus(), "QWERTY capture OFF by default in plugin");
        ed->setBrowserOverlayVisible(true);
        ed->setSettingsOverlayVisible(true);
        {
            // Extended Settings shows no control for a setting that the plugin never reads.
            juce::StringArray texts;
            std::function<void(juce::Component&)> collect = [&](juce::Component& c) {
                if (auto* label = dynamic_cast<juce::Label*>(&c)) texts.add(label->getText());
                if (auto* button = dynamic_cast<juce::Button*>(&c)) texts.add(button->getButtonText());
                if (auto* tabs = dynamic_cast<juce::TabbedComponent*>(&c)) {
                    texts.addArray(tabs->getTabNames());
                    for (int i = 0; i < tabs->getNumTabs(); ++i) collect(*tabs->getTabContentComponent(i));
                }
                for (auto* child : c.getChildren()) collect(*child);
            };
            for (auto* child : ed->getChildren())
                if (auto* dialog = dynamic_cast<suite::ExtendedSettingsDialog*>(child)) collect(*dialog);
            const juce::StringArray unread{ "Realtime Quality:", "Offline Render Quality:", "HW Safety Buffer:",
                "OpenGL UI Acceleration (restart editor)", "Pitch Bend Override:",
                "Enable MPE (Per-Note Bend / Slide CC74 / Pressure)", "Assignable Macros (1-8):", "Master A4 (Hz):",
                "Fine Tune (cents):", "Polyphony Limit (0=Def):", "Vintage Drift:", "Stereo Voice Spread:",
                "Voice Steal Priority:", "Mono Note Priority:", "Authentic Hardware DAC Character",
                "Show On-Screen Keyboard", "Load Scala (.scl)...", "Load Keyboard Map (.kbm)...",
                "Load AnaMark (.tun)...", "Reset to 12-TET" };
            for (const auto& text : unread)
                if (texts.contains(text)) std::printf("Extended Settings shows \"%s\"\n", text.toRawUTF8());
            check(std::none_of(unread.begin(), unread.end(), [&](const juce::String& text) { return texts.contains(text); }),
                  "Extended Settings shows no control for an unread setting or a button without a callback");
            check(texts.contains("Velocity Curve:") && texts.contains("CPU Multicore Processing") && texts.contains("Post-FX"),
                  "Extended Settings still shows the wired controls and the Post-FX tab");
        }
        ed->setSettingsOverlayVisible(false);
        {
            // The LIM button goes dark when a click turns the limiter off.
            std::function<juce::Button*(juce::Component&)> findLim = [&](juce::Component& c) -> juce::Button* {
                if (auto* button = dynamic_cast<juce::Button*>(&c); button != nullptr && button->getButtonText() == "SOFT")
                    return button;
                for (auto* child : c.getChildren())
                    if (auto* found = findLim(*child)) return found;
                return nullptr;
            };
            auto* lim = findLim(*ed);
            check(lim != nullptr, "The toolbar LIM button reads SOFT");
            if (lim != nullptr) {
                const auto litColour = lim->findColour(juce::TextButton::buttonColourId);
                for (int i = 0; i < 3; ++i) lim->onClick(); // BRKW, LOOK, LIM:-
                check(lim->getButtonText() == "LIM:-" && lim->findColour(juce::TextButton::buttonColourId) != litColour,
                      "The LIM button goes dark when the limiter is off");
                lim->onClick();
            }
        }
    }

    // 5. SoftClip passes a -6 dBFS sine unchanged and holds a +6 dBFS sine under the ceiling.
    {
        suite::SafetyLimiter lim;
        lim.prepare(48000.0);
        lim.setMode(suite::SafetyLimiter::Mode::SoftClip);
        std::vector<float> quiet(4800), loud(4800);
        for (size_t i = 0; i < quiet.size(); ++i) {
            quiet[i] = 0.5f * std::sin(2.0f * juce::MathConstants<float>::pi * 1000.0f * float(i) / 48000.0f);
            loud[i] = 4.0f * quiet[i];
        }
        const auto quietIn = quiet;
        lim.process(quiet.data(), quiet.data(), int(quiet.size()));
        lim.process(loud.data(), loud.data(), int(loud.size()));
        float maxChange = 0.0f, loudPeak = 0.0f;
        for (size_t i = 0; i < quiet.size(); ++i) {
            maxChange = std::max(maxChange, std::abs(quiet[i] - quietIn[i]));
            loudPeak = std::max(loudPeak, std::abs(loud[i]));
        }
        std::printf("SoftClip: -6 dBFS max change %.6f, +6 dBFS peak %.4f\n", maxChange, loudPeak);
        check(maxChange == 0.0f && loudPeak <= std::pow(10.0f, lim.ceilingDb() * 0.05f),
              "SoftClip passes -6 dBFS unchanged and holds +6 dBFS under the ceiling");
    }

    // 6. After a crash, the Standalone keeps an autosave that is newer than the app's settings file.
    {
        juce::PropertiesFile::Options app; // The options of src/suite/LowLatencyStandaloneApp.cpp.
        app.applicationName = "OpenAM-NL3-HW";
        app.filenameSuffix = ".settings";
        app.osxLibrarySubFolder = "Application Support";
        const juce::File settingsFile = app.getDefaultFile();
        juce::MemoryBlock savedSettings;
        const bool hadSettings = settingsFile.loadFileAsData(savedSettings);
        settingsFile.create();
        settingsFile.setLastModificationTime(juce::Time::getCurrentTime() - juce::RelativeTime::hours(1));
        const auto autosave = juce::File::createTempFile(".bin");
        {
            juce::AudioProcessor::setTypeOfNextNewPlugin(juce::AudioProcessor::wrapperType_Standalone);
            OpenNl3Processor p;
            juce::AudioProcessor::setTypeOfNextNewPlugin(juce::AudioProcessor::wrapperType_Undefined);
            juce::MemoryBlock state;
            p.getStateInformation(state);
            autosave.replaceWithData(state.getData(), state.getSize());
            suite::LastSessionState session(p, "OpenAM-NL3-HW");
            session.enableForTesting(autosave);
            check(session.shouldIgnoreIncomingState(), "Standalone crash recovery keeps the newer autosave");
        }
        autosave.deleteFile();
        settingsFile.deleteFile();
        if (hadSettings) settingsFile.replaceWithData(savedSettings.getData(), savedSettings.getSize());
    }

    // auval, pluginval, the VST3 test host and Python do not write the last-session file.
    check(suite::LastSessionState::isPluginHelperProcessName("auval")
              && suite::LastSessionState::isPluginHelperProcessName("auvaltool")
              && suite::LastSessionState::isPluginHelperProcessName("pluginval")
              && suite::LastSessionState::isPluginHelperProcessName("vst3plugintesthost")
              && suite::LastSessionState::isPluginHelperProcessName("python")
              && suite::LastSessionState::isPluginHelperProcessName("python3")
              && suite::LastSessionState::isPluginHelperProcessName("python3.12")
              && suite::LastSessionState::isPluginHelperProcessName("pythonw")
              && !suite::LastSessionState::isPluginHelperProcessName("reaper"),
          "auval, pluginval, VST3 test host and Python do not write the last-session file");

    // 7. A restored state snaps a bool parameter that holds a raw value such as 0.6.
    {
        OpenNl3Processor p;
        auto* unisonOn = p.apvts().getParameter("openam_unison_on");
        unisonOn->setValueNotifyingHost(1.0f);
        juce::MemoryBlock state;
        p.getStateInformation(state);
        unisonOn->setValue(0.6f);
        p.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
        check(unisonOn->getValue() == 1.0f, "setStateInformation snaps Analog Unison to 1");
    }

    // 8. The Arp Rate text covers the Lead 3 range of 30 to 240 BPM (manual p. 97).
    {
        OpenNl3Processor p;
        const auto* arpRate = p.apvts().getParameter("arpRate");
        check(arpRate->getText(0.0f, 16) == "30 BPM" && arpRate->getText(1.0f, 16) == "240 BPM",
              "Arp Rate reads 30 BPM at 0% and 240 BPM at 100%");
    }

    // 9. A 45 s release through the Post-FX delay and reverb at their maximums falls below -60 dBFS within the tail.
    {
        OpenNl3Processor p;
        const double tail = p.getTailLengthSeconds();
        const double sr = 48000.0;
        suite::PostFxRack fx;
        fx.prepare(sr);
        suite::PostFxRack::Params fxp;
        fxp.enabled = true;
        fxp.delayOn = true;
        fxp.delayDiv = 5; // A half note at 30 BPM clamps to the 1.9 s maximum.
        fxp.delayFeedback = 0.88f;
        fxp.delayDamp = 0.0f;
        fxp.delayMix = 1.0f;
        fxp.reverbOn = true;
        fxp.reverbSize = 0.95f;
        fxp.reverbDamp = 0.0f;
        fxp.reverbMix = 1.0f;
        // 120 Hz fits whole cycles into both delay taps (1.9 s and 1.425 s), so the echoes add in phase.
        const int noteOff = int(2.0 * sr);
        const int total = int((2.0 + tail + 5.0) * sr);
        const double releasePerSample = std::log(1.0e-3) / (45.0 * sr);
        std::vector<float> l(512), r(512);
        int lastLoud = 0;
        for (int start = 0; start < total; start += 512) {
            const int n = std::min(512, total - start);
            for (int i = 0; i < n; ++i) {
                const int s = start + i;
                const double env = s < noteOff ? 1.0 : std::exp(releasePerSample * (s - noteOff));
                const auto x = float(env * std::sin(2.0 * juce::MathConstants<double>::pi * 120.0 * s / sr));
                l[size_t(i)] = x;
                r[size_t(i)] = x;
            }
            fx.process(l.data(), r.data(), n, fxp, 30.0);
            for (int i = 0; i < n; ++i)
                if (std::max(std::abs(l[size_t(i)]), std::abs(r[size_t(i)])) >= 1.0e-3f)
                    lastLoud = start + i;
        }
        const double ring = (lastLoud - noteOff) / sr;
        std::printf("Tail: output falls below -60 dBFS %.1f s after note-off; tail %.0f s\n", ring, tail);
        check(ring < tail, "a 45 s release through the Post-FX delay and reverb ends within the tail");
    }

    std::printf("OpenNL3Shot --verify-ui: %s (%d failures)\n", fails == 0 ? "PASS" : "FAIL", fails);
    return fails == 0 ? 0 : 1;
}

} // namespace

int main(int argc, char** argv) {
#if JUCE_LINUX
    juce::JUCEApplicationBase::createInstance = []() -> juce::JUCEApplicationBase* { return nullptr; };
#endif
    juce::ScopedJuceInitialiser_GUI gui;
    if (argc > 1 && std::strcmp(argv[1], "--verify-ui") == 0)
        return runAutomatedChecks();

    juce::String mainOut = "docs/screenshots/opennl3-main.png";
    juce::String inspOut = "docs/screenshots/opennl3-inspector.png";
    juce::String settingsHwOut;
    juce::String romArg;

    int positional = 0;
    for (int i = 1; i < argc; ++i) {
        const juce::String arg(argv[i]);
        if (arg == "--rom" && i + 1 < argc) {
            romArg = argv[++i];
            continue;
        }
        if (arg == "--settings-hw" && i + 1 < argc) {
            settingsHwOut = argv[++i];
            continue;
        }
        if (positional == 0) mainOut = arg;
        if (positional == 1) inspOut = arg;
        ++positional;
    }

    if (romArg.isEmpty()) {
        if (const char* envRom = std::getenv("OPENNL3_ROM_PATH"))
            romArg = envRom;
    }

    OpenNl3Processor proc;
    if (romArg.isNotEmpty()) {
        const juce::File romFile(romArg);
        if (romFile.existsAsFile())
            proc.loadRomFromFile(romFile, false);
    }

    proc.setPlayConfigDetails(0, 2, 48000.0, 512);
    proc.prepareToPlay(48000.0, 512);

    const bool hasRom = proc.getUiState().hw.romLoaded;
    if (hasRom) {
        juce::AudioBuffer<float> buf(2, 512);
        auto pumpBlocks = [&](int numBlocks, juce::MidiBuffer* midi = nullptr) {
            for (int b = 0; b < numBlocks; ++b) {
                buf.clear();
                juce::MidiBuffer m;
                if (b == 0 && midi != nullptr) m = *midi;
                proc.processBlock(buf, m);
            }
        };
        proc.setPanelButton(nl3::hw::BTN_UNISON, true);
        pumpBlocks(4);
        proc.setPanelButton(nl3::hw::BTN_UNISON, false);
        pumpBlocks(4);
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
        juce::MidiBuffer chord;
        for (int n : { 48, 55, 58, 62, 67 })
            chord.addEvent(juce::MidiMessage::noteOn(1, n, static_cast<juce::uint8>(104)), 0);
        pumpBlocks(36, &chord);
    }

    auto renderPng = [&](const juce::String& path, bool showInspector) -> bool {
        std::unique_ptr<OpenNl3Editor> ed(static_cast<OpenNl3Editor*>(proc.createEditor()));
        ed->panel().setInspectorVisible(showInspector);
        const int w = nl3ui::Nl3Panel::kLogicalW;
        const int h = ed->panel().desiredLogicalHeight();
        ed->setSize(w, h);
        if (!hasRom) ed->panel().setInjectedState(makeDemoState());
        else ed->panel().refreshState();

        if (ed->panel().encoderCount() != 26 || ed->panel().triWindowCount() != 10)
            return false;

        juce::Image img(juce::Image::ARGB, w, h, true);
        {
            juce::Graphics g(img);
            ed->paintEntireComponent(g, false);
        }
        const juce::File outFile = juce::File::isAbsolutePath(path)
            ? juce::File(path)
            : juce::File::getCurrentWorkingDirectory().getChildFile(path);
        outFile.getParentDirectory().createDirectory();
        juce::FileOutputStream fos(outFile);
        if (!fos.openedOk()) return false;
        fos.setPosition(0);
        fos.truncate();
        juce::PNGImageFormat png;
        return png.writeImageToStream(img, fos);
    };

    if (settingsHwOut.isNotEmpty()) {
        std::unique_ptr<OpenNl3Editor> ed(static_cast<OpenNl3Editor*>(proc.createEditor()));
        const int w = nl3ui::Nl3Panel::kLogicalW;
        const int h = ed->panel().desiredLogicalHeight();
        ed->setSize(w, h);
        if (!hasRom) ed->panel().setInjectedState(makeDemoState());
        else ed->panel().refreshState();
        ed->setSettingsOverlayVisible(true);
        std::function<void(juce::Component&)> selectHwTab = [&](juce::Component& c) {
            if (auto* tabs = dynamic_cast<juce::TabbedComponent*>(&c))
                for (int ti = 0; ti < tabs->getNumTabs(); ++ti)
                    if (tabs->getTabNames()[ti].containsIgnoreCase("Interface"))
                        tabs->setCurrentTabIndex(ti, false);
            for (auto* ch : c.getChildren())
                selectHwTab(*ch);
        };
        selectHwTab(*ed);
        juce::Image img(juce::Image::ARGB, w, h, true);
        {
            juce::Graphics g(img);
            ed->paintEntireComponent(g, false);
        }
        const juce::File outFile = juce::File::isAbsolutePath(settingsHwOut)
            ? juce::File(settingsHwOut)
            : juce::File::getCurrentWorkingDirectory().getChildFile(settingsHwOut);
        outFile.getParentDirectory().createDirectory();
        juce::FileOutputStream fos(outFile);
        if (!fos.openedOk()) return 1;
        fos.setPosition(0);
        fos.truncate();
        juce::PNGImageFormat png;
        return png.writeImageToStream(img, fos) ? 0 : 1;
    }

    const bool ok1 = renderPng(mainOut, false);
    const bool ok2 = renderPng(inspOut, true);
    return (ok1 && ok2) ? 0 : 1;
}
