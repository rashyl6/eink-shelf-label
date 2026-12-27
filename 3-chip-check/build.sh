#!/bin/bash
# Run the simulation, then compile. Flashes nothing.
set -euo pipefail
cd "$(dirname "$0")"; . ../tools/board.sh
g++ -std=c++17 -O2 -Wall -Wextra -o .swdtest test/test_job.cpp
./.swdtest
pio run -e c3
python3 - <<'P'
import re,glob
b=open('.pio/build/c3/firmware.bin','rb').read()
assert bytes.fromhex('00000f43') not in b and bytes.fromhex('00000c43') not in b
assert not any(re.search('430f|430c|0x4003[01]|0x5003[01]',open(f).read(),re.I) for f in glob.glob('src/*'))
print('erase, lock and flash-writing commands: absent')
P
