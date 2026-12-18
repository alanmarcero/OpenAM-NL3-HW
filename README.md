# OpenAM-NL3-HW

Hardware-level emulator of the Clavia Nord Lead 3 virtual-analog and FM performance synthesizer, packaged as a VST3, AU, LV2, and Standalone instrument. It executes the unmodified Clavia Nord Lead 3 OS v1.20 firmware directly on emulated Motorola MC68331 (CPU32) and 6x Motorola DSP56362 24-bit fixed-point DSP silicon, so every oscillator, morphing multi-filter, unison voice, FM operator, 15-LED encoder ring, HD44780 LCD pixel, and 7-segment digit comes straight from the hardware firmware.

Unofficial preservation project: not made, endorsed, or supported by Clavia DMI AB.

> **OpenAM-NL3-HW vs. OpenAM-NL3:** OpenAM-NL3-HW runs genuine Clavia Nord Lead 3 OS v1.20 firmware on emulated MC68331 + 6x DSP56362 hardware and requires your own firmware ROM. Its sibling plugin `OpenAM-NL3` (see [alanmarcero.com/plugins](https://alanmarcero.com/plugins)) is a clean-room C++ synthesizer pre-loaded with Alan Marcero's 256-program banks and expanded 1-24 voice `UNISON STACK` that requires no ROMs.

![OpenAM-NL3-HW front panel](docs/screenshots/preview.png)

[Install plugins with OpenVST Manager](https://github.com/alanmarcero/alan-m-OpenVSTManager-releases/releases/latest) | [All plugins at alanmarcero.com/plugins](https://alanmarcero.com/plugins)

## Bring your own ROM

No proprietary Clavia firmware or factory ROM files are included in this repository. Supply your own legally obtained Clavia Nord Lead 3 OS v1.20 updater archive or extracted binary:

| File | Description |
|---|---|
| `Nord Lead 3 OS v1.20 (via MIDI).zip` (or extracted `.exe` / `.bin`) | Official Clavia Nord Lead 3 OS v1.20 firmware image (LZO1X decompression and 1's-complement checksum handled in memory) |

On startup, OpenAM-NL3-HW automatically searches:

1. Last loaded ROM path saved in settings
2. `<Documents>/OpenAM-NL3-HW/ROMs/` (and legacy `<Documents>/OpenNL3/ROMs/`)
3. `<Downloads>/`
4. `<cwd>/roms/` and the plugin/executable directory

You can also click **Load ROM** in the top bar or drag and drop a `.zip`, `.exe`, or `.bin` onto the plugin window.

## Bundled patch banks

OpenAM-NL3-HW embeds two read-only native Nord Lead 3 SysEx banks authored by Alan Marcero (256 programs total) at the top of the Patch Browser — **Alan M: NL3 rev3** (128 programs) and **Alan M: NL2 for NL3** (128 programs). **Alan M: NL3 rev3** is selected as the primary startup bank (slot 1, `BA Andy Moor`); once your Nord Lead 3 OS v1.20 ROM is loaded, startup and patch selection stream the 261-byte dump into the active slot edit buffer without overwriting user Flash banks. See [presets/README.md](presets/README.md) for file sizes and SHA-256 checksums.

## Emulated hardware architecture

| Silicon component | Emulation details |
|---|---|
| Main CPU | Motorola MC68331 (CPU32 @ 25.166 MHz, `src/hw/Cpu68331.h/.cpp`): 32-bit ISA including `MULS.L`/`MULU.L`/`DIVS.L`/`DIVU.L`, `EXTB.L`, `MOVEC VBR`, Format `$0` exception frames, and Line-F `TBLU`/`TBLS`/`TBLUN`/`TBLSN` table-interpolation instructions (0 illegal ops across boot and runtime). |
| Synthesis DSPs | 6x Motorola DSP56362 (24-bit fixed-point / 56-bit MAC, `src/hw/Dsp56362.h/.cpp`): complete ISA with direct-threaded pre-decoded execution cache, dead-CCR liveness, parallel multi-core TDM execution, and HI08 bootstrap ROM (0 unknown ops). |
| Audio routing | ESAI + DMA0/DMA1 4-channel TDM daisy chain (`DSP5 -> DSP4 -> DSP3 -> DSP2 -> DSP1 -> DSP0 -> 4x 18-bit DACs`) at native 44.1 kHz (2x oversampled 88.2 kHz internal voice synthesis with 12-tap FIR decimation and DAC offset calibration; MIDI A4 = `439.92 Hz`, within 0.3 cents). |
| Lock-step sync | MC68331 <-> DSP0 `HF3` (`HCR` bit 4) per-sample-pair synchronization and 4,096 Hz SIM Periodic Interrupt Timer (`PITR = 2`). |
| Memory | 256 KB SRAM (`$100000-$13FFFF`) + 1 MB Intel 28F008 Flash (`$300000-$3FFFFF`), with the 704 KB user filesystem at `$350000` persisted automatically inside DAW project state. |
| Displays | HD44780 2x16 backlit LCD with Clavia CGRAM descender glyphs (`0x08-0x0F`), active-low 3-digit 7-segment LED, and the 672-LED hardware matrix (`$13B840` + blink mask `$137B3C`). |
| Controls and I/O | All 26 infinite rotary encoders with live 15-LED rings, Master Program Dial, 4 analog pots, wooden Pitch Stick, stone Mod Wheel, front-panel switches, playable 49-key keybed, and QSM SCI MIDI UART (Note, CC, Pitch Bend, Aftertouch, `.syx` import, MIDI Out). |

See [docs/HARDWARE.md](docs/HARDWARE.md) for the reverse-engineered memory map, HI08/ESAI/DMA protocol, and front-panel matrix tables.

## Silicon hardware inspector and controls

Click **Silicon** in the top bar to open the collapsible Silicon Hardware Inspector rack showing live 6x DSP56362 load cards, 4x ESAI DAC meters, wide stereo oscilloscope, and MC68331 CPU32 telemetry:

![OpenAM-NL3-HW Silicon Hardware Inspector](docs/screenshots/opennl3-inspector.png)

- Drag vertically or scroll over any of the 26 infinite encoders (hold `Shift` for fine resolution) and the Master Program Dial; double-click analog pots or the Mod Wheel to reset.
- Click on-panel **SHIFT** to latch (or use top-bar **Init Sound** / **Init FM** buttons) for hardware secondary functions (`Init`, `FM Init`, `Edit`, `Stack`, `Panic`, `Sync`, `KBT Off`, `Osc2Byp`, `Filt.Env`, `Clear`, `Paste`), and click any **MORPH ASSIGN** button (`VEL`, `KBD`, `A.T.`, `WHL`) to latch hardware morph mapping while dragging encoders.
- On a fresh startup once booted, Slot A initializes and loads `BA Andy Moor` from **Alan M: NL3 rev3** into the active edit buffer (leaving hardware Flash banks untouched; press **Init Sound** or `Shift + Sound` anytime for a plain initialized sawtooth). Play via MIDI, the velocity-sensitive 49-key keybed (`C2-C6`), QWERTY (`Z-M` = C3-B3, `Q-I` = C4-C5), or the **Audition** chord toggle. Press `Esc` or **Panic** for All Notes Off.
- Click **Import .syx** (or drag and drop a `.syx` patch/bank) to load Nord Lead 3 programs through the MC68331 MIDI UART.

## Building from source

Requires CMake 3.22+ and a C11/C++17 compiler. Formats default to VST3 and Standalone, plus AU on macOS and LV2 on Linux. JUCE 8.0.9 is fetched from GitHub unless `-DOPENNL3_JUCE_DIR=/path/to/JUCE` is set.

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
```

On Windows with LLVM `clang-cl`, Ninja, and `xwin`:

```powershell
.\build.ps1
```

Outputs are written under `build/OpenNL3_artefacts/Release/` (`VST3/OpenAM-NL3-HW.vst3`, `AU/OpenAM-NL3-HW.component` on macOS, `LV2/OpenAM-NL3-HW.lv2` on Linux, and `Standalone/OpenAM-NL3-HW`).

### Running tests

```bash
./build/nl3_tests
```

The headless screenshot tool builds as `OpenNL3Shot` (`-DOPENNL3_SNAPSHOT=ON`, enabled by default).

## License

Licensed under the [MIT License](LICENSE). Clavia and Nord Lead 3 are trademarks of Clavia DMI AB and are used solely for factual reference.
