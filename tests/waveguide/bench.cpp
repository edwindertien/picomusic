// CPU cost of the engine on the PC (x86 -O2): RELATIVE numbers only, to compare with the other instruments. Not a test.
#include <Arduino.h>
#include <chrono>
#include <cstdio>
#include "waveguide_manager.h"
volatile uint8_t g_cpu_load_pct = 0;
static double ns(WaveguideManager& m, long n) {
    const auto t0 = std::chrono::steady_clock::now(); int16_t l = 0, r = 0, acc = 0;
    for (long i = 0; i < n; i++) { m.tick(l, r); acc ^= l; }
    const auto t1 = std::chrono::steady_clock::now(); if (acc == 12345) printf(" ");
    return std::chrono::duration<double, std::nano>(t1 - t0).count() / (double)n;
}
int main() {
    static WaveguideManager m; const long N = 600000;
    m.init(); m.setParam(P_VOL, 100); printf("idle (no notes)                          %6.1f ns/sample\n", ns(m, N));
    for (int p : { 0, 4, 5, 6, 9 }) { m.init(); m.setPatch((uint8_t)p); m.noteOn(60, 100); ns(m, 2000); printf("%-14s one note                %6.1f ns/sample\n", PRESETS[p].name, ns(m, N / 4)); }
    m.init(); m.setPatch(1); m.setParam(P_DECAY, 127); for (int i = 0; i < 8; i++) m.noteOn((uint8_t)(48 + 3 * i), 110); ns(m, 2000);
    printf("steel guitar, 8 notes, no effects         %6.1f ns/sample\n", ns(m, N));
    m.init(); m.setPatch(6); m.setParam(P_DECAY, 127); for (int i = 0; i < 8; i++) m.noteOn((uint8_t)(48 + 3 * i), 110); ns(m, 2000);
    printf("cello, 8 notes, no effects                %6.1f ns/sample\n", ns(m, N));
    m.setParam(P_WAH, 60); m.setParam(P_TREM, 100); m.setParam(P_CHOR, 80); m.setParam(P_REV, 70);
    printf("cello, 8 notes, wah + pan + chorus + reverb %5.1f ns/sample   <- the worst case\n", ns(m, N));
}
