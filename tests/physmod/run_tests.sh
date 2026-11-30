#!/bin/bash
# PhysMod host tests: the REAL physmod_manager.h / midi_handler.h / stereo_fx.h, ASan + UBSan + float-cast-overflow.
# Run through ../run_tests.sh physmod (stages the firmware into ../src), or directly with SRC=/path/to/src.
set -e
cd "$(dirname "$0")"
SRC=${SRC:-../src}
W="-Wall -Wextra -Wno-unused-function -Wno-unused-parameter -Wno-unused-variable -Wno-misleading-indentation"
SAN="-fsanitize=address,undefined,float-cast-overflow -fno-sanitize-recover=float-cast-overflow"
g++ -std=gnu++17 -O1 -g $W $SAN -I mock -I mock_midi -I "$SRC" test_physmod.cpp mock/mock_globals.cpp mock/mock_globals2.cpp -pthread -o build_physmod
echo "--- PhysMod engine (filters, tuning, stiffness, decay law, hammer, strike position, unison beating, dampers, reeds, pickup bark, polyphony, MIDI, torture, race)"
./build_physmod | tee build_physmod.log | grep -E "FAIL|PASS$|TESTS|tuning," | grep -v "^PASS" | tail -20
grep -q "ALL PHYSMOD ENGINE TESTS PASS" build_physmod.log
echo "checks passed: $(grep -c '^PASS' build_physmod.log)"
echo "--- audio driver (both boards)"
[ -f test_audio.py ] && AUDIO_SRC="$SRC" python3 test_audio.py | tail -1 || true
echo "--- panel (the real lcd.cpp drawn into a framebuffer; every widget paints, button B changes the patch)"
g++ -std=gnu++17 -O1 -g $W $SAN -I mock -I mock_midi -I "$SRC" render_panel.cpp mock/mock_globals.cpp mock/mock_globals2.cpp -pthread -o build_panel && ./build_panel /tmp
echo "--- CPU (relative, x86 -O2)"
g++ -std=gnu++17 -O2 -I mock -I mock_midi -I "$SRC" bench.cpp mock/mock_globals.cpp mock/mock_globals2.cpp -o build_bench && ./build_bench
echo "--- demo render (offline, writes demo.wav)"
g++ -std=gnu++17 -O2 -I mock -I mock_midi -I "$SRC" render.cpp mock/mock_globals.cpp mock/mock_globals2.cpp -o build_render && ./build_render demo.wav | tail -1
