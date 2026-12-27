# Credits and licences

The repository as a whole is GPL-3.0-or-later. Files without a line below were written for this project.

## Code from others in this repository
| Files | From | Licence |
|---|---|---|
| `5-bluetooth/fw/app/ble_diag.h` (unchanged), `ble_ll.c`, `ble_ll.h`, `ble_batt.c`, `ble_batt.h`, `ble_att.c`, `ble_att.h` (changed), `ble_sys.h`, `ble_up.h` (cut down) | [SESoid](https://github.com/steanlab/gecko-slide), commit 84104ff, Copyright (c) 2026 Siarhei Besarab (steanlab) | GPL-3.0-or-later |
| `5-bluetooth/fw/app/app.c` (radio events, advertising loop), `panel.c` (state machine), `proto.c`, `proto.h` (upload scheme), `parts.c` (pins) | written for this label, with parts from or modelled on SESoid | GPL-3.0-or-later |
| `5-bluetooth/web/index.html`, `sender/esl_send.py` | own code; idea and Bluetooth service layout from SESoid, and a few short passages of the page follow SESoid's page | GPL-3.0-or-later |
| `5-bluetooth/fw/config/sl_device_init_dcdc_config.h` | Gecko SDK 4.4.1, Copyright 2022 Silicon Laboratories Inc. One value changed, marked in the file | Zlib (its own header; fits GPL-3.0) |
| `LICENSE` | Free Software Foundation | verbatim copies allowed |

SESoid's repository was renamed to gecko-slide; both names mean the same project. Its author also offers a commercial licence; ask there, not here.

## How the screen driver came about
The driver is in `4-first-picture/panel/panel.c` and `5-bluetooth/fw/app/panel.c`. It was written from scratch for this label (by Claude, for this project) after reading Pervasive Displays' public drivers and the UC8253 data sheet. It takes only facts from them: the command numbers, their order, the values sent, the waiting times and the place of the panel setting in the panel's memory. No code, comment or table was copied. The checks before high voltage, the switching off and the refusal of unknown panels are our own. The version in `5-bluetooth` also uses the state machine style of SESoid's `ble_panel.c` (GPL-3.0-or-later).

In December 2026 all files here were compared by program with the sources that were read: SESoid, the Pervasive Displays drivers, hacking-imagotags, OpenEPaperLink's Tag_FW_EFR32xG22 (CC BY-NC-SA 4.0), [imagotag-vusion-esl-reverse-engineering](https://github.com/TenOfNine/imagotag-vusion-esl-reverse-engineering) (no licence chosen) and parts of the Gecko SDK. Outside SESoid and the Silicon Labs settings file, only standard lines were alike, such as include lists, register names and the usual layout of a linker file.

## Knowledge from others, no code copied
- Panel command order: Pervasive Displays' public drivers [PDLS_EXT3_Basic_Global](https://github.com/PervasiveDisplays/PDLS_EXT3_Basic_Global) and [Pervasive_Wide_Small](https://github.com/PervasiveDisplays/Pervasive_Wide_Small), and UltraChip's UC8253 data sheet. **Unclear licence:** both drivers ship a CC BY-SA 4.0 licence file, while the source file we read says "All rights reserved". Only command numbers, their order and waiting times are used here, in newly written code.
- Pins and the idea to drive the panel over SWD: [hacking-imagotags](https://github.com/georgestephanis/hacking-imagotags) (GPL-2.0-or-later, some parts Apache-2.0).
- Debug port and unlock: ARM ADIv5.2, Silicon Labs AN1303; the hint about access port 3 comes from pyOCD's issue notes.
- `5-bluetooth/fw/common/iflash.c` uses the register sequence of Silicon Labs' `em_msc.c` (Zlib).

## Needed to build, not included
- **Gecko SDK 4.4.1** (Silicon Labs Master Software License Agreement for large parts) with the closed radio library RAIL. `get_tools.py` and `get_raillib.py` fetch them from Silicon Labs' GitHub; its licence applies to you when you use them.
  **Do not publish built label firmware:** GPL-3.0 code linked with that closed library has no clear permission to be passed on in binary form (and the file contains your key). Sharing the source is not affected.
- Build tools from the public image `ghcr.io/nabucasa/silabs-firmware-builder`, SESoid itself (fetched for its project file), PlatformIO, the Arduino core for ESP32 (LGPL-2.1-or-later), Unicorn, Zig, Pillow, Bleak.
- The panel's own memory belongs to its maker and is not here. `tools/make_test_memory.py` makes a random stand-in with the same checksum for the simulations.
