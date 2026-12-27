#!/bin/bash
# Unlocks the label chip. THIS ERASES THE FACTORY PROGRAM FOR GOOD: there is no way back, and no copy of it can be made first (the chip is locked).
# Works once per board: the board stores that the erase was sent. If it failed, find out why before you try anything else.
set -uo pipefail
cd "$(dirname "$0")"; . ../tools/board.sh
need_version 4
state; echo
read -r -p "This erases the label's original program for good. Type ERASE to go on: " A; [ "$A" = ERASE ] || { echo "nothing done"; exit 1; }
umask 077; mkdir -p backup; exec > >(tee -a "backup/unlock-$(date +%Y%m%d-%H%M%S).log") 2>&1
echo "unlock request: $(auth -w ' [%{http_code}]' --data-urlencode token@./erase.token "http://$BOARD_ADDR:81/unlock")"
# An unclear answer is not repeated: the log below tells whether it started.
L=""
for i in $(seq 1 60); do
  L=$(auth "http://$BOARD_ADDR:81/log") && ! grep -qE '^stage (none|running)' <<<"$L" && [ -n "$L" ] && break
  [ "$i" -ge 5 ] && grep -q '^stage none' <<<"$L" && break
  sleep 2
done
echo "$L"
grep -q '^stage unlocked' <<<"$L" || { grep -q '^stage still-locked' <<<"$L" && echo "If the answer word is 0x00000004 the erase was accepted. Try a real power cycle of the label before anything else."
  echo "NOT unlocked. Stopping, no second try."; exit 2; }
echo "Unlocked. The chip is blank now. Go on with ../3-chip-check: this version often loses contact with a blank chip."
