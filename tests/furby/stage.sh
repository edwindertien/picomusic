#!/bin/bash
# Copy the real sources to stage/, replacing ONLY the three hardware-bound platform headers
# (audio_driver.h, midi_handler.h, usb_host.h) with the mocks from plat/.
# Usage: ./stage.sh [path-to-src]      (default: ../src)
set -e
cd "$(dirname "$0")"
SRC=${1:-../src}
rm -rf stage && mkdir stage
for f in "$SRC"/*.h "$SRC"/*.cpp; do
  b=$(basename "$f")
  case $b in audio_driver.h|midi_handler.h|usb_host.h|furby_rom_user.h) continue;; esac
  cp "$f" stage/
done
cp plat/*.h stage/
# the tests run against a synthetic test ROM (128 units, one steady "ah"), never against the ROM the firmware ships with
python3 make_test_rom.py stage/furby_rom.h > /dev/null
