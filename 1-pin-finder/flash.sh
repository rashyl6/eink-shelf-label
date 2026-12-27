#!/bin/bash
# Put this step's program on the XIAO. Run ./build.sh first.   ./flash.sh usb [port]   or   ./flash.sh ota  (over Wi-Fi)
set -euo pipefail
cd "$(dirname "$0")"; . ../tools/board.sh
flash_board "$@"
