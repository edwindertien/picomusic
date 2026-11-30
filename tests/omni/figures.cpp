// Data for the README figures: the sweep tables, a brass swell note and a bass-section note, as text / raw floats. Not a test.
#include <Arduino.h>
#include <cstdio>
#include <vector>
#include "omni_manager.h"
volatile uint8_t g_cpu_load_pct = 0;
static void dumpNote(OmniManager& m, const char* path, int key, long n) {
    m.panic(); for (int i = 0; i < 2048; i++) { int16_t l, r; m.tick(l, r); }
    m.noteOn((uint8_t)key, 100); FILE* f = fopen(path, "wb");
    for (long i = 0; i < n; i++) { int16_t l, r; m.tick(l, r); const float x = (float)l / 32768.0f; fwrite(&x, 4, 1, f); }
    fclose(f);
}
int main(int argc, char** argv) {
    const char* dir = argc > 1 ? argv[1] : "/tmp";
    static OmniManager m; m.init(); char p[256];
    snprintf(p, sizeof p, "%s/omni_tab.txt", dir); FILE* f = fopen(p, "w");
    for (int i = 0; i < 256; i++) fprintf(f, "%d %.9f %.9f\n", i, m.tab.vcf[i], m.tab.pha[i]); fclose(f);
    m.loadPatch(1); m.setParam(P_PH_MIX, 0); m.setParam(P_BR_CUT, 20); m.setParam(P_BR_ENV, 110); m.setParam(P_BR_ATK, 100); m.setParam(P_VOL, 127);
    snprintf(p, sizeof p, "%s/omni_brass.f32", dir); dumpNote(m, p, 48, (long)(SAMPLE_RATE * 3.0));
    m.loadPatch(4); m.setParam(P_SB_CUT, 20); m.setParam(P_SB_ENV, 110); m.setParam(P_SB_DEC, 70); m.setParam(P_VOL, 127);
    snprintf(p, sizeof p, "%s/omni_bass.f32", dir); dumpNote(m, p, 36, (long)(SAMPLE_RATE * 3.0));
    return 0;
}
