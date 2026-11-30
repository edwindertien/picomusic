// Explore: for patches x keys print pitch error (cents), RMS and peak of a velocity-100 note, and the sustained level of bowed notes.
#include <Arduino.h>
#include <vector>
#include <cmath>
#include <cstdio>
#define private public
#include "waveguide_manager.h"
#undef private
volatile uint8_t g_cpu_load_pct = 0;
static double pitchOf(const std::vector<float>& x, double f0) {          // autocorrelation around the expected period, parabolic peak
    const int T = (int)(SAMPLE_RATE / f0 + 0.5), lo = T - T / 8 - 1, hi = T + T / 8 + 1; double best = -1e30; int bi = lo; std::vector<double> c(hi + 2);
    for (int lag = lo; lag <= hi; lag++) { double s = 0; for (size_t i = 0; i + lag < x.size(); i++) s += (double)x[i] * x[i + lag]; c[lag] = s; if (s > best) { best = s; bi = lag; } }
    const double a = c[bi - 1], b = c[bi], d = c[bi + 1], off = 0.5 * (a - d) / (a - 2 * b + d); return SAMPLE_RATE / (bi + off);
}
int main(int argc, char** argv) {
    static WaveguideManager m; const int keys[] = { 28, 40, 52, 64, 76, 88, 100 };
    for (int p = 0; p < N_PRESETS; p++) {
        if (argc > 1 && atoi(argv[1]) != p + 1) continue;
        printf("== %s\n", PRESETS[p].name);
        for (int key : keys) {
            m.init(); m.setPatch((uint8_t)p); m.setParam(P_VOL, 127); m.setParam(P_BODY, 0); m.setParam(P_REV, 0);
            m.noteOn((uint8_t)key, 100); std::vector<float> all; const int n = SAMPLE_RATE * 2;
            for (int i = 0; i < n; i++) { int16_t l, r; m.tick(l, r); all.push_back(l / 32768.0f); }
            const double f0 = 440.0 * std::pow(2.0, (key - 69) / 12.0);
            std::vector<float> seg(all.begin() + SAMPLE_RATE / 2, all.begin() + SAMPLE_RATE / 2 + 8192);
            const double fm = pitchOf(seg, f0); double rm = 0, pk = 0, r1 = 0; int n1 = 0;
            for (int i = (int)(0.3 * SAMPLE_RATE); i < n; i++) { rm += (double)all[i] * all[i]; pk = std::max(pk, (double)std::fabs(all[i])); }
            rm = std::sqrt(rm / (n - 0.3 * SAMPLE_RATE));
            for (int i = (int)(0.05 * SAMPLE_RATE); i < (int)(0.35 * SAMPLE_RATE); i++) { r1 += (double)all[i] * all[i]; n1++; }
            printf("  key %3d  f0 %8.2f  measured %8.2f  err %+6.1f cents   rms(0.05-.35s) %.4f  rms(0.3-2s) %.4f peak %.3f  voices %d\n", key, f0, fm, 1200 * std::log2(fm / f0), std::sqrt(r1 / n1), rm, pk, m.activeVoices());
        }
    }
}
