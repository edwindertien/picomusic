// Cost of the sampler: idle, all 16 voices at once with the gated reverb open, the demo pattern, a 300 BPM stress. x86, relative only.
#include <Arduino.h>
#include <chrono>
#define private public
#include "drum_manager.h"
#undef private
volatile uint8_t g_cpu_load_pct = 0;
volatile int g_sink = 0;
int main() {
    Wavetable::init(); int16_t l, r; const long N = 2000000;
    auto time = [&](DrumManager& m, auto before) { auto t0 = std::chrono::steady_clock::now(); long peak = 0; for (long n = 0; n < N; n++) { before(n); m.tick(l, r); g_sink += l + r; peak = std::max<long>(peak, m.liveCount()); } return std::pair<double, long>(std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() / N, peak); };
    static DrumManager a; a.init(); auto idle = time(a, [](long) {}); printf("idle (nothing live): %.1f ns/sample\n", idle.first);
    static DrumManager b; b.init(); b.setParam(P_RVB, 127); b.setParam(P_GATE, 127);
    auto all = time(b, [&](long n) { if (n % 20000 == 0) for (int k = 0; k < 16; k++) b.hit(k, 127); }); printf("all 16 voices hit every 0.45 s, gated reverb open: %.1f ns/sample (up to %ld live)\n", all.first, all.second);
    static DrumManager c; c.init(); c.play(); auto demo = time(c, [](long) {}); printf("demo pattern at 120 BPM: %.1f ns/sample (up to %ld live)\n", demo.first, demo.second);
    static DrumManager d; d.init(); d.setBpm(300); for (int p = 0; p < 16; p++) for (int i = 0; i < 16; i++) for (int k = 0; k < 16; k++) d.pat[p][i][k] = 2; d.play(); auto st = time(d, [](long) {});
    printf("STRESS every track on every step at 300 BPM: %.1f ns/sample (up to %ld live)\n", st.first, st.second);
    static DrumManager e; e.init(); e.setParam(P_RVB, 0); auto ni = time(e, [&](long n) { if (n % 20000 == 0) for (int k = 0; k < 16; k++) e.hit(k, 127); }); printf("same without reverb return (reverb still opened by sends): %.1f ns/sample\n", ni.first);
}
