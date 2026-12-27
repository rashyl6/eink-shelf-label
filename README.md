# A second life for an e-ink shelf label

![The label in a wooden frame, showing a drawn face with sunglasses and the word "Sigma"](images/framed-label.jpg)

This used to be a price tag on a shop shelf. It now runs its own firmware, gets its pictures over Bluetooth and sits in a picture frame. No wires, and still on its original battery.

This was my first soldering project. I described what I wanted, and Claude wrote the code and ran the tests.

> **Status:** working. This page is the write-up. The source code is not in here yet, see [What is missing](#what-is-missing).

## The label

| | |
|---|---|
| Model | SES-imagotag VSway 4.5 BWR GU510 |
| Screen | 4.37 inch, 480 x 176 pixels, black / white / red |
| Panel | 437-JS-0C, controller UltraChip UC8253 |
| Chip | Silicon Labs EFR32FG22, 256 KB flash, 32 KB RAM |
| Battery | 3.0 V, soldered in place |

## How it was done

1. **Find the programming pins.** A spare XIAO ESP32-C3 was soldered to the label with five wires and searched the test pads for the chip's debug port (SWD).
2. **Unlock the chip.** It was locked, so the original program could not be read or saved. Unlocking erases it for good.
3. **Draw a first picture.** A small program drew one picture straight from the chip's memory. It came out sharp but mirrored, which was then corrected.
4. **Write a Bluetooth firmware.** Built on the open project SESoid, with its own boot loader and safe wireless updates.
5. **Test before cutting.** The wires came off only after a 15-stage test, 12 resets at awkward moments and a range test at the final spot.
6. **Cut the wires and frame it.** The label answered over Bluetooth on the first try after the cut, and again the next day.

### Wiring

| Wire | On the label | XIAO ESP32-C3 |
|---|---|---|
| Black | Ground | GND |
| Red | Data (SWDIO) | D1 |
| Green | Extra test pad, not needed | D2 |
| Yellow | Clock (SWCLK) | D3 |
| Brown | Reset | D4 |

The label runs on its own battery. Do not feed power into it from the programmer.

## Technical notes

### Screen

| Chip pin | Use |
|---|---|
| PC0 | Data |
| PC1 | Clock |
| PC2 | Chip select |
| PC3 | Data / command |
| PC4 | Reset |
| PC6 | Panel supply, low = on |
| PA7 | Busy, low = busy |

Sequence that works on this panel (hex):

| Step | Command | Data |
|---|---|---|
| Soft reset, wait 5 ms, wait for busy | `00` | `0E` |
| Temperature (21 °C) | `E5` | `15` |
| Use the temperature above | `E0` | `02` |
| Panel setting | `00` | `CF 0D` |
| Black plane | `10` | 10 560 bytes |
| Red plane | `13` | 10 560 bytes |
| Power on, wait for busy | `04` | |
| Refresh, wait for busy | `12` | |
| Power off, wait for busy | `02` | |

- **Panel setting:** `CF 0D` was read from this panel's own memory at `0x0FB4`. Check yours before you turn the high voltage on.
- **Time:** one refresh takes about 22 seconds at 21 °C.
- **Picture format:** 480 lines of 22 bytes per plane, top bit first. Line *n* appears at column 479 - *n*.
- **Colours (black bit / red bit):** white 0/0, black 1/0, red 0/1.

### Flash layout

| Start | Size | Content |
|---|---|---|
| `0x00000` | 8 KB | Boot loader |
| `0x02000` | 16 KB | State log |
| `0x06000` | 104 KB | Program copy A |
| `0x20000` | 104 KB | Program copy B |
| `0x3A000` | 24 KB | Picture |

### Wireless updates that cannot lock you out

With the wires gone, a bad update could have made the label unreachable. These are the safeguards:

- An update goes to the copy that is not running, and is checked there first.
- The new version runs on trial. If it is not confirmed over Bluetooth within 10 minutes or 3 starts, the label goes back to the old one.
- After 5 crashes in a row, the other copy takes over.
- A watchdog restarts the label if it hangs, also in deep sleep.

### Security

- The label and the sender share a secret 32-byte key.
- Commands and uploads are signed (HMAC-SHA-256) with a fresh random number for each connection, so recorded messages cannot be replayed.
- Without the key, anyone nearby can connect briefly and read the status, but not change anything.
- Pictures are not encrypted.

### Battery life

The label listens for contact every 10 seconds. These figures are **estimates for a new 950 mAh cell, not measurements**:

| Pictures per day | Estimated life | Range |
|---|---|---|
| 1 | 6.8 years | 5.6 to 7.4 |
| 4 | 3.8 years | 2.5 to 4.7 |
| 24 | 1.0 year | 0.6 to 1.4 |

## What I learned

- **Check the wiring first.** The chip did not answer at first because one wire sat on the wrong pad.
- **Use a wall charger, not a power bank.** The label restarted once during a range test on a power bank. That did not happen again on a wall charger.
- **A few metres matter.** The first range test failed. Moving the label closer to the computer fixed the signal.
- **Do all testing before cutting.** Failed tests cost only time while the wires were still on.

## What is missing

- The source code. It needs to be cleaned of private details before it can be added.
- A licence. Parts of the firmware build on SESoid (GPL-3.0), so the code will need to follow that licence.

## Thanks to

- **SESoid** by steanlab (GPL-3.0): the base for the Bluetooth firmware.
- [**hacking-imagotags**](https://github.com/georgestephanis/hacking-imagotags) by georgestephanis: how unlocking works on a similar label.
- **PDLS_EXT3_Basic_Global** by Pervasive Displays: public driver code for related screens.
