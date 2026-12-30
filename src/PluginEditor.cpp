#include "PluginEditor.h"
#include <algorithm>
#include <cmath>

namespace {
struct KeyMapEntry { int keyCode; int midiNote; };
static constexpr KeyMapEntry kQwertyMap[] = {
    { 'Z', 48 }, { 'S', 49 }, { 'X', 50 }, { 'D', 51 }, { 'C', 52 },
    { 'V', 53 }, { 'G', 54 }, { 'B', 55 }, { 'H', 56 }, { 'N', 57 },
    { 'J', 58 }, { 'M', 59 },
    { 'Q', 60 }, { '2', 61 }, { 'W', 62 }, { '3', 63 }, { 'E', 64 },
    { 'R', 65 }, { '5', 66 }, { 'T', 67 }, { '6', 68 }, { 'Y', 69 },
    { '7', 70 }, { 'U', 71 }, { 'I', 72 }
};
} // namespace

OpenNl3Editor::OpenNl3Editor(OpenNl3Processor& processor)
    : AudioProcessorEditor(&processor), processor_(processor), panel_(processor) {
    setTitle("OpenAM-NL3-HW");
    setDescription("Hardware-Level Lead 3 Synthesizer Emulator");

    addAndMakeVisible(panel_);
    addAndMakeVisible(hoverBar_);

    suite::SuiteToolbar::Callbacks tb;
    tb.onOpenBrowser = [this]() { togglePatchBrowserOverlay(); };
    tb.onPrevPatch = [this]() {
        const int cur = processor_.getCurrentProgram();
        processor_.setCurrentProgram((cur + 127) % 128);
    };
    tb.onNextPatch = [this]() {
        const int cur = processor_.getCurrentProgram();
        processor_.setCurrentProgram((cur + 1) % 128);
    };
    tb.onUndo = [this]() { processor_.performUndo(); };
    tb.onRedo = [this]() { processor_.performRedo(); };
    tb.onSelectAb = [this](int slot) { processor_.selectAbSlot(slot); };
    tb.onCopyAb = [this]() { processor_.copyActiveAbSlot(); };
    tb.onPanic = [this]() {
        qwertyHeld_.fill(false);
        processor_.sendAllNotesOff();
    };
    tb.onMasterVolumeChanged = [this](float db) {
        auto s = processor_.getExtendedSettings();
        s.rt.masterVolumeDb = db;
        processor_.applyExtendedSettings(s);
    };
    tb.onLimiterModeChanged = [this](int mode) {
        auto s = processor_.getExtendedSettings();
        s.rt.limiterMode = mode;
        processor_.applyExtendedSettings(s);
    };
    tb.onMasterLockToggled = [this](bool locked) {
        auto s = processor_.getExtendedSettings();
        s.rt.lockMasterSection = locked;
        processor_.applyExtendedSettings(s);
    };
    tb.onTogglePostFx = [this]() {
        auto s = processor_.getExtendedSettings();
        s.rt.postFx.enabled = !s.rt.postFx.enabled;
        processor_.applyExtendedSettings(s);
    };
    tb.onZoomSelected = [this](float scale) {
        const int logW = nl3ui::Nl3Panel::kLogicalW;
        const int logH = panel_.desiredLogicalHeight();
        const float eff = (scale <= 0.0f) ? 0.80f : std::clamp(scale, 0.55f, 1.50f);
        setSize(juce::roundToInt(float(logW) * eff), juce::roundToInt(float(logH) * eff));
    };
    tb.onOpenSettings = [this]() { toggleExtendedSettingsOverlay(); };
    tb.onRenderWav = [this]() { return processor_.renderPreviewWav(); };
    tb.onRenderMidi = [this]() { return processor_.renderArpMidiClip(); };

    suiteToolbar_ = std::make_unique<suite::SuiteToolbar>(std::move(tb), true, true, false);
    addAndMakeVisible(*suiteToolbar_);

    panel_.onHoverInfo = [this](const juce::String& name, const juce::String& val,
                                int cc, bool locked, bool learning, const juce::String& desc) {
        if (processor_.midiCc().isLearning())
            return;
        if (name.isEmpty()) {
            hoverBar_.clearInfo();
            return;
        }
        hoverBar_.setInfo(name, val, cc, locked, learning, desc);
    };
    panel_.onLayoutChanged = [this]() { updateWindowAspect(); };

    applyUiPreferences(processor_.getExtendedSettings());

    setResizable(true, true);
    const int savedW = processor_.savedEditorWidth();
    const int savedH = processor_.savedEditorHeight();
    if (savedW >= 880 && savedH >= 520) {
        updateWindowAspect();
        setSize(savedW, savedH);
    } else {
        updateWindowAspect();
    }
    timerCallback();
    startTimerHz(20);
}

