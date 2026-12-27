#!/bin/bash
# All tests that need no label, two at a time. Needs gcc, node and requirements.txt; the boot loader test also needs out/full.bin (tools/build.py).
set -uo pipefail
cd "$(dirname "$0")"; export PY=${PYTHON:-python3} T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
$PY ../../tools/make_test_memory.py ../fw/app/panel.c "$T/mem" || exit 1
I="-I. -Istubs -I../fw/app -I../fw/common"; export G="gcc -O1 -g -Wall -fsanitize=undefined ../fw/app/panel.c $I"
panel() { $G panel_test.c -o $T/panel && $T/panel $T/mem; }
drawn() { $G drawn_test.c -o $T/drawn && $T/drawn $T/mem && $G -DOLD drawn_test.c -o $T/old && ! $T/old $T/mem; }      # the old way of counting has to fail
label() { $PY -B test_all.py "$@"; }
boot() { [ -f ../out/full.bin ] || { echo "skipped: build the firmware first"; return; }; $PY boot_emu.py; }
web() { [ -f ../../4-first-picture/panel/planes.bin ] || { echo "skipped: run 4-first-picture/build.sh first"; return; }; node web_test.mjs; }
usb() { $PY -B ../flasher/test/test_usb.py; }
one() { local n=${1// /_}; $1 > "$T/$n.log" 2>&1; local c=$?; { echo "=== $1: $([ $c = 0 ] && echo passed || echo FAILED)"; tail -n 30 "$T/$n.log"; } ; return $c; }
export -f panel drawn label boot web usb one
printf '%s\n' "label powercut" "label rollback interval" "label crypto picture update security" "label listen connect battery" panel drawn boot web usb | xargs -P2 -I{} bash -c 'one "{}"' && echo "ALL PASSED" || { echo "SOMETHING FAILED"; exit 1; }
