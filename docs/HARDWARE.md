# Lead 3 Hardware Architecture & Reverse-Engineered Memory Map

This document records the hardware architecture verified by executing the unmodified **Lead 3 OS v1.20** firmware inside OpenNL3.

## 1. System Overview

- **Host CPU:** Motorola **MC68331** (CPU32 core, 25.165824 MHz = 32.768 kHz XTAL × 768)
  - On-chip SIM (Periodic Interrupt Timer running at **4,096 Hz** with `PITR = 2, PTP = 0`, vector `$40`, IPL 1)
  - On-chip QSM (SCI MIDI UART at 31,250 baud, vector `$42`; QSPI 8-channel continuous ADC scanner at `$FFFD00–$FFFD0F`)
  - On-chip GPT (Keyboard row sense at `$FFF907`, LCD contrast PWM at `$FFF927`)
- **Synthesis Engine:** **6× Motorola DSP56362** 24-bit fixed-point DSPs (4 voices per DSP = 24 voices total)
  - Bootstrapped at startup via each DSP's built-in **HI08 Host Interface Bootstrap ROM** (`word 0 = count`, `word 1 = start P-addr`, `words 2..N+1 = 24-bit P-memory words`)
  - Audio chained in series over **ESAI + DMA0/DMA1** 4-channel TDM: `DSP5 → DSP4 → DSP3 → DSP2 → DSP1 → DSP0 → 4× 18-bit DACs`
  - External DAC sample rate is **44,100.0 Hz** (`2×` oversampled **88.2 kHz** internal voice DSP with a 12-tap FIR decimator producing 2 stereo/quad frames per `DO FOREVER` loop iteration at `P:$014D`)
  - ESAI `TCR = $007900`: 18-bit right-justified signed PCM with a hardware DAC offset bias of `-341` (`$FFFEAB`) added by `DSP0` at `P:$0168`
- **CPU ↔ DSP0 Lock-Step Sync:** `DSP0` toggles `HI08 HCR` bit 4 (`HF3`, visible on the MC68331 bus as `ISR` bit 4) once per native audio sample pair (`P:$0153: BCHG #4, X:$FFFFC2`). The MC68331 voice-trigger routine (`$117A50–$117A78`) polls `HF3` transitions to synchronize voice gate-on writes with DSP frame boundaries.

## 2. MC68331 Memory Map

| Address Range | Size | Hardware Peripheral |
| :--- | :--- | :--- |
| `$0FE800` | 2 B | 49-key Fatar keybed column strobe (`W16`) |
| `$0FF000–$0FF005` | 6 B | Panel LED matrix shift outputs & encoder mux (`$0FF005`) |
| `$0FF006–$0FF007` | 2 B | 3-digit active-LOW 7-segment display data & digit strobe |
| `$0FF008–$0FF009` | 2 B | Secondary button matrix mux (`$0FF009`: `0x70, 0xB0, 0xD0, 0xE0`) |
| `$0FF00A–$0FF00B` | 2 B | HD44780 2×16 LCD data (`$0FF00A`) & RS/E strobe (`$0FF00B`, read returns hardware ID: `1` = NL3 Keyboard, `3` = NR3 Rack) |
| `$0FF0F7` | 1 B | Active-LOW button matrix sense + Master Program Dial quadrature bits `1..0` |
| `$0FF0FD–$0FF0FE` | 2 B | Quadrature encoder columns + primary button nibbles (`$101108`) |
| `$0FF800–$0FF9FF` | 512 B | 6× DSP56362 HI08 Host Interfaces (active-LOW chip-select on address bits `3..8`, register index on bits `0..2`; supports broadcast writes to multiple DSPs simultaneously) |
| `$100000–$13FFFF` | 256 KB | Main SRAM (MC68331 OS v1.20 code loaded at `$100000`, `0x317A8` bytes; LED matrix at `$13B840`, blink mask at `$137B3C`) |
| `$300000–$3FFFFF` | 1 MB | Intel 28F008 Flash (DSP56362 firmware + wavetables at `$300164`, `0x7F94` bytes; user Patch/Perf filesystem at `$350000–$3FFFFF`) |
| `$FFF900–$FFFFFF` | 1.8 KB | MC68331 On-Chip Peripherals (GPT `$FFF9xx`, SIM `$FFFAxx`, QSM/SCI `$FFFCxx`, QSPI ADC RAM `$FFFD00–$FFFD1F`) |

## 3. QSPI ADC Channel Ring Mapping (`$FFFD00–$FFFD0F`)

Logical ADC channels are rotated by 1 slot inside QSPI RX RAM (`$1222DA`):

| QSPI RAM Slot | Logical Channel | Hardware Function |
| :--- | :--- | :--- |
| `qspiRx[0]` (`$FFFD00`) | Ch 7 | Wooden Pitch Stick (`0x0080` center, auto-calibrated during boot) |
| `qspiRx[1]` (`$FFFD02`) | Ch 0 | Master Level potentiometer (writes `DSP0..5 X:$0B`) |
| `qspiRx[2]` (`$FFFD04`) | Ch 1 | ARP Rate potentiometer |
| `qspiRx[3]` (`$FFFD06`) | Ch 2 | Glide Rate potentiometer |
| `qspiRx[4]` (`$FFFD08`) | Ch 3 | Unison Amount potentiometer |
| `qspiRx[5]` (`$FFFD0A`) | Ch 4 | Channel Aftertouch (active-LOW FSR: `0x00FF` released, `0x0040` full pressure) |
| `qspiRx[6]` (`$FFFD0C`) | Ch 5 | Control Pedal (gated by SIM Port E `$FFFA11` bit 3 plug-detect) |
| `qspiRx[7]` (`$FFFD0E`) | Ch 6 | Stone Mod Wheel (`0x0000–0x00FF` → `CC 1`) |

## 4. ROM Packaging Format (`Lead 3 OS v1.20`)

The OS v1.20 updater executable embeds a compressed firmware payload containing two LZO1X-compressed blocks verified by a 1's-complement checksum:
- **MC68331 OS Code:** `0x317A8` bytes loaded to SRAM `$100000`
- **DSP56362 Firmware & Wavetables:** `0x7F94` bytes loaded to Flash `$300164`

## 5. Front-Panel Matrix & LED Ring Map

- **LED Matrix (`$13B840`, 84 bytes = 672 active-LOW LEDs):** Byte-addressed (`byte = ledId >> 3`, `bit = ledId & 7`, `0 = ON`). Every 15-LED encoder ring occupies a 16-LED aligned pair (`bits 0..14` clockwise from 7:30 to 4:30), with single status LEDs and 6-LED selector groups (`$100C6A`, bit order `{4, 2, 0, 1, 3, 5}`) interleaved on every third 16-LED row.
- **26 Infinite Encoders:** Scanned via `$101108` into `$13AB74` (4 big-endian 16-bit words) with clockwise Gray transition sequence `0 → 2 → 3 → 1` (`$12952C`), mapped via `$128326` to the knob descriptor table at `$12EE7C`.
- **80-Bit Button Matrix:** Scanned via `$101108` (`$13B834–$13B838`) and `$1011CA` (`$13B839–$13B83D`), debounced at `$1240E0` (`Shift = btn 9`, `Sound / Init Sound = btn 36`, `Synth / Init FM = btn 35`, `Slots A..D = btns 74, 76, 77, 78`).
