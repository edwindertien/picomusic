// CPU cost of the engine on the PC (x86 -O2): RELATIVE numbers only, to compare with the other instruments. Not a test.
#include <Arduino.h>
#include <chrono>
#include <cstdio>
#include "omni_manager.h"
volatile uint8_t g_cpu_load_pct = 0;
static double ns(OmniManager& m, long n) {
    const auto t0 = std::chrono::steady_clock::now(); int16_t l = 0, r = 0, acc = 0;
    for (long i = 0; i < n; i++) { m.tick(l, r); acc ^= l; }
    const auto t1 = std::chrono::steady_clock::now(); if (acc == 12345) printf(" ");
    return std::chrono::duration<double, std::nano>(t1 - t0).count() / (double)n;
}
int main(int argc, char** argv) {
    static OmniManager m; const long N = 600000;
    m.init(); printf("idle (no notes)                                   %6.1f ns/sample\n", ns(m, N));
    for (int p = 0; p < N_PATCHES; p++) { m.init(); m.loadPatch((uint8_t)p); m.noteOn(60, 100); ns(m, 2000); printf("%-14s one note                       %6.1f ns/sample\n", PATCH_NAMES[p], ns(m, N / 4)); }
    m.init(); m.loadPatch(0); m.setParam(P_PH_MIX, 0); m.setParam(P_ENS_MIX, 0); for (int i = 0; i < 12; i++) m.noteOn((uint8_t)(48 + 3 * i), 110); ns(m, 2000);
    printf("Omni strings, 12 notes, no ensemble, no phaser    %6.1f ns/sample\n", ns(m, N));
    m.setParam(P_ENS_MIX, 110); printf("... + ensemble                                    %6.1f ns/sample\n", ns(m, N));
    m.setParam(P_PH_MIX, 100); printf("... + phaser                                      %6.1f ns/sample\n", ns(m, N));
    m.init(); m.loadPatch(2); m.setParam(P_S16, 100); m.setParam(P_VIOLA, 100); m.setParam(P_DETUNE, 100); m.setParam(P_PH_MIX, 100); m.setParam(P_ENS_MIX, 110); for (int i = 0; i < 12; i++) m.noteOn((uint8_t)(48 + 3 * i), 110); ns(m, 2000);
    printf("strings + brass, every registration, unison, 12 notes, ensemble + phaser   %6.1f ns/sample   <- the worst case\n", ns(m, N));
    return 0;
}
