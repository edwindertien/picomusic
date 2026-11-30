#!/bin/bash
# Waveguide host tests: the REAL waveguide_manager.h / midi_handler.h / stereo_fx.h, ASan + UBSan + float-cast-overflow.
# Run through ../run_tests.sh waveguide (stages the firmware into ../src), or directly with SRC=/path/to/src.
set -e
cd "$(dirname "$0")"
SRC=${SRC:-../src}
W="-Wall -Wextra -Wno-unused-function -Wno-unused-parameter -Wno-unused-variable -Wno-misleading-indentation"
SAN="-fsanitize=address,undefined,float-cast-overflow -fno-sanitize-recover=float-cast-overflow"
g++ -std=gnu++17 -O1 -g $W $SAN -I mock -I mock_midi -I "$SRC" test_waveguide.cpp mock/mock_globals.cpp mock/mock_globals2.cpp -pthread -o build_waveguide
echo "--- Waveguide engine (loss and tuning filters, pitch, decay, pick position and hardness, dampers, the bow, body, levels, polyphony, torture, race)"
./build_waveguide | tee build_waveguide.log | grep -E "FAIL|PASS$|TESTS|tuning," | grep -v "^PASS" | tail -20
grep -q "ALL WAVEGUIDE ENGINE TESTS PASS" build_waveguide.log
echo "checks passed: $(grep -c '^PASS' build_waveguide.log)"
echo "--- audio driver (both boards)"
[ -f test_audio.py ] && AUDIO_SRC="$SRC" python3 test_audio.py | tail -1 || true
echo "--- panel (the real lcd.cpp drawn into a framebuffer; every widget paints, button B changes the patch)"
g++ -std=gnu++17 -O1 -g $W $SAN -I mock -I mock_midi -I "$SRC" render_panel.cpp mock/mock_globals.cpp mock/mock_globals2.cpp -pthread -o build_panel && ./build_panel /tmp
echo "--- CPU (relative, x86 -O2)"
g++ -std=gnu++17 -O2 -I mock -I mock_midi -I "$SRC" bench.cpp mock/mock_globals.cpp mock/mock_globals2.cpp -o build_bench && ./build_bench
echo "--- demo render (offline, writes demo.wav)"
g++ -std=gnu++17 -O2 -I mock -I mock_midi -I "$SRC" render.cpp mock/mock_globals.cpp mock/mock_globals2.cpp -o build_render && ./build_render demo.wav | tail -1
