# The label's own Bluetooth firmware

Two copies of the program and a small boot loader in the chip's flash (`fw/common/esl.h` has the memory map). An update always goes to the copy that is not running, is checked there, and has to be confirmed over Bluetooth, otherwise the label goes back by itself. After every reset the boot loader stays awake for 2 seconds with everything unlocked, so the wires always get in. Every picture and command carries a code made with your key; pictures are not encrypted.

## 1. Tools and key (once)
```
python3 tools/make_key.py
python3 get_tools.py && python3 get_raillib.py    # about 6 GB to $EFR_BUILD (default ~/efr-build; export it if you change it)
bash tools/generate.sh                            # SESoid's project + Silicon Labs' start-up code
```
## 2. Build and test
```
python3 tools/build.py fw 1       # version 1: out/full.bin and the update files. They contain your key
bash test/run_all.sh              # about 2 minutes, no label needed
flasher/build.sh                  # simulates every interruption of the writing, then builds the writer
```
Run `../4-first-picture/build.sh` before: the web test uses its picture. The compile runs in a sandbox without network (`sandbox.sh`).

## 3. Write it into the label, wires on
Over the cable, so that the key never travels through the air:
```
flasher/flash.sh cable
flasher/usb_job.py write          # about 5 minutes; stops before erasing anything if the chip demands signed programs
flasher/usb_job.py start
```
(`flash.sh usb` + `run.sh write|start` do the same over Wi-Fi.) A run that breaks off can simply be repeated. If your user may not open the port, join the group `dialout`.

## 4. Use it
```
cp secret/key.hex sender/         # or: export ESL_KEY_FILE=...
sender/esl_send.py status
sender/esl_send.py picture photo.png --dither
sender/esl_send.py update out/    # after: python3 tools/build.py fw 2
sender/esl_send.py interval 10    # how often it listens, 1 to 15 s
```
`web/index.html` sends a picture from Chrome on Android; serve it over https or open it from localhost.

## 5. First start, in this order
Do not go on before a step has passed.
1. `status` in the first 3 minutes (the label calls ten times a second then): crashes 0, about 3.0 V, spare_ok.
2. `status` again after 1 and 10 minutes: the uptime goes on without a jump.
3. Leave it alone for 10 minutes, then `status` a few times: it wakes from deep sleep.
4. 15 minutes untouched, then `usb_job.py enter`, three times: **the wires get in after deep sleep.** If not, stop here and take nothing off.
5. One picture. About 22 s refresh.

Nothing heard: `usb_job.py enter` prints the radio's counters. First suspect: the tuning value of the 38.4 MHz crystal, which came from another label.

## 6. Before you remove a wire
`sender/esl_send.py accept out/ pictures`, `update`, `interrupt`, `crash` (one at a time), a night of sleep, and `status` from where the label will hang: better than about -85 dBm. And a copy of the key in a safe place.

Then: unplug the XIAO, cut **RESET first and ground last**, one wire at a time, and insulate every end by itself. RESET touching ground keeps the label dead.

## Battery
`tools/battery.py` estimates years for 950 mAh, mostly from data sheet values and guesses; nothing has been measured. With one picture a day and 10 s listening it says about 7 years, with 24 pictures a day about one. The voltage stays near 3 V for most of the cell's life and does not show how much is left.

## Known limits
- The boot loader cannot be updated over Bluetooth, on purpose. A lost key also means wires again.
- The panel driver takes only the panel described in [BUILDING.md](../BUILDING.md).
- Sleep current and the NFC chip are untested.
