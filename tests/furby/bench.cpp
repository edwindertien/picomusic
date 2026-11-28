#include <Arduino.h>
#include <chrono>
#include "furby_manager.h"
FurbyManager m;
int main() {
    Wavetable::init(); m.init();
    auto run = [&](const char* label, int notes, bool all) {
        m.panic(); for (int i = 0; i < 4000; i++) { int16_t l, r; m.tick(l, r); }
        m.loadPatch(0);
        m.setParam(P_GATE, 127); if (all) { m.setParam(P_FORM, 100); m.setParam(P_BREATH, 127); m.setParam(P_FLAT, 80); m.setParam(P_JITTER, 127); m.setParam(P_ENS_MIX, 127); m.setParam(P_VIB_DEPTH, 127); }
        for (int n = 0; n < notes; n++) m.noteOn(10 + n, 100);
        for (int i = 0; i < 4410; i++) { int16_t l, r; m.tick(l, r); }
        const int N = 250000; volatile int32_t sink = 0; auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < N; i++) { int16_t l, r; m.tick(l, r); sink += l + r; }
        double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() / N;
        printf("  %-46s %6.1f ns/sample  (%u voices)\n", label, ns, m.activeCount());
    };
    run("idle (no notes, shared chain only)", 0, false);
    run("6 sounds, Furby patch", 6, false);
    run("MAX_ACTIVE_VOICES sounds, Furby patch", MAX_ACTIVE_VOICES, false);
    run("MAX_ACTIVE_VOICES, formant shift + breath + jitter + ensemble + vibrato", MAX_ACTIVE_VOICES, true);
    printf("  sizeof(FurbyVoice)=%zu  sizeof(FurbyManager)=%zu  pool bytes=%zu  ensemble buffer=%zu  sine table=%zu\n", sizeof(FurbyVoice), sizeof(FurbyManager), sizeof(FurbyVoice) * FURBY_POOL, sizeof(Ensemble), sizeof(int16_t) * WAVETABLE_SIZE);
}
