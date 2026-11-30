// Data for the figures in the README (docs/physmod/*.png): measured on the real engine; make_figures.py draws them. Not a test.
#include <Arduino.h>
#include <vector>
#include <cmath>
#include <cstdio>
#include <algorithm>
#define private public
#include "physmod_manager.h"
#undef private
volatile uint8_t g_cpu_load_pct = 0;
static const double FS = SAMPLE_RATE;
static std::vector<float> run(PhysModManager& m, long n) { std::vector<float> o((size_t)n); for (long i = 0; i < n; i++) { int16_t l, r; m.tick(l, r); o[(size_t)i] = (float)l / 32768.0f; } return o; }
static double binAmp(const std::vector<float>& v, size_t a, size_t n, double hz) {
    double re = 0, im = 0, ws = 0; for (size_t i = 0; i < n; i++) { const double h = 0.5 - 0.5 * std::cos(2 * M_PI * (double)i / (double)n), w = 2 * M_PI * hz * (double)(a + i) / FS; re += h * v[a + i] * std::cos(w); im += h * v[a + i] * std::sin(w); ws += h; }
    return 2.0 * std::sqrt(re * re + im * im) / ws;
}
static double peakNear(const std::vector<float>& v, size_t a, size_t n, double hz, double rel) {
    double lo = hz * (1 - rel), hi = hz * (1 + rel); const double g = 0.6180339887;
    double x1 = hi - g * (hi - lo), x2 = lo + g * (hi - lo), f1 = binAmp(v, a, n, x1), f2 = binAmp(v, a, n, x2);
    for (int i = 0; i < 40; i++) { if (f1 > f2) { hi = x2; x2 = x1; f2 = f1; x1 = hi - g * (hi - lo); f1 = binAmp(v, a, n, x1); } else { lo = x1; x1 = x2; f1 = f2; x2 = lo + g * (hi - lo); f2 = binAmp(v, a, n, x2); } }
    return 0.5 * (lo + hi);
}
static double hzOf(int key) { return 440.0 * std::pow(2.0, (key - 69) / 12.0); }
static std::vector<float> note(PhysModManager& m, int key, int vel, long n) { m.panic(); run(m, 2048); m.noteOn((uint8_t)key, (uint8_t)vel); return run(m, n); }
static double t60Of(const std::vector<float>& x, double hz, double t0, double t1) {
    const size_t w = (size_t)(0.25 * FS); std::vector<double> t, a;
    for (double s = t0; s + 0.25 <= t1; s += 0.125) { t.push_back(s + 0.125); a.push_back(20 * std::log10(binAmp(x, (size_t)(s * FS), w, hz) + 1e-30)); }
    double st = 0, sa = 0, stt = 0, sta = 0; const double n = (double)t.size(); for (size_t i = 0; i < t.size(); i++) { st += t[i]; sa += a[i]; stt += t[i] * t[i]; sta += t[i] * a[i]; }
    return -60.0 / ((n * sta - st * sa) / (n * stt - st * st));
}
int main(int argc, char** argv) {
    static PhysModManager m; const char* dir = argc > 1 ? argv[1] : "/tmp/pm";
    // 1  stiffness: partials of A2 at three INHA settings
    for (int inha : { 0, 64, 127 }) {
        m.init(); m.setPatch(0); m.setParam(P_VOL, 127); m.setParam(P_DETU, 0); m.setParam(P_INHA, (uint8_t)inha); m.setParam(P_POS, 44); m.setParam(P_TONE, 100); m.setParam(P_DECAY, 90);
        auto x = note(m, 45, 110, (long)(FS * 2.5)); const double f0 = hzOf(45), B = PhysModManager::stiffness(45) * inharmScaleOf((uint8_t)inha);
        for (int k = 1; k <= 14; k++) { const double pred = k * f0 * std::sqrt(1 + B * k * k); if (pred > 5500) break; const double a = binAmp(x, 2000, (size_t)(1.5 * FS), pred);
            if (a < 2e-5) continue; printf("stiff %d %d %.4f %.4f %.4f\n", inha, k, k * f0, pred, peakNear(x, 2000, (size_t)(1.5 * FS), pred, 0.03)); }
    }
    // 2  decay law: designed T60 and measured T60 of the fundamental and of the 6th partial, key 36..96
    m.init(); m.setPatch(0); m.setParam(P_VOL, 127); m.setParam(P_DETU, 0); m.setParam(P_BARK, 0);
    for (int key = 36; key <= 96; key += 6) {
        auto x = note(m, key, 100, (long)(FS * 7.0)); const double d = m.infoT60 / 10.0, f = hzOf(key);
        const double t1 = t60Of(x, f, 0.3, std::min(0.3 + 0.9 * d, 6.5)), inh = std::sqrt(1 + PhysModManager::stiffness(key) * 36.0);
        const double t6 = 6 * f * inh < 8000 ? t60Of(x, 6 * f * inh, 0.2, 1.2) : -1;
        printf("decay %d %.3f %.3f %.3f\n", key, d, t1, t6);
    }
    // 3  pickup bark: second harmonic / fundamental against velocity, three BARK settings, Wurlitzer E3
    for (int bark : { 0, 52, 127 }) { m.init(); m.setPatch(4); m.setParam(P_VOL, 127); m.setParam(P_BARK, (uint8_t)bark);
        for (int vel = 10; vel <= 127; vel += 9) { auto x = note(m, 52, vel, (long)(FS * 0.5)); const double f = hzOf(52); printf("bark %d %d %.5f %.5f\n", bark, vel, binAmp(x, 800, 8192, 2 * f) / binAmp(x, 800, 8192, f), binAmp(x, 800, 8192, f)); } }
    // 4  hammer: brightness against velocity for three hardnesses (centroid of the first 12 harmonics), piano G3
    for (int hard : { 20, 64, 110 }) { m.init(); m.setPatch(0); m.setParam(P_VOL, 127); m.setParam(P_DETU, 0); m.setParam(P_HARD, (uint8_t)hard);
        for (int vel = 10; vel <= 127; vel += 9) { auto x = note(m, 55, vel, (long)(FS * 0.4)); const double f = hzOf(55); double s = 0, w = 0; for (int k = 1; k <= 12; k++) { const double a = binAmp(x, 200, 8192, k * f); s += k * a; w += a; } printf("hammer %d %d %.4f\n", hard, vel, s / w); } }
    // 5  raw notes for the spectra: each model's first patch, key 48, velocity 100 and 20 (0.6 s)
    const int pt[N_MODELS] = { 0, 4, 6, 8 };
    for (int md = 0; md < N_MODELS; md++) for (int vel : { 20, 110 }) { m.init(); m.setPatch((uint8_t)pt[md]); m.setParam(P_VOL, 127); auto x = note(m, 48, vel, (long)(FS * 1.0)); char p[256]; snprintf(p, sizeof p, "%s/note_%d_%d.f32", dir, md, vel); FILE* f = fopen(p, "wb"); fwrite(x.data(), 4, x.size(), f); fclose(f); }
    return 0;
}
