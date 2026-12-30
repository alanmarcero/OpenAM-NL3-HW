# OpenAM-NL3-HW changes

## 1.5.2
- Added top-level `MIDI Learn` / `MIDI Unlearn` items to every parameter right-click menu (including all 20 synthesis encoders, Pitch Stick, Mod Wheel, Active Slot, and Analog Unison controls), an in-editor MIDI Learn status and confirmation banner (Esc or click to cancel), and friendly parameter names in the hover info bar while learning.
- Allowed CC 0, CC 32, and CC 64 to be learned or mapped (bypassing Bank Select / Sustain polarity inversion when consumed) while ignoring Channel Mode Messages (CC 120-127) during MIDI Learn, with immediate audio-block parameter updates.

## 1.5.1
- Fixed QSPI ADC channel routing between the front-panel Stone Mod Wheel (`qspiRx[7]` -> `CC 1`) and the active-low keybed Aftertouch sensor (`qspiRx[5]`), and paired host automation gestures on UI Mod Wheel drags and scroll events.
- Pre-populated blank emulated Intel 28F008 user Flash (`$350000`) with the 256 bundled programs across Hardware Banks 1 and 2 (`Alan M: NL3 rev3` at `1:1-1:128` and `Alan M: NL2 for NL3` at `2:1-2:128`), calibrated the Master Program / Data Dial quadrature direction and PIT detent pacing, and added bidirectional Bank/Program synchronization between the front-panel Navigator/Dial and the plugin wrapper.

## 1.5.0
- Added a whole-program `x86_64` native JIT compiler for all six `DSP56362` chips (`P:$0000-$1FFF`) with a process-wide refcounted W^X executable cache, compile-time `M0-M7` linear/modulo AGU specialization, dead `SR_L` and CCR liveness elimination, and `DSP0` idle-loop skipping.
- Added causal block-batched 5-worker `SharedDspPool` TDM wavefront scheduling with Windows MMCSS `"Pro Audio"` worker priority and direct-SRAM `MC68331` batch stepping, cutting 64-sample / 48 kHz ASIO CPU load from `68-125%` down to `~13.1%` idle and `~15.6-16.8%` median across `1-24` voices with `0` samples of added latency and 100% bit-exact float32 audio output.

## 1.4.9
- Hardware-calibrated incoming MIDI controller routing against physical Lead 3 OS v1.20 hardware so external `CC 1`, Pitch Bend, and Channel Aftertouch stream cleanly through the MC68331 UART without double-summing against front-panel QSPI wheel/stick ADCs.
- Added direct 261-byte Program SysEx `setStateInformation` and live MIDI SysEx APVTS synchronization, including 16-24 voice `SlotChord` SRAM Stack Learn initialization from OS v1.20 ROM tables (`$12F7F2` / `$127546`).

## 1.4.8
- Switched Windows builds to `ClangCL` (`/O2 /clang:-O3`), replaced the mutex-based per-instance worker pool with a lock-free process-wide work-stealing `SharedDspPool` across active `DSP56362` chips, added `preserve_most` cold helpers and fast dual-AGU / `MC68331` fast-memory paths, and eliminated UI/host lock contention on `boardMutex_`.

## 1.4.7
- Show the plugin version in the bottom-right corner of the hover info bar, clear of the resize grip and hover text.
- Exclude Python host processes (`python`, `python3*`, `pythonw`) from writing last-session state.

## 1.4.6
- Adjusted `ANALOG UNISON` button and knob vertical spacing so button LEDs clear the module header tab, and widened the `A>B` toolbar button.
- Synchronized the 20 synthesis host parameters across `.syx` imports, live encoder edits, front-panel Slot A-D switches, Undo/Redo, and A/B Compare.
- Direct value entry parses formatted parameter text, resetting to default clears MIDI CC overrides, and closing overlays releases held QWERTY and audition notes.

## 1.4.5
- Host edits to the 20 synthesis parameters restore to the firmware when a session reloads. In v1.4.4 they reverted to the saved program's unedited values, and in v1.4.3 they stayed at static defaults.

## 1.4.4
- Loading a program from the bundled banks sets the 20 synthesis parameters (filters, oscillators, LFOs and envelopes) to the program's stored values. They stayed at their defaults, so the first move of a control made the sound jump. Locked parameters keep their values, and automation that runs through a program change reaches the new program.
- Right-click and Alt-click on a toolbar button or the master volume do nothing. Before, they ran the button, moved the volume to the pointer or reset it to 0 dB.

## 1.4.3
- Arp Rate shows 30-240 BPM, the range in the manual (it showed 40-300 BPM). The rate it plays does not change.
- Report a 137 s tail, which covers the longest finite release and the Post-FX delay, so offline bounces keep the whole ring.
- Right-click CC menus open at the clicked control, and the ANALOG unison menu has Lock, CC Assignment and Value items like the other controls.
- The UNISON and ANALOG buttons sit below the ANALOG UNISON tab instead of on its label.
- The SoftClip limiter passes audio below 0.70 of its ceiling unchanged.
- The LIM button stays lit only while the limiter is on.
- Switch parameters restore as fully on or off when a session loads.
- Extended Settings no longer shows controls that OpenAM-NL3-HW does not read.
- Standalone crash recovery checks the settings file the app writes, and validator runs no longer overwrite the last-session file.
- The Guide names the file types the window accepts, and the README lists the ROM search folders and the CLAP format.
