#!/bin/bash
# Picture, panel program, simulations, firmware. Flashes nothing. Needs: pip install pillow ziglang unicorn
set -euo pipefail
cd "$(dirname "$0")"; . ../tools/board.sh
$PYTHON panel/picture.py
$PYTHON panel/make.py
$PYTHON test/test_mirror.py
g++ -std=c++17 -O2 -Wall -Wextra -o .swdtest test/test_job.cpp
./.swdtest & T1=$!
$PYTHON test/test_panel.py & T2=$!
wait $T1; wait $T2
pio run -e c3
python3 - <<'Q'
import re,glob
b=open('.pio/build/c3/firmware.bin','rb').read(); p=open('panel/panel.bin','rb').read()
assert bytes.fromhex('00000f43') not in b and bytes.fromhex('00000c43') not in b
assert p[0x100:] in b and open('panel/planes.bin','rb').read() in b, 'tested program or picture not in the firmware'
for f in glob.glob('src/*')+['panel/panel.c']: assert not re.search('430f|430c|0x[45]003[01]',open(f).read() if 'program.h' not in f else '',re.I),f
print('erase, lock and flash-writing commands: absent; tested program and picture are inside')
Q
