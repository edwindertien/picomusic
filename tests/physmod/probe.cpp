// exploratory probe: pitch, level, decay of each model. Not a test.
#include <Arduino.h>
#include <vector>
#include <cmath>
#include <cstdio>
#define private public
#include "physmod_manager.h"
#undef private
volatile uint8_t g_cpu_load_pct = 0;
static std::vector<float> run(PhysModManager& m, long n) { std::vector<float> o((size_t)n); for (long i = 0; i < n; i++) { int16_t l, r; m.tick(l, r); o[(size_t)i] = (float)l / 32768.0f; } return o; }
static double f0est(const std::vector<float>& x, size_t a, size_t n, double lo, double hi) {   // autocorrelation with parabolic refinement
    int Lmin = (int)(SAMPLE_RATE / hi), Lmax = (int)(SAMPLE_RATE / lo); double best = -1; int bl = Lmin; std::vector<double> r(Lmax + 2);
    for (int L = Lmin - 1; L <= Lmax + 1; L++) { double s = 0, e = 0; for (size_t i = 0; i < n; i++) { s += x[a + i] * x[a + i + L]; e += x[a + i + L] * x[a + i + L]; } r[L] = s / std::sqrt(e + 1e-30); }
    for (int L = Lmin; L <= Lmax; L++) if (r[L] > best) { best = r[L]; bl = L; }
    const double y0 = r[bl - 1], y1 = r[bl], y2 = r[bl + 1]; const double d = 0.5 * (y0 - y2) / (y0 - 2 * y1 + y2);
    return SAMPLE_RATE / (bl + d);
}
int main() {
    static PhysModManager m;
    for (int p : { 0, 4, 6, 8 }) {
        m.init(); m.setPatch((uint8_t)p); m.setParam(P_VOL, 127);
        printf("== %s (%s)\n", m.patchName(), m.modelName());
        for (int key : { 24, 36, 48, 60, 72, 84, 96, 108 }) {
            m.panic(); run(m, 4096); m.noteOn((uint8_t)key, 100); auto x = run(m, 44100 * 2);
            double pk = 0, rms = 0; for (size_t i = 0; i < 20000; i++) { pk = std::max(pk, (double)std::fabs(x[i])); rms += x[i] * x[i]; }
            const double f = 440.0 * std::pow(2.0, (key - 69) / 12.0), fe = f0est(x, 4000, 8192, f * 0.9, f * 1.1);
            double e1 = 0, e2 = 0; for (size_t i = 8000; i < 12000; i++) e1 += x[i] * x[i]; for (size_t i = 60000; i < 64000; i++) e2 += x[i] * x[i];
            printf("key %3d f %7.2f est %7.2f  %+6.1f cents   peak %.3f rms %.3f  decay(0.2s->1.4s) %.1f dB  T60 %.1f s\n", key, f, fe, 1200 * std::log2(fe / f), pk, std::sqrt(rms / 20000), 10 * std::log10((e2 + 1e-30) / (e1 + 1e-30)), m.infoT60 / 10.0);
        }
    }
}
