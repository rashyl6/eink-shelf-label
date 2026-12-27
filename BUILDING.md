# Building it yourself

The story, the photo and the technical notes are in [README.md](README.md). This file is how to repeat it.

Code to take over a used electronic shelf label: find its debug pins, unlock the chip, draw a first picture over the wires, and then give it its own Bluetooth firmware so that the wires can come off.

**The original was tested on exactly one label; this cleaned copy has passed builds and simulations but has not been tried on hardware.** The label: SES-imagotag VSway 4.5 BWR GU510 (EDF3-0450-B), 4.37" black/white/red, 480x176, panel E2437JS0C2 (controller UC8253), chip EFR32FG22 with 256 KB flash. Another model needs other values, and the programs stop when something looks different.

- **The unlock erases the factory program for good.** There is no way back and no copy can be made first. Only do this to a label you own.
- The e-paper panel uses high voltage while it draws. The programs always switch it off again and never repeat a refresh by themselves.
- No warranty, at your own risk. You can end up with a dead label.

## What you need
- A Seeed XIAO ESP32-C3, thin wires, a soldering iron.
- Linux with `g++`, `curl`, `node`, `bwrap` (bubblewrap), `rsync`, `git`, and `pip install platformio -r requirements.txt`. The font DejaVu Sans Bold for the example picture.
- For step 5: about 6 GB of disk for Silicon Labs' tools, and a computer with Bluetooth or Chrome on Android.

## Wiring
| XIAO | Label |
|---|---|
| GND | ground |
| D3 (GPIO5) | SWCLK, dot 4 on our label |
| D1 (GPIO3) | SWDIO, dot 5 |
| D4 (GPIO6) | RESET (open drain, never driven high) |
| D2 (GPIO4) | optional, dot 7, only an input |

**Never connect the XIAO's 3V3 or 5V to the label.** The label runs on its own battery (about 3 V), which stays in and must never be charged. 1 kOhm in series with the signal wires is a good precaution.

## Settings, passwords and keys: make your own
```
cp config.example.env config.env      # then fill in OTA_PASS (openssl rand -hex 12)
python3 5-bluetooth/tools/make_key.py # step 5: the label's own key, made once
```
Nothing in this repository contains a key or password. `config.env`, `secret/`, everything built and everything read from your chip are in `.gitignore`. **Built label firmware contains your key: never publish it.** Keep a copy of the key somewhere safe; without it only the wires get in.

The board needs your Wi-Fi once: open its USB serial line (115200 baud) and send `wifi <name>|<password>`. It is stored in the board and survives the next steps.

## The steps
The programs for the XIAO have numbers that show on their page: 4, 5 and 9 in steps 2, 3 and 4, and 50 (Wi-Fi) or 60 (cable) for the writer in step 5. The numbers in between were attempts that are not here.

Each folder has `build.sh` (simulation first, then the program for the XIAO; flashes nothing) and `flash.sh usb|ota`.

| Folder | What it does | Then |
|---|---|---|
| `1-pin-finder` | Tries which dots are SWCLK and SWDIO. Can only ask for the chip's ID | open `http://<board>/` on a phone and touch the dots with the probe wire. Here D1 is dot 5, D2 dot 7 and D3 the loose wire |
| `2-read-and-unlock` | Reads the lock status. One guarded erase that unlocks | `./unlock.sh`. `./read.py <board>` copies a chip that is not locked |
| `3-chip-check` | Reads the blank chip and asks the panel who it is. No high voltage | `./run.sh` |
| `4-first-picture` | Draws one picture from the label's RAM; the flash stays blank | `./run.sh`. Change the picture in `panel/picture.py` |
| `5-bluetooth` | Boot loader, Bluetooth firmware, writer, sender | its own [README](5-bluetooth/README.md) |

`2` accepts only a chip with the ID and Secure Engine version of our label (`LABEL_DPIDR`, `LABEL_SE` in `src/swd.h`).

## If the panel program refuses your panel
It reads the panel's own memory and compares setting (`CF 0D`) and checksum (`OTP_SUM`) with our panel before it uses high voltage. A label of the same type can hold other data, for example from another production batch; we have only seen one. `run.sh` then ends with `panel-refused`, prints the setting and the four checksums and saves the memory as `backup/*/otp.bin`. Go on only if all four checksums are the same and the setting is `CF 0D`; then put your checksum in **both** `4-first-picture/panel/panel.c` and `5-bluetooth/fw/app/panel.c`. With another setting, find the panel's data sheet first.

## Licence
GPL-3.0-or-later, see [LICENSE](LICENSE). The Bluetooth part is built on [SESoid](https://github.com/steanlab/gecko-slide) by Siarhei Besarab (steanlab). Who made what, and the exceptions: [CREDITS.md](CREDITS.md).
