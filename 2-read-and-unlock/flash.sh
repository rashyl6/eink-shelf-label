#!/bin/bash
# Put this step's program on the XIAO. Run ./build.sh first.   ./flash.sh usb [port]   or   ./flash.sh ota  (over Wi-Fi)
set -euo pipefail
cd "$(dirname "$0")"; . ../tools/board.sh
[ -s erase.token ] || { echo "run ./build.sh first"; exit 1; }
TOKEN_SHA=$(sha256sum < erase.token | cut -c1-64); export TOKEN_SHA    # the same settings as in build.sh, otherwise PlatformIO throws the build away
flash_board "$@"
