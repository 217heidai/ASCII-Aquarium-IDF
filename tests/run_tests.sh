#!/usr/bin/env bash
# One-shot automated test entry point.
#   tests/run_tests.sh                 # test the running device
#   tests/run_tests.sh --flash         # build + app-flash first, then test
#   tests/run_tests.sh --serial PORT   # also scan the serial log for panics
set -euo pipefail
cd "$(dirname "$0")/.."

HOST="${AQ_HOST:-192.168.3.125}"
PORT="${AQ_PORT:-/dev/cu.usbmodem144301}"
ARGS=()
FLASH=0
while [ $# -gt 0 ]; do
    case "$1" in
        --flash) FLASH=1; shift ;;
        --serial) ARGS+=(--serial "$2"); shift 2 ;;
        *) ARGS+=("$1"); shift ;;
    esac
done

if [ "$FLASH" -eq 1 ]; then
    # export.sh needs python3 on 3.12 (its venv has no 3.13).
    mkdir -p /tmp/idfpy312
    ln -sf ~/.local/bin/python3.12 /tmp/idfpy312/python3
    export PATH="/tmp/idfpy312:$PATH"
    source ~/esp/esp-idf/export.sh >/dev/null 2>&1
    idf.py build
    # Only the APP partition at 0x10000; keeps NVS (bootloader/partition
    # table untouched).
    idf.py -p "$PORT" app-flash
    # Wait for the reboot + WiFi, then switch to the page under development.
    for _ in $(seq 1 15); do
        if curl --noproxy '*' -s -o /dev/null --max-time 3 \
             "http://$HOST/page?p=fireworks"; then break; fi
        sleep 1
    done
fi

if [ ${#ARGS[@]} -eq 0 ]; then
    python3 tests/test_device.py --host "$HOST"
else
    python3 tests/test_device.py --host "$HOST" "${ARGS[@]}"
fi
