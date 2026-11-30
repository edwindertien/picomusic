// Data for docs/sdrums/gated_reverb.png: the reverb-only signal (with minus without reverb) after one snare hit, GATE 0 / 52 / 127. figures out.f32
#include <Arduino.h>
#include <vector>
#define private public
#include "drum_manager.h"
#undef private
volatile uint8_t g_cpu_load_pct = 0;
static DrumManager m;
int main(int, char** argv) {
    FILE* f = fopen(argv[1], "wb"); const int N = 44100;
    auto settle = [&](long n) { int16_t l, r; for (long i = 0; i < n; i++) m.tick(l, r); };
    auto hit = [&](int gate, int rvb) { std::vector<float> v(N); settle(3 * 44100); m.setParam(P_GATE, gate); m.setParam(P_RVB, rvb); settle(2000); int16_t l, r; while (m._gctr) m.tick(l, r); m.hit(I_SD, 100); for (int i = 0; i < N; i++) { m.tick(l, r); v[i] = l; } return v; };
    m.init(); m.setParam(P_KIT, (USER_N_KITS * 128 + 64) / SD_N_KITS); m.setParam(P_VOL, 100); m.setParam(P_DRIVE, 0); settle(4000);
    auto dry = hit(0, 0); fwrite(dry.data(), 4, N, f);
    for (int g : {0, 52, 127}) { auto w = hit(g, 127); for (int i = 0; i < N; i++) w[i] -= dry[i]; fwrite(w.data(), 4, N, f); }
    fclose(f); return 0;
}