OpenNl3Editor::~OpenNl3Editor() {
    if (auditionActive_) {
        auditionActive_ = false;
        processor_.triggerAuditionChord(false);
    }
    stopTimer();
    panel_.releaseActiveDrag(false);
    releaseAllQwertyNotes();
}

void OpenNl3Editor::stopBrowserAudition() {
    ++auditionGen_;
    if (auditionActive_) {
        auditionActive_ = false;
        processor_.triggerAuditionChord(false);
    }
}

bool OpenNl3Editor::isQwertyOrShortcutBlocked() const noexcept {
    return (patchBrowser_ && patchBrowser_->isVisible())
        || (settingsDialog_ && settingsDialog_->isVisible())
        || dynamic_cast<juce::TextEditor*>(juce::Component::getCurrentlyFocusedComponent()) != nullptr
        || juce::ModalComponentManager::getInstance()->getNumModalComponents() > 0;
}

void OpenNl3Editor::applyUiPreferences(const suite::ExtendedSettings& s) {
    uiTheme_ = s.theme;
    qwertyEnabled_ = (processor_.wrapperType == juce::AudioProcessor::wrapperType_Standalone) || s.qwertyCaptureEnabled;
    showHoverBar_ = s.hoverBarEnabled;
    setWantsKeyboardFocus(qwertyEnabled_);
    panel_.setScrollWheelEnabled(s.scrollWheelEnabled);
    tooltipWindow_.setMillisecondsBeforeTipAppears(s.tooltipsEnabled ? 550 : 600000);

    const auto th = suite::ToolbarTheme::forTheme(uiTheme_, juce::Colour(0xFFE02820u));
    if (suiteToolbar_) suiteToolbar_->setTheme(th);
    hoverBar_.setTheme(th);
    hoverBar_.setVisible(showHoverBar_);
    if (patchBrowser_) patchBrowser_->setTheme(th);
    if (settingsDialog_) settingsDialog_->setTheme(th);
    resized();
}

void OpenNl3Editor::timerCallback() {
    if (!suiteToolbar_) return;
    const auto st = processor_.getUiState();
    const auto& ext = processor_.getExtendedSettings();
    const auto progName = processor_.getProgramName(st.currentProgram);
    suiteToolbar_->setPatchDisplay(progName, processor_.isPatchDirty());
    suiteToolbar_->setUndoState(processor_.canUndo(), processor_.canRedo());
    suiteToolbar_->setAbState(processor_.abActiveSlot());
    suiteToolbar_->setMasterState(ext.rt.masterVolumeDb, ext.rt.limiterMode, ext.rt.lockMasterSection);
    suiteToolbar_->setPostFxActive(ext.rt.postFx.enabled);
    int heldCount = 0;
    for (bool h : st.heldNotes) if (h) ++heldCount;
    suiteToolbar_->updateTelemetry(st.peakL, st.peakR, st.limiterGrDb, st.clipped, heldCount, st.cpuLoadPct);
    if (showHoverBar_ && processor_.midiCc().isLearning()) {
        hoverBar_.setInfo(processor_.midiCc().learningDisplayName(), "", -1, false, true,
                          "Listening for incoming MIDI CC (Esc or click banner to cancel)");
        wasLearningHover_ = true;
    }
    if (showHoverBar_ && !processor_.midiCc().isLearning() && wasLearningHover_) {
        hoverBar_.clearInfo();
        wasLearningHover_ = false;
    }
}

void OpenNl3Editor::updateWindowAspect() {
    const int logW = nl3ui::Nl3Panel::kLogicalW;
    const int logH = panel_.desiredLogicalHeight();
    // Capture current user scale BEFORE setResizeLimits() clamps an uninitialized 0x0 editor to minW!
    const float scale = (getWidth() > 200) ? (float(getWidth()) / float(logW)) : 0.80f;
    getConstrainer()->setFixedAspectRatio(double(logW) / double(logH));
    setResizeLimits(logW * 55 / 100, logH * 55 / 100, logW * 150 / 100, logH * 150 / 100);

    const int newW = juce::roundToInt(float(logW) * scale);
    const int newH = juce::roundToInt(float(logH) * scale);
    setSize(newW, newH);
}

void OpenNl3Editor::paint(juce::Graphics& g) {
    g.fillAll(juce::Colour(0xFF101013u));
}

