#!/bin/bash
# Once, after get_tools.py and get_raillib.py: fetch SESoid at the commit this work is based on, and let Silicon Labs' slc write the start-up code,
# the linker file and the list of SDK files into $EFR_BUILD/work/stock/out. Nothing of that is part of this repository.
set -euo pipefail
HERE=$(cd "$(dirname "$0")/.." && pwd); W=${EFR_BUILD:-$HOME/efr-build}/work; mkdir -p "$W"
[ -d "$W/stock" ] || { git clone -q https://github.com/steanlab/gecko-slide "$W/stock"; git -C "$W/stock" checkout -q 84104ffd2dbb50a75cdd142d617f4aaa8d674422; }
bash "$HERE/sandbox.sh" "$W/stock" bash -c 'S=/opt/silabs/slc-cli/slc
$S configuration --sdk=/gecko_sdk --gcc-toolchain=/opt/toolchains/gcc-arm-none-eabi && $S signature trust --sdk /gecko_sdk
$S generate --tool-path=/opt/silabs/python -s /gecko_sdk -p v300_ble_probe.slcp -o makefile -d ./out -cp'
test -s "$W/stock/out/v300_ble_probe.project.mak" && echo "generated"
