# OpenAM-NL3-HW

Hardware-level emulator of the Lead 3 virtual-analog and FM performance synthesizer, packaged as a VST3, AU, CLAP, LV2, and Standalone instrument. It executes the unmodified Lead 3 OS v1.20 firmware directly on emulated Motorola MC68331 (CPU32) and 6x Motorola DSP56362 24-bit fixed-point DSP silicon, so every oscillator, morphing multi-filter, unison voice, FM operator, 15-LED encoder ring, HD44780 LCD pixel, and 7-segment digit comes straight from the hardware firmware.

Independent hardware preservation project: unaffiliated with or endorsed by any original hardware manufacturer.

> **OpenAM-NL3-HW vs. OpenAM-NL3:** `OpenAM-NL3-HW` executes genuine Lead 3 OS v1.20 firmware on emulated MC68331 + 6x DSP56362 silicon for maximum hardware sound accuracy (requires your own OS v1.20 ROM), while its sibling [OpenAM-NL3](https://github.com/alanmarcero/OpenAM-NL3) ([downloads](https://github.com/alanmarcero/OpenAM-NL3/releases/latest)) is a low-CPU clean-room C++ engine with a 576-voice polyphonic unison pool, 220 automatable parameters, and no ROM requirement. See [OpenAM-NL3-HW vs. OpenAM-NL3](#openam-nl3-hw-vs-openam-nl3) below for the full 778-case hardware benchmark and DAW performance breakdown.

![OpenAM-NL3-HW front panel](docs/screenshots/preview.png)

[Install plugins with OpenVST Manager](https://github.com/alanmarcero/alan-m-OpenVSTManager/releases/latest) | [All plugins at alanmarcero.com/plugins](https://alanmarcero.com/plugins)

## OpenAM-NL3-HW vs. OpenAM-NL3

Both plugins model the Lead 3 (OS v1.20) and ship with the same 256 programs (`Bank 1: NL3 rev3` and `Bank 2: NL2 for NL3`), but they make opposite engineering tradeoffs: **`OpenAM-NL3-HW` wins on hardware sound accuracy**, while **`OpenAM-NL3` wins on DAW CPU efficiency, polyphonic unison stacking, host automation, and zero-ROM convenience**.

### Architecture, CPU, and DAW workflow

| Dimension | `OpenAM-NL3-HW` (`v1.5.1`, Hardware Emulator) | `OpenAM-NL3` (`v0.3.8`, Clean-Room Engine) |
|---|---|---|
| Synthesis engine | Unmodified OS v1.20 firmware running on emulated `MC68331` (25.17 MHz) + 6x `DSP56362` (24-bit fixed-point / 56-bit MAC) + ESAI TDM + 18-bit DAC stage | Clean-room C++17 floating-point VA / 4-op FM engine (`Standard 1x` and `HQ 2x` oversampling), calibrated against physical OS v1.20 hardware |
| Firmware ROM required | Yes (user-supplied `Lead 3 OS v1.20` image; silent until loaded) | No (all 256 Alan Marcero programs work out of the box) |
| 64-sample ASIO CPU (48 kHz, 1.33 ms budget) | `13.1%` idle (`DSP0` + `MC68331` stay live for `HV=$3C` polling), `15.6-16.8%` median / `21.1-27.6%` P99 across 1-24 voices via whole-program `x86_64` `DSP56362` JIT + block-batched multi-core `SharedDspPool` (`0`-sample latency) | `< 0.1%` idle (`0.87 ms/s`), `~3.7%` 6-note Bank 1 average (`HQ 2x`), `~10.9%` (`1x`) / `~17.8%` (`HQ 2x`) at 24 voices |
| Polyphony and Unison Stacking | 24 hardware voices across 6 DSPs (true voice stacking divides note polyphony, matching hardware) + optional post-DAC stereo Analog Unison | 576-voice pool (`24 logical notes x 24 stacked voices`) with zero polyphony loss, per-voice filter/FM/drive stacking, stereo `Spread`, and `ANALOG` Unison Model (`60%` / `Full` / `Classic` + Body/Vintage) |
| Multitimbrality and outputs | 4-slot Performance architecture (`Slots A-D`), `Out A/B (Main)` + `Out C/D (Aux)` stereo buses, 704 KB Flash persistence | Single-slot Program architecture, single stereo output |
| Host automation and visual editing | 37 host parameters (20 synthesis CCs streamed over emulated 31.25-kbps UART; deep editing via hardware encoders + HD44780 LCD, plus Silicon Hardware Inspector) | All 220 parameters (116 core + `4 x 26` Morph matrix) directly host-automatable with sample-accurate response across 3 visual `EDIT` views |

### Voice budget and stacking

`OpenAM-NL3-HW` runs the unmodified OS v1.20 voice allocator across 6 emulated DSP56362 chips (4 voices per DSP = 24 hardware voices total):

- True hardware stacking (`Shift + Stack` / Chord Memory or layering Performance `Slots A-D`) draws from that 24-voice pool. A 4-voice stack uses 4 DSP voices per key, giving 6 simultaneous stacked notes total (holding 1 stacked key uses 4 voices and leaves 20 voices, or 5 more stacked keys, before voice stealing).
- Front-panel `Unison` adds the Lead 3's native 5 detuned virtual voices per note (2L / 1C / 2R) with zero extra voice cost, keeping full 24-note polyphony.
- Post-DAC `Analog Unison` (`2-12` voices) processes the stereo output after the DAC stage, also leaving all 24 hardware voices available.

`OpenAM-NL3` separates note polyphony from per-note voice stacking with a pre-allocated 576-voice pool (`24 logical notes x 24 stacked voices`), so a 4-voice (or 24-voice) true per-voice oscillator/filter/FM stack still plays up to 24 simultaneous notes, and can run together with the zero-voice-cost `NL3 UNISON` ensemble.

### Physical hardware A/B benchmark (778 cases across 9 suites)

Both plugins were measured against 44.1 kHz / 24-bit captures of a physical Lead 3 running OS v1.20 (`CC 16` front-panel Unison chorus forced off everywhere so deterministic synthesis and true `1-24` voice `Chord Memory / Stack` are compared cleanly). The `0-100` match score combines spectral RMSE, STFT log-spectral distance, amplitude envelope RMSE, relative level, spectral centroid, and pitch tracking (free-running oscillator and LFO phases across separate takes naturally bound multi-oscillator patch scores below `100`):

| Hardware Benchmark Suite | Cases | `OpenAM-NL3-HW` (`v1.5.1`) Mean / Median (`>=70` / `<50`) | `OpenAM-NL3` (`v0.3.8`) Mean / Median (`>=70` / `<50`) | Key takeaway |
|---|---:|---:|---:|---|
| `nl3_filters` (all 12 modes, `Classic`, `Dist LP`, `Multi`, `KBT`) | 93 | **89.9 / 91.1** (`87` / `0`) | 48.4 / 46.3 (`25` / `53`) | `NL3-HW` matches every 24-bit fixed-point filter topology (`0.00-0.03 dB` band bias, `0` cases `< 50`); clean-room diverges at high-resonance self-oscillation, `Dist LP` high-Q drive, `Multi Notch`, and `KBT` extremes. |
| `nl3_osc_sync_fm` (Hard Sync, Synced Noise, 2/4-op FM, 6 `OscMod` modes) | 86 | **82.4 / 89.1** (`68` / `8`) | 46.2 / 39.8 (`19` / `53`) | `NL3-HW` executes exact DSP56362 4-op FM feedback, Hard Sync harmonics, `OscMod DM`, `DIST`, and Filter FM; nonlinear/FM edge cases remain C++ approximations in clean-room. |
| `nl3_lfo_morph_ctrl` (LFOs, `4x26` Morphs, Pitch Bend, Vibrato) | 49 | **91.9 / 95.9** (`45` / `1`) | 62.3 / 60.7 (`21` / `14`) | Near-1:1 controller, LFO, and Morph tracking on `NL3-HW`. |
| `nl3_envs_amp` (Amp/Filter/Mod envelopes, level, linear pan) | 63 | **88.3 / 91.1** (`61` / `1`) | 68.5 / 79.6 (`41` / `11`) | Native `4096 Hz` PIT envelope curves on `NL3-HW`; clean-room degree-8 `-40 dB` ADSR closely tracks typical envelopes (`79.6` median). |
| `nl3_osc_waves` (all 6 waveforms, `Shape`, `Partial`, `KBT Off`, `Mix`) | 115 | **81.6 / 90.6** (`83` / `8`) | 62.2 / 67.8 (`55` / `31`) | Native DSP56362 wavetables and noise filters on `NL3-HW`; solid core waveform parity on clean-room. |
| `nl3_voice_glide_arp` (Mono/Poly Legato, Glide, Sub-Arp, 16-step Mask) | 41 | **79.5 / 83.3** (`34` / `3`) | 61.9 / 64.9 (`17` / `13`) | Firmware-exact voice allocation and Arp timing on `NL3-HW`; calibrated exponential Glide/Arp curves and LSB-first Mask on clean-room. |
| `nl3_true_stack` (true `1-24` voice `Chord Memory / Stack`, `CC 16 = 0`) | 55 | **62.1 / 62.2** (`10` / `6`) | 58.5 / 58.2 (`7` / `9`) | Closest suite: cross-take multi-voice phase beating limits raw waveform correlation on both, and `16-24` stacked voice levels match within `+/-0.23 dB`. |
| `Bank 1: NL3 rev3` (all 128 programs) | 128 | **68.7 / 68.7** (`59` / `12`) | 53.5 / 53.8 (`22` / `50`) | Complex 4-op FM, `Dist LP`, `Multi Peak/Notch`, Hard Sync, and Morph showcase patches strongly favor `NL3-HW`. |
| `Bank 2: NL2 for NL3` (all 128 programs) | 128 | **71.4 / 73.2** (`76` / `10`) | 61.5 / 62.9 (`40` / `29`) | Subtractive virtual-analog, trance, and acid patches play much closer on clean-room while `NL3-HW` retains a ~10-point lead. |

### Which plugin to choose

- **Use `OpenAM-NL3-HW` when sound accuracy comes first:** If you have the Lead 3 OS v1.20 ROM and want the exact 24-bit fixed-point character of the hardware (especially 4-op Dual Sine FM, Hard Sync, `Dist LP`, `Multi Peak/Notch` vocal/phaser filters, complex Morph patches, or 4-slot Performance layering), `OpenAM-NL3-HW` is effectively a physical Lead 3 inside your DAW. In low-latency 64-sample projects, whole-program `x86_64` `DSP56362` native JIT compilation and 5-worker block-batched TDM wavefront scheduling keep real-time ASIO load around `13%` idle and `16-17%` across 1-24 voices with zero added latency.
- **Use [OpenAM-NL3](https://github.com/alanmarcero/OpenAM-NL3) when DAW performance, polyphonic unison, and automation come first:** When you want a dozen live instances idling near `0%` CPU (`~11-18%` at 24 voices), huge 8-24x `UNISON STACK` supersaw chords across 576 voices without losing note polyphony, direct host automation across all 220 parameters and 3 dedicated `EDIT` pages, or turnkey installation with no ROM files.

## Bring your own ROM

No proprietary firmware or factory ROM files are included in this repository. Supply your own legally obtained Lead 3 OS v1.20 updater archive or extracted binary:

| File | Description |
|---|---|
| `Lead 3 OS v1.20 (via MIDI).zip` (or extracted `.exe` / `.bin`) | Lead 3 OS v1.20 firmware image (LZO1X decompression and 1's-complement checksum handled in memory) |

On startup, OpenAM-NL3-HW automatically searches:

1. Last loaded ROM path saved in settings
2. `<Documents>/OpenAM-NL3-HW/ROMs/` (and legacy `<Documents>/OpenNL3/ROMs/`)
3. `<Downloads>/`
4. `<cwd>/` and `<cwd>/roms/`

In steps 2-4, the file name must contain `lead 3`, `lead3`, or `nl3` (any letter case) and end in `.zip`, `.exe`, or `.bin`.

You can also click **Load ROM** in the top bar or drag and drop a `.zip`, `.exe`, or `.bin` onto the plugin window.

## Bundled patch banks

OpenAM-NL3-HW embeds two read-only native Lead 3 SysEx banks authored by Alan Marcero (256 programs total) at the top of the Patch Browser — **Alan M: NL3 rev3** (128 programs) and **Alan M: NL2 for NL3** (128 programs). When user Flash (`$350000`) is blank, these two banks also pre-populate Hardware Flash Banks 1 and 2 (`1:1-1:128` and `2:1-2:128`) so the front-panel 4-way **Navigator**, **Program / Data Dial**, and wrapper patch selector stay synchronized in both directions, starting on `1:1 BA Andy Moor`. Custom user Flash backups remain intact. See [presets/README.md](presets/README.md) for file sizes and SHA-256 checksums.

## Emulated hardware architecture

| Silicon component | Emulation details |
|---|---|
| Main CPU | Motorola MC68331 (CPU32 @ 25.166 MHz, `src/hw/Cpu68331.h/.cpp`): 32-bit ISA including `MULS.L`/`MULU.L`/`DIVS.L`/`DIVU.L`, `EXTB.L`, `MOVEC VBR`, Format `$0` exception frames, and Line-F `TBLU`/`TBLS`/`TBLUN`/`TBLSN` table-interpolation instructions (0 illegal ops across boot and runtime). |
| Synthesis DSPs | 6x Motorola DSP56362 (24-bit fixed-point / 56-bit MAC, `src/hw/Dsp56362.h/.cpp`, `src/hw/Dsp56362JitX64.h/.cpp`): complete ISA with whole-program `x86_64` native JIT (shared L1i program cache, compile-time `M0-M7` AGU specialization, dead-CCR liveness), causal block-batched multi-core TDM wavefront execution, and HI08 bootstrap ROM (0 unknown ops). |
| Audio routing | ESAI + DMA0/DMA1 4-channel TDM daisy chain (`DSP5 -> DSP4 -> DSP3 -> DSP2 -> DSP1 -> DSP0 -> 4x 18-bit DACs`) at native 44.1 kHz (2x oversampled 88.2 kHz internal voice synthesis with 12-tap FIR decimation and DAC offset calibration; MIDI A4 = `439.92 Hz`, within 0.3 cents). |
| Lock-step sync | MC68331 <-> DSP0 `HF3` (`HCR` bit 4) per-sample-pair synchronization and 4,096 Hz SIM Periodic Interrupt Timer (`PITR = 2`). |
| Memory | 256 KB SRAM (`$100000-$13FFFF`) + 1 MB Intel 28F008 Flash (`$300000-$3FFFFF`), with the 704 KB user filesystem at `$350000` persisted automatically inside DAW project state. |
| Displays | HD44780 2x16 backlit LCD with custom CGRAM descender glyphs (`0x08-0x0F`), active-low 3-digit 7-segment LED, and the 672-LED hardware matrix (`$13B840` + blink mask `$137B3C`). |
| Controls and I/O | All 26 infinite rotary encoders with live 15-LED rings, Master Program Dial, 4 analog pots, wooden Pitch Stick, stone Mod Wheel, front-panel switches, playable 49-key keybed, and QSM SCI MIDI UART (Note, CC, Pitch Bend, Aftertouch, `.syx` import, MIDI Out). |

See [docs/HARDWARE.md](docs/HARDWARE.md) for the reverse-engineered memory map, HI08/ESAI/DMA protocol, and front-panel matrix tables.

## Silicon hardware inspector and controls

Click **Silicon** in the top bar to open the collapsible Silicon Hardware Inspector rack showing live 6x DSP56362 load cards, 4x ESAI DAC meters, wide stereo oscilloscope, and MC68331 CPU32 telemetry:

![OpenAM-NL3-HW Silicon Hardware Inspector](docs/screenshots/opennl3-inspector.png)

- Drag vertically or scroll over any of the 26 infinite encoders (hold `Shift` for fine resolution) and the Master Program Dial; double-click analog pots or the Mod Wheel to reset.
- Click on-panel **SHIFT** to latch (or use top-bar **Init Sound** / **Init FM** buttons) for hardware secondary functions (`Init`, `FM Init`, `Edit`, `Stack`, `Panic`, `Sync`, `KBT Off`, `Osc2Byp`, `Filt.Env`, `Clear`, `Paste`), and click any **MORPH ASSIGN** button (`VEL`, `KBD`, `A.T.`, `WHL`) to latch hardware morph mapping while dragging encoders.
- On a fresh startup once booted, Hardware Flash Banks 1 and 2 hold **Alan M: NL3 rev3** (`1:1-1:128`) and **Alan M: NL2 for NL3** (`2:1-2:128`) with Slot A selected on `1:1 BA Andy Moor` (press **Init Sound** or `Shift + Sound` anytime for a plain initialized sawtooth). Play via MIDI, the velocity-sensitive 49-key keybed (`C2-C6`), QWERTY (`Z-M` = C3-B3, `Q-I` = C4-C5), or the **Audition** chord toggle. Press `Esc` or **Panic** for All Notes Off.
- Click **Import .syx** (or drag and drop a `.syx` patch/bank) to load Lead 3 programs through the MC68331 MIDI UART.

## Building from source

Requires CMake 3.22+ and a C11/C++17 compiler. Formats default to VST3, CLAP, and Standalone, plus AU on macOS and LV2 on Linux. JUCE 8.0.9 is fetched from GitHub unless `-DOPENNL3_JUCE_DIR=/path/to/JUCE` is set.

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
```

On Windows with LLVM `clang-cl`, Ninja, and `xwin`:

```powershell
.\build.ps1
```

Outputs are written under `build/OpenNL3_artefacts/Release/` (`VST3/OpenAM-NL3-HW.vst3`, `CLAP/OpenAM-NL3-HW.clap`, `AU/OpenAM-NL3-HW.component` on macOS, `LV2/OpenAM-NL3-HW.lv2` on Linux, and `Standalone/OpenAM-NL3-HW`).

### Running tests

```bash
./build/nl3_tests
```

The headless screenshot tool builds as `OpenNL3Shot` (`-DOPENNL3_SNAPSHOT=ON`, enabled by default).

## License

Distributed under the **GNU Affero General Public License v3.0 (AGPL-3.0)** — see [LICENSE](LICENSE) and [THIRD_PARTY.md](THIRD_PARTY.md). Bundled UI fonts under `fonts/` are licensed under the SIL Open Font License 1.1 (`fonts/OFL-*.txt`).
