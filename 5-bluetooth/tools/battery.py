#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Battery life estimate. DS = Silicon Labs' EFR32FG22 data sheet (preliminary rev 0.4, typical values at 25 C). GUESS = not measured, not from a data sheet."""
# --- the label's program as built (converter of the chip off)
EM2 = 1.94               # uA  DS   deep sleep, all RAM kept, crystal clock, no DC-DC
BOARD = 3.0              # uA  GUESS panel switch, memory chip, NFC, leakage
TX, RX = 8.2, 3.6        # mA  DS   6 dBm / receiving 1 Mbit/s, but with the converter on
NO_DCDC = 1.5            #     GUESS the same without the converter (1.8 V instead of 3.0 V, 90 % efficiency)
ADV = 3 * (0.376 * TX + 0.774 * RX) * NO_DCDC + 3.0 * 2.5     # uC per advertisement: times from the program; + 3 ms at 2.5 mA for waking up, GUESS
CONNECTED = 50 * 2.5     # mC  GUESS 50 s connected (sending, then waiting for the panel); core 1.6 mA (DS: 41 uA/MHz) + radio
REFRESH = {"low": 60, "middle": 160, "high": 400}             # mC  GUESS 20 s at 3 / 8 / 20 mA
AFTER = 240 * ADV / 1000                                      # mC  2 minutes every 0.5 s after the contact
USABLE = 0.8             #     GUESS part of the 950 mAh that can be used
SELF = 0.01              # /year    maker's sheet of a sister cell (Ultralife CP114951): less than 1 %

def parts(every, pics, refresh="middle"):                      # mAh per day
    sleep = (EM2 + BOARD) * 24 / 1000
    listen = ADV / every * 24 / 1000
    picture = pics * (CONNECTED + REFRESH[refresh] + AFTER) / 3600
    return sleep, listen, picture
def years(every, pics, mah, refresh="middle"):
    return mah * USABLE / (sum(parts(every, pics, refresh)) + 950 * SELF / 365) / 365

if __name__ == "__main__":
    print(f"one advertisement {ADV:.0f} uC; one picture {(CONNECTED + REFRESH['middle'] + AFTER) / 3600:.3f} mAh (low {(CONNECTED + REFRESH['low'] + AFTER) / 3600:.3f}, high {(CONNECTED + REFRESH['high'] + AFTER) / 3600:.3f})")
    print("| Listens every | Pictures a day | New, 950 mAh | Half left | Range, new | Sleep / listening / pictures |\n|---|---|---|---|---|---|")
    for e in (2, 5, 10, 30):
        for p in (1, 4, 24):
            a = parts(e, p); s = sum(a)
            print(f"| {e} s | {p} | {years(e, p, 950):.1f} years | {years(e, p, 475):.1f} years | {years(e, p, 950, 'high'):.1f}-{years(e, p, 950, 'low'):.1f} | {' / '.join(f'{100 * x / s:.0f} %' for x in a)} |")
    s, l, p = parts(10, 1)
    slow = l * (16 + 8 * 10 / 15) / 24
    print(f"night: 15 s instead of 10 s for 8 hours saves {100 * (l - slow) / (s + l + p):.1f} % (10 s, 1 picture a day); 15 s all day {100 * (l / 3) / (s + l + p):.1f} %")
