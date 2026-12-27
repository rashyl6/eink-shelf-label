#!/bin/bash
# Shows ONE picture, confirms that the panel is off again, lets the chip sleep. Erases nothing. The board starts it at most once until it is restarted.
# After an error: read the log first. Do not repeat a run that got as far as high voltage without knowing what went wrong.
set -uo pipefail
cd "$(dirname "$0")"; . ../tools/board.sh
need_version 9
umask 077; O=backup/$(date +%Y%m%d-%H%M%S); mkdir -p "$O"; exec > >(tee -a "$O/run.log") 2>&1
echo "$(auth -d go=1 "http://$BOARD_ADDR:81/start")"
L=""; P=""
for i in $(seq 1 300); do
  sleep 2
  S=$(state); D=$(sed -n 's/.*"doing":"\([^"]*\)".*/\1/p' <<<"$S")
  [ "$D" = "$P" ] || { [ -z "$D" ] || echo "    now: $D"; P=$D; }
  [ -n "$S" ] && ! grep -qE '"stage":"(running|none)"' <<<"$S" || continue
  L=$(auth "http://$BOARD_ADDR:81/log") && grep -q '^stage ' <<<"$L" && ! grep -qE '^stage (running|none)' <<<"$L" && break
done
echo "$L"
auth -o "$O/otp.bin" "http://$BOARD_ADDR:81/file?r=otp" && echo "panel memory saved"
state; echo; echo "log in $O"
