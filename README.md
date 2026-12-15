# OpenNL3

**Hardware-level emulator of the Clavia Nord Lead 3 virtual-analog & FM performance synthesizer (VST3 & Windows Standalone `.exe`).**

OpenNL3 executes the real, unmodified Clavia Nord Lead 3 OS v1.20 firmware directly on clean-room emulators of its **Motorola MC68331 (CPU32)** microcontroller and **6× Motorola DSP56362** 24-bit fixed-point synthesis DSPs. Every oscillator, morphing multi-filter, unison voice, FM operator, LED ring, HD44780 LCD pixel, and 7-segment digit is driven directly by the genuine hardware firmware.

![OpenNL3 Main Interface](docs/screenshots/opennl3-main.png)

<details>
<summary><strong>Silicon Hardware Inspector View (6× DSP56362 TDM Chain, 4× ESAI DACs, Oscilloscope &amp; MC68331 Telemetry)</strong></summary>

![OpenNL3 Silicon Hardware Inspector](docs/screenshots/opennl3-inspector.png)

</details>

---

## Emulated Hardware Architecture

| Silicon Component | Emulation Detail |
| :--- | :--- |
| **Main CPU** | **Motorola MC68331 (CPU32 @ 25.166 MHz)** — Full 32-bit ISA including `MULS.L`/`MULU.L`/`DIVS.L`/`DIVU.L`, `EXTB.L`, `MOVEC VBR`, CPU32 Format `$0` exception frames, and Line-F `TBLU`/`TBLS`/`TBLUN`/`TBLSN` table-interpolation instructions (`0` illegal ops across boot and runtime). |
| **Synthesis DSPs** | **6× Motorola DSP56362 (24-bit fixed-point / 56-bit MAC)** — Complete instruction set with direct-threaded pre-decoded execution cache, provably-exact dead-CCR liveness, parallel multi-core TDM execution, and HI08 bootstrap ROM (`0` unknown ops). |
| **Audio Routing** | **ESAI + DMA0/DMA1 4-Channel TDM Daisy Chain (`DSP5 → DSP4 → DSP3 → DSP2 → DSP1 → DSP0 → 4× 18-bit DACs`)** running at native **44.1 kHz** (2× oversampled **88.2 kHz** internal voice synthesis with hardware 12-tap FIR decimation and exact DAC offset calibration; MIDI A4 = `439.92 Hz`, within 0.3 cents). |
| **Lock-Step Sync** | Exact MC68331 ↔ DSP0 `HF3` (`HCR` bit 4) per-sample-pair synchronization and **4,096 Hz** SIM Periodic Interrupt Timer (`PITR=2`). |
| **Memory** | 256 KB SRAM (`$100000–$13FFFF`) + 1 MB Intel 28F008 Flash (`$300000–$3FFFFF`, persistent 704 KB user filesystem at `$350000` saved in DAW state). |
| **Displays** | **HD44780 2×16 Backlit LCD** with authentic Clavia custom CGRAM descender glyphs (`0x08–0x0F`), active-low **3-digit 7-segment LED**, and the full **672-LED hardware matrix** (`$13B840` + blink mask `$137B3C`). |
| **Controls & I/O** | All **26 infinite rotary encoders** with live hardware **15-LED rings**, **Master Program Dial**, **4 continuous analog pots**, **wooden Pitch Stick**, **stone Mod Wheel**, **front-panel tact buttons**, **49-key playable keybed**, and **QSM SCI MIDI UART** (Note/CC/Pitch Bend/Aftertouch/SysEx `.syx` import & MIDI Out). |

See [docs/HARDWARE.md](docs/HARDWARE.md) for the complete reverse-engineered memory map, HI08/ESAI/DMA protocol, and front-panel hardware matrix tables.

---

## Getting Started (ROM Setup)

> **Legal Notice:** OpenNL3 does **not** include any copyrighted Clavia Nord Lead 3 firmware or factory ROM files. You must supply your own legitimate Clavia Nord Lead 3 OS v1.20 updater archive (e.g. `Nord Lead 3 OS v1.20 (via MIDI).zip` or extracted `.exe`/`.bin`).

OpenNL3 cleanly unpacks the official Clavia updater ZIP/EXE in memory (including Clavia's LZO1X compression and 1's-complement checksum verification) without modifying your files.

1. Place your Nord Lead 3 OS v1.20 ROM in one of the auto-discovered locations:
   - `Documents/OpenNL3/ROMs/`
   - `Downloads/`
   - Next to `OpenNL3.exe` / `OpenNL3.vst3`
2. Or click **Load ROM** in the top bar (or drag and drop the `.zip` / `.exe` / `.bin` onto the plugin window).
3. Once booted, OpenNL3 automatically initializes Slot A via hardware `Shift + Synth` (`Init sound`) so you can play immediately using a MIDI controller, the on-screen 49-key keybed, your computer's QWERTY keyboard (`Z–M`, `Q–I`), or the **Audition** chord toggle.
4. Click **Import .syx** (or drag and drop a `.syx` patch/bank file) to load Nord Lead 3 programs directly through the emulated MC68331 MIDI UART.

---

## Controls & Shortcuts

- **Infinite Encoders (26×):** Drag vertically or scroll mouse wheel; hold `Shift` while dragging for fine-tune resolution.
- **Master Program Dial:** Drag or scroll to step through programs and menu items.
- **Shift Functions:** Hold the on-panel **SHIFT** button (or use top-bar **Init Sound** / **Init FM** shortcuts) to access secondary ivory silkscreen functions (`INIT`, `FM`, `LEG`, `KBT`, `DUAL`, `VEL`, `RUN`, `SPLIT`).
- **Pitch Stick & Mod Wheel:** Drag horizontally on the mahogany Pitch Stick (spring-returns to center on release) or vertically on the speckled stone Mod Wheel.
- **Playable Keyboard & QWERTY:** Click/drag across the 49-key keybed (`C2–C6`), play via QWERTY (`Z–M` = C3–B3, `Q–I` = C4–C5), or press `Esc` / **Panic** for All Notes Off.
- **Silicon Button:** Toggles the collapsible **Silicon Hardware Inspector** rack showing live 6× DSP56362 load cards, 4× ESAI DAC meters, wide stereo oscilloscope, and MC68331 CPU32 bus telemetry.

---

## Building from Source

### Prerequisites
- CMake 3.22+ and Ninja
- C++17 compiler (LLVM `clang-cl` / MSVC on Windows, Clang on macOS, GCC/Clang on Linux)
- JUCE 8.0.9 (fetched automatically via CMake `FetchContent`, or pass `-DOPENNL3_JUCE_DIR=/path/to/JUCE`)

### Windows (PowerShell + LLVM `clang-cl` / Ninja)
```powershell
.\build.ps1
```
Build outputs:
- Standalone app: `build/OpenNL3_artefacts/Release/Standalone/OpenNL3.exe`
- VST3 plugin: `build/OpenNL3_artefacts/Release/VST3/OpenNL3.vst3`
- Hardware test suite: `build/nl3_tests.exe`
- Headless screenshot renderer: `build/OpenNL3Shot_artefacts/Release/OpenNL3Shot.exe`

### Standard CMake (macOS / Linux / MSVC)
```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
./build/nl3_tests
```

---

## License & Disclaimer

OpenNL3 source code is licensed under the **MIT License** (see [LICENSE](LICENSE)).

Clavia and Nord Lead 3 are trademarks of Clavia DMI AB. OpenNL3 is an independent, clean-room hardware preservation and emulation project and is not affiliated with or endorsed by Clavia DMI AB.
