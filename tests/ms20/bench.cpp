// CPU cost of the MS-20 synth, x86 -O2, RELATIVE numbers only. The audio output is consumed (the optimiser would delete it otherwise).
#include <Arduino.h>
#include <chrono>
#define private public
#include "ms20_manager.h"
#undef private
volatile uint8_t g_cpu_load_pct = 0; volatile int g_sink = 0;
static double run(Ms20Manager& m, long N, int every) { int16_t l, r; auto t0 = std::chrono::steady_clock::now(); for (long i = 0; i < N; i++) { if (every && i % every == 0) { m.noteOff(40); m.noteOn(40, 100); } m.tick(l, r); g_sink += l; } return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() / N; }
int main() {
    ms20_tables_init(); const long N = 4000000; static Ms20Manager a; a.init(); a.keyMode = 0;
    printf("idle (voice silent):                            %6.1f ns/sample\n", run(a, N, 0));
    static Ms20Manager b; b.init(); b.keyMode = 0; b.noteOn(40, 100); printf("Screamer, one held note:                       %6.1f ns/sample\n", run(b, N, 0));
    static Ms20Manager c; c.init(); c.loadPatch(2); c.noteOn(40, 100); printf("Wobble, one held note (peak 96):            %6.1f ns/sample\n", run(c, N, 0));
    static Ms20Manager w; w.init(); for (int k : {P_MIX1, P_MIX2, P_NOISE, P_LPK, P_HPK}) w.setParam(k, 127); w.noteOn(40, 100); printf("worst case: both oscillators + noise, both peaks at 127: %6.1f ns/sample\n", run(w, N, 0));
    static Ms20Manager s; s.init(); s.play(); printf("demo pattern playing at 120 BPM:                %6.1f ns/sample\n", run(s, N, 0));
}
