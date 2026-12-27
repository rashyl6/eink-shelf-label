#!/bin/bash
# Put the writer on the XIAO. Run ./build.sh first. This does not write to the label yet.
#   ./flash.sh cable [port]   the writer that is controlled over USB (usb_job.py). Best: the key inside it never travels over the air
#   ./flash.sh usb [port]     the writer that is controlled over Wi-Fi (run.sh), sent over USB
#   ./flash.sh ota            the same, sent over Wi-Fi: unencrypted, and it contains the label's key
set -euo pipefail
cd "$(dirname "$0")"; . ../../tools/board.sh
if [ "${1:-}" = cable ]; then [ -f .pio/build/usb/firmware.bin ] || { echo "run ./build.sh first"; exit 1; }; pio run -e usb -t nobuild -t upload ${2:+--upload-port "$2"}
else flash_board "$@"; fi