void OpenNl3Editor::resized() {
    const int w = getWidth();
    const int h = getHeight();
    if (w >= 880 && h >= 520)
        processor_.setSavedEditorSize(w, h);

    const int topH = kToolbarH;
    const int botH = showHoverBar_ ? kHoverH : 0;
    if (suiteToolbar_) suiteToolbar_->setBounds(0, 0, w, topH);
    if (showHoverBar_) hoverBar_.setBounds(0, h - botH, w, botH);

    const int availH = std::max(100, h - topH - botH);
    const int logW = nl3ui::Nl3Panel::kLogicalW;
    const int logH = panel_.desiredLogicalHeight();
    panel_.setBounds(0, 0, logW, logH);
    const float sx = float(w) / float(logW);
    const float sy = float(availH) / float(logH);
    panel_.setTransform(juce::AffineTransform::scale(sx, sy).translated(0.0f, float(topH)));

    const auto overlayBounds = juce::Rectangle<int>(0, topH, w, availH).reduced(18, 14);
    if (patchBrowser_) patchBrowser_->setBounds(overlayBounds);
    if (settingsDialog_) settingsDialog_->setBounds(overlayBounds);

    if (resizableCorner != nullptr) {
        resizableCorner->setBounds(w - 10, h - 10, 10, 10);
        resizableCorner->setAlpha(0.35f);
    }
}

void OpenNl3Editor::setBrowserOverlayVisible(bool show) {
    if (show && (patchBrowser_ == nullptr || !patchBrowser_->isVisible()))
        togglePatchBrowserOverlay();
    else if (!show && patchBrowser_ != nullptr && patchBrowser_->isVisible())
        togglePatchBrowserOverlay();
}

void OpenNl3Editor::setSettingsOverlayVisible(bool show) {
    if (show && (settingsDialog_ == nullptr || !settingsDialog_->isVisible()))
        toggleExtendedSettingsOverlay();
    else if (!show && settingsDialog_ != nullptr && settingsDialog_->isVisible())
        toggleExtendedSettingsOverlay();
}

void OpenNl3Editor::togglePatchBrowserOverlay() {
    if (settingsDialog_) settingsDialog_->setVisible(false);
    if (patchBrowser_ == nullptr) {
        suite::PatchBrowserComponent::Callbacks cb;
        cb.onLoadPatch = [this](const suite::PatchRecord& r) { processor_.loadPatchRecord(r); };
        cb.onAutoAudition = [this]() {
            const uint64_t gen = ++auditionGen_;
            if (auditionActive_)
                processor_.triggerAuditionChord(false);
            processor_.triggerAuditionChord(true);
            auditionActive_ = true;
            juce::Timer::callAfterDelay(280, [safe = juce::Component::SafePointer<OpenNl3Editor>(this), gen]() {
                if (safe == nullptr || safe->auditionGen_ != gen)
                    return;
                safe->auditionActive_ = false;
                safe->processor_.triggerAuditionChord(false);
            });
        };
        cb.onStopAudition = [this]() { stopBrowserAudition(); };
        cb.onSavePatch = [this](const juce::String& name, const juce::String& bankId) {
            processor_.saveCurrentPatchToUserBank(name, bankId);
            if (patchBrowser_) patchBrowser_->reload();
        };
        cb.onSavePatchAs = cb.onSavePatch;
        cb.onRevertPatch = [this]() { processor_.revertToSavedPatch(); };
        cb.onInitPatch = [this]() { processor_.triggerInitSound(false); };
        cb.onMutatePatch = [this](float amt) { processor_.mutateCurrentPatch(amt); };
        cb.onCopyPatch = [this]() { processor_.copyPatchToClipboard(); };
        cb.onPastePatch = [this]() { processor_.pastePatchFromClipboard(); };
        cb.onImportFiles = [this]() {
            fileChooser_ = std::make_unique<juce::FileChooser>(
                "Import Lead 3 SysEx / Patch / Pack", juce::File(), "*.syx;*.mid;*.nl3patch;*.zip");
            juce::Component::SafePointer<OpenNl3Editor> safe(this);
            fileChooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles
                                      | juce::FileBrowserComponent::canSelectMultipleItems,
                [safe](const juce::FileChooser& fc) {
                    if (safe == nullptr) return;
                    for (const auto& f : fc.getResults()) safe->processor_.importPatchFile(f);
                    if (safe->patchBrowser_) safe->patchBrowser_->reload();
                });
        };
        cb.onExportSyx = [this]() {
            fileChooser_ = std::make_unique<juce::FileChooser>("Export Lead 3 Patch (.syx)", juce::File(), "*.syx");
            juce::Component::SafePointer<OpenNl3Editor> safe(this);
            fileChooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
                [safe](const juce::FileChooser& fc) {
                    if (safe == nullptr) return;
                    const auto dest = fc.getResult();
                    if (dest != juce::File()) safe->processor_.exportSysexDump(dest);
                });
        };
        cb.onExportZip = [this]() {
            fileChooser_ = std::make_unique<juce::FileChooser>("Export Lead 3 Patch Pack (.zip)", juce::File(), "*.zip");
            juce::Component::SafePointer<OpenNl3Editor> safe(this);
            fileChooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
                [safe](const juce::FileChooser& fc) {
                    if (safe == nullptr) return;
                    const auto dest = fc.getResult();
                    if (dest != juce::File()) safe->processor_.exportPatchPackZip(dest);
                });
        };
        cb.onCreateUserBank = [this](const juce::String& n) { processor_.createUserPatchBank(n); if (patchBrowser_) patchBrowser_->reload(); };
        cb.onRenameUserBank = [this](const juce::String& id, const juce::String& n) { processor_.renameUserPatchBank(id, n); if (patchBrowser_) patchBrowser_->reload(); };
        cb.onDuplicateUserBank = [this](const juce::String& id) { processor_.duplicateUserPatchBank(id); if (patchBrowser_) patchBrowser_->reload(); };
        cb.onDeleteUserBank = [this](const juce::String& id) { processor_.deleteUserPatchBank(id); if (patchBrowser_) patchBrowser_->reload(); };
        cb.onRescan = [this]() { processor_.rebuildPatchManagerBanks(); };
        cb.onClose = [this]() { stopBrowserAudition(); resized(); };

        patchBrowser_ = std::make_unique<suite::PatchBrowserComponent>(processor_.patchManager(), std::move(cb));
        patchBrowser_->setTheme(suite::ToolbarTheme::forTheme(uiTheme_, juce::Colour(0xFFE02820u)));
        addChildComponent(*patchBrowser_);
    }
    const bool show = !patchBrowser_->isVisible();
    if (!show)
        stopBrowserAudition();
    if (show) {
        releaseAllQwertyNotes();
        processor_.rebuildPatchManagerBanks();
        patchBrowser_->reload();
    }
    patchBrowser_->setVisible(show);
    if (show) patchBrowser_->toFront(true);
    resized();
}

