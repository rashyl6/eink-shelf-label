#!/bin/bash
# Image check, simulations, firmware for the board (over Wi-Fi: c3, over USB: usb). Flashes nothing.
set -euo pipefail
cd "$(dirname "$0")"; . ../../tools/board.sh
umask 077
python3 make_image.py
# the way to the stopped core is the one that worked in 4-first-picture, except for two lines
python3 -I - <<'Q'
j=open('../../4-first-picture/src/job.h').read(); a=j.index("  // ---- From here to the next line of dashes"); b=j.index("  // "+"-"*60,a+100)
new=open('src/stop.inc').read().splitlines(); old=j[a:b].splitlines()
extra=[l for l in new if 'secureBoot' in l or 'secure boot word' in l]; assert len(extra)==2 and [l for l in new if l not in extra]==old
print('stop method: the same as in 4-first-picture')
Q
g++ -std=c++17 -O2 -Wall -Wextra -Wno-misleading-indentation -o .t test/test_job.cpp &  A=$!
g++ -std=c++17 -O2 -Wall -Wextra -Wno-misleading-indentation -Wno-unused-function -DREAL -o .treal test/test_job.cpp & B=$!
wait $A; wait $B
P=(); for p in 0 1 2 3; do ./.t $p > .t$p.log & P+=($!); done; ./.treal > .t4.log & P+=($!)
bad=0; for p in "${P[@]}"; do wait $p || bad=1; done
cat .t?.log; [ $bad = 0 ] || { echo "SIMULATION FAILED"; exit 1; }
pio run -e c3 -e usb
O=$(ls "${PLATFORMIO_CORE_DIR:-$HOME/.platformio}"/packages/toolchain-riscv32-esp/bin/*objdump | head -n 1)
for e in c3 usb; do
  $O -d .pio/build/$e/firmware.elf > .t.dis; grep -q 0x40009 .t.dis || { echo 'no disassembly'; exit 1; }
  if grep -iE 'lui.*0x430[cf]' .t.dis; then echo 'device erase or lock command found'; exit 1; fi
  python3 -I - $e <<'Q'
import sys
b=open(f'.pio/build/{sys.argv[1]}/firmware.bin','rb').read(); d=open('../out/full.bin','rb').read()
assert d in b, 'image not in the firmware'
# as a 4-byte constant (always aligned) or built by an instruction. Anywhere else the bytes are part of a table of the Wi-Fi library.
i=b.index(d)
for w in ('00000f43','00000c43'):
    k=-1
    while (k:=b.find(bytes.fromhex(w),k+1))>=0: assert k%4 or i<=k<i+len(d), hex(k)
print(sys.argv[1]+': checked image is inside; device erase and lock commands are absent;', len(b), 'of', 0x1C0000, 'bytes')
Q
  chmod 600 .pio/build/$e/firmware.*
done
