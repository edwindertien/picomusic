#!/bin/bash
# Omni host tests: the REAL omni_manager.h / midi_handler.h / lcd.cpp, ASan + UBSan + float-cast-overflow.
# Run through ../run_tests.sh omni (stages the firmware into ../src), or directly with SRC=/path/to/src.
set -e
cd "$(dirname "$0")"
SRC=${SRC:-../src}
W="-Wall -Wextra -Wno-unused-function -Wno-unused-parameter -Wno-unused-variable -Wno-misleading-indentation"
SAN="-fsanitize=address,undefined,float-cast-overflow -fno-sanitize-recover=float-cast-overflow"
G="mock/mock_globals.cpp mock/mock_globals2.cpp $SRC/wavetable.cpp"
g++ -std=gnu++17 -O1 -g $W $SAN -I mock -I mock_midi -I "$SRC" test_omni.cpp $G -pthread -o build_omni
echo "--- Omni engine (tables, filters, phaser, footages, brass, bass section, levels, voices, patches, extremes, MIDI, torture, race)"
./build_omni | tee build_omni.log | grep -E "FAIL|PASS$|TESTS|level at|   " | grep -v "^PASS" | tail -30
grep -q "ALL OMNI ENGINE TESTS PASS" build_omni.log
echo "checks passed: $(grep -c '^PASS' build_omni.log)"
echo "--- audio driver (both boards)"
[ -f test_audio.py ] && AUDIO_SRC="$SRC" python3 test_audio.py | tail -1 || true
echo "--- panel (the real lcd.cpp drawn into a framebuffer; every widget paints, button B changes the patch)"
g++ -std=gnu++17 -O1 -g $W $SAN -I mock -I mock_midi -I "$SRC" render_panel.cpp $G -pthread -o build_panel && ./build_panel /tmp
echo "--- CPU (relative, x86 -O2)"
g++ -std=gnu++17 -O2 -I mock -I mock_midi -I "$SRC" bench.cpp $G -o build_bench && ./build_bench
echo "--- demo render (offline, writes demo.wav)"
g++ -std=gnu++17 -O2 -I mock -I mock_midi -I "$SRC" render.cpp $G -o build_render && ./build_render demo.wav | tail -1
