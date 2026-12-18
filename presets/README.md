# Bundled Preset Banks

Native Clavia Nord Lead 3 OS v1.20 SysEx program banks authored by Alan Marcero (256 programs total), embedded read-only at the top of the OpenAM-NL3-HW Patch Browser.

| File | Browser Bank Name | Programs | Size (bytes) | SHA-256 |
|---|---|---:|---:|---|
| `Alan_M_NL3_rev3.syx` | Alan M: NL3 rev3 | 128 | 33,408 (`128 x 261`) | `b6210e25dc1b149f9bb2540a09e677aa92172f4037c0635113974b8cc4b62aaf` |
| `Alan_M_NL2_for_NL3.syx` | Alan M: NL2 for NL3 | 128 | 33,408 (`128 x 261`) | `acf4159a6abc208546e9427703d152f80594e4d8ca6efa5a9d721f263715818e` |

- Each file contains 128 concatenated 261-byte Nord Lead 3 program dumps (`F0 33 7F 09 ... F7`), copied verbatim from `OpenAM-NL3/presets/`.
- On a fresh startup (and when loading a ROM interactively), **Alan M: NL3 rev3** is the primary bank and slot 0 (`BA Andy Moor`) is loaded into the active-slot edit buffer without touching user Flash banks.
- Selecting a patch retargets that single 261-byte dump to the active-slot edit buffer (`0x20 0x04 0x00`) over the emulated MIDI UART so user Flash banks are not overwritten. A user-supplied Nord Lead 3 OS v1.20 ROM must be loaded first.
- No proprietary Clavia firmware or factory ROMs are included in this directory or repository.
