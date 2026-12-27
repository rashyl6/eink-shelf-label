#!/bin/bash
# Starts ONE job on the board over Wi-Fi and shows its log. "write" changes the label.
#   ./run.sh write    write everything, read back, compare; the label's program is not started
#   ./run.sh verify   compare only
#   ./run.sh start    debugger off, start the label's program
#   ./run.sh enter    after a sleep: look without a reset, get in through the door, start again
set -euo pipefail
cd "$(dirname "$0")"; . ../../tools/board.sh
case "${1:-}" in write|verify|start|enter) ;; *) sed -n 2,6p "$0"; exit 1 ;; esac
state | grep -q "\"version\":50,.*\"image\":\"$(cat gen/id)\"" || { echo "the board does not run this writer with this image, nothing started"; exit 1; }
auth -d "job=$1&image=$(cat gen/id)" "http://$BOARD_ADDR:81/start"; echo
S=""
for i in $(seq 1 300); do
  sleep 3
  S=$(state || true)
  [ -z "$S" ] || grep -qE '"stage":"(running|none)"' <<<"$S" || break
done
L=log-$1-$(date +%Y%m%d-%H%M%S).log
auth "http://$BOARD_ADDR:81/log" > "$L"; tail -n 25 "$L"; echo "$S"; echo "whole log: $L"