void OpenNl3Editor::toggleExtendedSettingsOverlay() {
    stopBrowserAudition();
    if (patchBrowser_) patchBrowser_->setVisible(false);
    if (settingsDialog_ == nullptr) {
        suite::ExtendedSettingsDialog::Callbacks cb;
        cb.onSettingsChanged = [this](const suite::ExtendedSettings& s) {
            processor_.applyExtendedSettings(s);
            applyUiPreferences(s);
        };
        cb.onSaveCcProfile = [this](const juce::File& f) { processor_.midiCc().saveProfile(f); };
        cb.onLoadCcProfile = [this](const juce::File& f) { processor_.midiCc().loadProfile(f); };
        cb.onSaveDefaults = [this]() { processor_.getExtendedSettings().saveDefaults("OpenAM-NL3-HW"); };
        cb.onClose = [this]() { resized(); };

        auto hwInfo = processor_.buildHardwareRomInfo();
        hwInfo.onBrowseRom = [this]() {
            fileChooser_ = std::make_unique<juce::FileChooser>(
                "Select Lead 3 OS ROM (.zip / .exe / .bin)", juce::File(), "*.zip;*.exe;*.bin");
            juce::Component::SafePointer<OpenNl3Editor> safe(this);
            fileChooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                [safe](const juce::FileChooser& fc) {
                    if (safe == nullptr) return;
                    const auto f = fc.getResult();
                    if (f.existsAsFile()) safe->processor_.loadRomFromFile(f, true);
                });
        };
        hwInfo.onBackupNvram = [this]() {
            fileChooser_ = std::make_unique<juce::FileChooser>("Backup Lead 3 User Flash (.bin)", juce::File(), "*.bin");
            juce::Component::SafePointer<OpenNl3Editor> safe(this);
            fileChooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
                [safe](const juce::FileChooser& fc) {
                    if (safe == nullptr) return;
                    const auto f = fc.getResult();
                    if (f != juce::File()) safe->processor_.exportFlashBackup(f);
                });
        };
        hwInfo.onRestoreNvram = [this]() {
            fileChooser_ = std::make_unique<juce::FileChooser>("Restore Lead 3 User Flash (.bin)", juce::File(), "*.bin");
            juce::Component::SafePointer<OpenNl3Editor> safe(this);
            fileChooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                [safe](const juce::FileChooser& fc) {
                    if (safe == nullptr) return;
                    const auto f = fc.getResult();
                    if (f.existsAsFile()) safe->processor_.importFlashBackup(f);
                });
        };

        suite::ExtendedSettingsCapabilities caps;
        caps.showQuality = false;
        caps.showSafetyBuffer = false;
        caps.showOpenGl = false;
        caps.showPitchBendOverride = false;
        caps.showMpe = false;
        caps.showMacros = false;
        caps.showTuningControls = false;
        caps.showVoiceControls = false;
        caps.showVintageDrift = false;
        caps.showVoiceSpread = false;
        caps.showAuthenticDac = false;
        caps.showKeyboardToggle = false;

        settingsDialog_ = std::make_unique<suite::ExtendedSettingsDialog>(
            processor_.getExtendedSettings(), &processor_.midiCc(), &processor_.mtsClient(),
            hwInfo, std::move(cb), "OpenAM-NL3-HW", std::move(caps));
        settingsDialog_->setTheme(suite::ToolbarTheme::forTheme(uiTheme_, juce::Colour(0xFFE02820u)));
        addChildComponent(*settingsDialog_);
    }
    const bool show = !settingsDialog_->isVisible();
    if (show)
        releaseAllQwertyNotes();
    settingsDialog_->setVisible(show);
    if (show) settingsDialog_->toFront(true);
    resized();
}

