#!/bin/bash
# Run the simulation, then compile. Flashes nothing. Makes erase.token: without it nobody can start the erase, the board only holds its hash.
set -euo pipefail
cd "$(dirname "$0")"; . ../tools/board.sh
g++ -std=c++17 -O2 -Wall -Wextra -o .swdtest test/test_swd.cpp
./.swdtest
umask 077
[ -s erase.token ] || python3 -c "import secrets;print(secrets.token_hex(32),end='')" > erase.token
TOKEN_SHA=$(sha256sum < erase.token | cut -c1-64); export TOKEN_SHA
pio run -e c3
python3 - <<'P'
import re,glob
n=sum(len(re.findall('430f',open(f).read(),re.I)) for f in glob.glob('src/*'))
calls=sum(len(re.findall(r'eraseUnlock\(',open(f).read())) for f in glob.glob('src/*'))
assert n==1 and calls==2, (n,calls)
print('erase command: defined once, called from one place')
P
