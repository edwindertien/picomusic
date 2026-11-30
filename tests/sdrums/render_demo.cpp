// Offline render of the demo patterns through the REAL DrumManager: render_demo out.raw kit0 [kit1 ...]  (kit = kit index, see main.cpp `kits`)
// 44.1 kHz stereo int16 little endian. Each kit plays three demo patterns, two bars each, then the reverb tail.
#include <Arduino.h>
#include <vector>
#define private public
#include "drum_manager.h"
#undef private
volatile uint8_t g_cpu_load_pct = 0;
int main(int argc, char** argv) {
    if (argc < 3) { fprintf(stderr, "usage: render_demo out.raw kit...\n"); return 1; }
    FILE* f = fopen(argv[1], "wb"); static DrumManager m; m.init(); m.setParam(P_RVB, 80); m.setParam(P_GATE, 60); m.setParam(P_VOL, 105);
    auto run = [&](long n) { for (long i = 0; i < n; i++) { int16_t s[2]; m.tick(s[0], s[1]); fwrite(s, 2, 2, f); } };
    for (int a = 2; a < argc; a++) {
        const int k = atoi(argv[a]); m.setParam(P_KIT, (k * 128 + 64) / SD_N_KITS); run(4000);
        fprintf(stderr, "kit %d: %s\n", k, m.kitName());
        for (int p = 0; p < 3; p++) { m.setPattern(p); m.setBpm(p == 1 ? 98.0f : 118.0f); m.play(); run((long)(44100 * 60.0 / m.bpm * 4 * 2)); m.stop(); }
        run(44100);
    }
    fclose(f); return 0;
}
