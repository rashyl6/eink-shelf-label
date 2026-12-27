# Read by the other scripts:  . "$ROOT/tools/board.sh"
ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
[ -f "$ROOT/config.env" ] || { echo "config.env is missing: copy config.example.env and fill it in"; exit 1; }
set -a; . "$ROOT/config.env"; set +a
[[ "${OTA_PASS:-}" =~ ^[A-Za-z0-9_-]{12,}$ ]] || { echo "OTA_PASS in config.env: at least 12 letters and digits, for example from: openssl rand -hex 12"; exit 1; }
[[ "${BOARD_MAC:-}" =~ ^(([0-9A-Fa-f]{2}:){5}[0-9A-Fa-f]{2})?$ ]] || { echo "BOARD_MAC in config.env has to look like AA:BB:CC:DD:EE:FF, or be empty"; exit 1; }
export BOARD_MAC=${BOARD_MAC:-} PYTHON=${PYTHON:-python3}
state() { curl -s -m 5 "http://$BOARD_ADDR/s"; }                                     # the board's open status page
auth() { curl -s -f -m 15 -K <(printf 'user = "swdfinder:%s"\n' "$OTA_PASS") "$@"; }   # port 81, with the password (not visible in the process list)
need_version() { state | grep -q "\"version\":$1," || { echo "the board at $BOARD_ADDR does not run version $1: use ./flash.sh first"; exit 1; }; }
flash_board() {   # flash_board usb [port] | ota     in the folder of a step, after its build.sh
  local fw=.pio/build/c3/firmware.bin want; [ -f $fw ] || { echo "run ./build.sh first"; exit 1; }
  want=$(grep -o '\\"version\\":[0-9]*' src/main.cpp | head -n 1 | tr -dc 0-9) || true
  case "${1:-}" in
    usb) pio run -e c3 -t nobuild -t upload ${2:+--upload-port "$2"} ;;               # writes separate pieces: the stored Wi-Fi is kept
    ota) auth -m 120 -F "firmware=@$fw" "http://$BOARD_ADDR:81/update" | grep -q Success || { echo "update not accepted"; exit 1; }
      for _ in $(seq 1 30); do sleep 2; S=$(state) || continue; [ -z "$S" ] || [ -n "$want" ] && ! grep -q "\"version\":$want," <<<"$S" || { echo "running: http://$BOARD_ADDR/"; return; }; done
      echo "sent, but the board does not answer yet"; exit 1 ;;
    *) echo "usage: ./flash.sh usb [port] | ota"; exit 1 ;;
  esac
}