bool OpenNl3Editor::isInterestedInFileDrag(const juce::StringArray& files) {
    for (const auto& f : files) {
        const auto lo = f.toLowerCase();
        if (lo.endsWith(".zip") || lo.endsWith(".exe") || lo.endsWith(".bin")
            || lo.endsWith(".syx") || lo.endsWith(".mid") || lo.endsWith(".nl3patch"))
            return true;
    }
    return false;
}

void OpenNl3Editor::filesDropped(const juce::StringArray& files, int, int) {
    for (const auto& f : files)
        processor_.importPatchFile(juce::File(f));
}

bool OpenNl3Editor::keyPressed(const juce::KeyPress& key) {
    const bool overlayOpen = (patchBrowser_ && patchBrowser_->isVisible())
                          || (settingsDialog_ && settingsDialog_->isVisible());
    if (key == juce::KeyPress::escapeKey) {
        if (processor_.midiCc().isLearning()) {
            processor_.midiCc().cancelLearn();
            return true;
        }
        if (overlayOpen) {
            stopBrowserAudition();
            if (patchBrowser_) patchBrowser_->setVisible(false);
            if (settingsDialog_) settingsDialog_->setVisible(false);
            resized();
            return true;
        }
        stopBrowserAudition();
        panel_.releaseActiveDrag(false);
        releaseAllQwertyNotes();
        processor_.sendAllNotesOff();
        return true;
    }
    if (isQwertyOrShortcutBlocked()) {
        releaseAllQwertyNotes();
        return false;
    }
    if (key.getModifiers().isCommandDown() && (key.getKeyCode() == 'Z' || key.getKeyCode() == 'z')) {
        if (key.getModifiers().isShiftDown()) return processor_.performRedo();
        return processor_.performUndo();
    }
    return false;
}

bool OpenNl3Editor::keyStateChanged(bool /*isKeyDown*/) {
    if (!qwertyEnabled_) return false;
    if (isQwertyOrShortcutBlocked()) {
        releaseAllQwertyNotes();
        return false;
    }
    const auto mods = juce::ModifierKeys::getCurrentModifiers();
    if (mods.isCommandDown() || mods.isCtrlDown() || mods.isAltDown()) {
        releaseAllQwertyNotes();
        return false;
    }
    return syncQwertyKeys([](int keyCode) { return juce::KeyPress::isKeyCurrentlyDown(keyCode); });
}

void OpenNl3Editor::focusLost(FocusChangeType /*cause*/) {
    panel_.releaseActiveDrag(false);
    releaseAllQwertyNotes();
}

bool OpenNl3Editor::syncQwertyKeys(const std::function<bool(int)>& isKeyDown) {
    bool handled = false;
    for (const auto& entry : kQwertyMap) {
        const bool down = isKeyDown(entry.keyCode);
        if (down == qwertyHeld_[size_t(entry.midiNote)]) continue;
        qwertyHeld_[size_t(entry.midiNote)] = down;
        processor_.sendVirtualNote(entry.midiNote, down, 102);
        handled = true;
    }
    return handled;
}

void OpenNl3Editor::releaseAllQwertyNotes() {
    for (size_t note = 0; note < qwertyHeld_.size(); ++note) {
        if (!qwertyHeld_[note]) continue;
        qwertyHeld_[note] = false;
        processor_.sendVirtualNote(static_cast<int>(note), false, 0);
    }
}
