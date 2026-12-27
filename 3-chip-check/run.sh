#!/bin/bash
# Reads the blank chip and asks the panel who it is (no high voltage). Erases nothing. Saves in backup/ (info.bin holds the chip's unique ID).
set -uo pipefail
cd "$(dirname "$0")"; . ../tools/board.sh
need_version 5
umask 077; O=backup/$(date +%Y%m%d-%H%M%S); mkdir -p "$O"; exec > >(tee -a "$O/run.log") 2>&1
echo "$(auth -d go=1 "http://$BOARD_ADDR:81/start")"
L=""
for i in $(seq 1 110); do   # the board answers the log only when the job is over; /s shows progress
  sleep 2
  S=$(state); [ -n "$S" ] && ! grep -qE '"stage":"(running|none)"' <<<"$S" || continue
  L=$(auth "http://$BOARD_ADDR:81/log") && grep -q '^stage ' <<<"$L" && ! grep -qE '^stage (running|none)' <<<"$L" && break
done
echo "$L"
for r in user info; do auth -o "$O/$r.bin" "http://$BOARD_ADDR:81/file?r=$r" && echo "$r saved: $(stat -c %s "$O/$r.bin") bytes"; done
echo "saved in $O"
