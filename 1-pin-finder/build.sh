#!/bin/bash
# Run the simulation, then compile. Flashes nothing.
set -euo pipefail
cd "$(dirname "$0")"; . ../tools/board.sh
g++ -std=c++17 -O2 -Wall -Wextra -o .swdtest test/test_swd.cpp
./.swdtest
pio run -e c3
