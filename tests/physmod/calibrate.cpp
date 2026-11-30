// Measures the level correction table (KEYGAIN_DB in physmod_manager.h): prints, for each model, the dB to add so that the RMS of the first 0.3 s
// of a velocity-100 note is the same for every key. Run it after changing a model, paste the four rows.
#include <Arduino.h>
#include <vector>
#include <cmath>
#include <cstdio>
#define private public
#include "physmod_manager.h"
#undef private
volatile uint8_t g_cpu_load_pct = 0;
static double rmsOf(PhysModManager& m, int key) {
    m.panic(); for (int i = 0; i < 4096; i++) { int16_t l, r; m.tick(l, r); }
    m.noteOn((uint8_t)key, 100); double s = 0; const int n = (int)(0.3 * SAMPLE_RATE);
    for (int i = 0; i < n; i++) { int16_t l, r; m.tick(l, r); const double x = l / 32768.0; s += x * x; }
    return std::sqrt(s / n);
}
int main(int argc, char** argv) {
    static PhysModManager m; const double target = 0.06;
    const int patch[N_MODELS] = { 0, 4, 6, 8 };
    printf("static const float KEYGAIN_DB[N_MODELS][15] = {\n");
    for (int md = 0; md < N_MODELS; md++) {
        m.init(); m.setPatch((uint8_t)patch[md]); m.setParam(P_VOL, 127); m.setParam(P_BARK, 0);
        printf("    { ");
        for (int i = 0; i < 15; i++) { int key = 21 + 6 * i; if (key > 108) key = 108; const double r = rmsOf(m, key); printf("%.1f%s", 20 * std::log10(target / (r + 1e-12)), i < 14 ? "," : ""); fflush(stdout); }
        printf(" },\n");
    }
    printf("};\n"); (void)argc; (void)argv;
}
