// Engine tests on the REAL PhysModManager / midi_handler.h / stereo_fx.h: the waveguide string (tuning, stiffness, decay law, hammer pulse,
// strike position, unison beating, dampers), the reed models (partials, decay, pickup bark), polyphony and stealing, pedal, MIDI, a torture
// run and a two-thread race. ASan + UBSan + float-cast-overflow.
#include <Arduino.h>
#include <thread>
#include <atomic>
#include <vector>
#include <random>
#include <cmath>
#include <string>
#include <complex>
#include <algorithm>
#define private public
#include "physmod_manager.h"
#undef private
#include "midi_handler.h"
volatile uint8_t g_cpu_load_pct = 0;
static int fails = 0;
#define CHECK(c, ...) do { if (c) printf("PASS %s\n", #c); else { printf("FAIL %s   ", #c); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)
static const double FS = SAMPLE_RATE;

static std::vector<float> run(PhysModManager& m, long n) { std::vector<float> o((size_t)n); for (long i = 0; i < n; i++) { int16_t l, r; m.tick(l, r); o[(size_t)i] = (float)l / 32768.0f; } return o; }
static double peakOf(const std::vector<float>& v, size_t a, size_t b) { double p = 0; for (size_t i = a; i < b && i < v.size(); i++) p = std::max(p, (double)std::fabs(v[i])); return p; }
static double rmsOf(const std::vector<float>& v, size_t a, size_t b) { double s = 0; size_t n = 0; for (size_t i = a; i < b && i < v.size(); i++) { s += (double)v[i] * v[i]; n++; } return std::sqrt(s / (double)(n ? n : 1)); }
// amplitude of one frequency (single-bin DFT, Hann window)
static double binAmp(const std::vector<float>& v, size_t a, size_t n, double hz) {
    double re = 0, im = 0, ws = 0; for (size_t i = 0; i < n; i++) { const double h = 0.5 - 0.5 * std::cos(2 * M_PI * (double)i / (double)n), w = 2 * M_PI * hz * (double)(a + i) / FS; re += h * v[a + i] * std::cos(w); im += h * v[a + i] * std::sin(w); ws += h; }
    return 2.0 * std::sqrt(re * re + im * im) / ws;
}
// the frequency of the spectral peak near `hz` (golden-section on the Hann-windowed DFT)
static double peakNear(const std::vector<float>& v, size_t a, size_t n, double hz, double rel) {
    double lo = hz * (1 - rel), hi = hz * (1 + rel); const double g = 0.6180339887;
    double x1 = hi - g * (hi - lo), x2 = lo + g * (hi - lo), f1 = binAmp(v, a, n, x1), f2 = binAmp(v, a, n, x2);
    for (int i = 0; i < 40; i++) { if (f1 > f2) { hi = x2; x2 = x1; f2 = f1; x1 = hi - g * (hi - lo); f1 = binAmp(v, a, n, x1); } else { lo = x1; x1 = x2; f1 = f2; x2 = lo + g * (hi - lo); f2 = binAmp(v, a, n, x2); } }
    return 0.5 * (lo + hi);
}
// frequency from the phase slope between consecutive blocks (demodulated at f_ref): independent of the decay of the note, unlike the peak of a window
static double freqByPhase(const std::vector<float>& x, size_t a, double fref, size_t block, int nblk) {
    double prev = 0, sum = 0; int cnt = 0;
    for (int k = 0; k < nblk; k++) {
        double re = 0, im = 0; for (size_t i = 0; i < block; i++) { const size_t j = a + (size_t)k * block + i; const double h = 0.5 - 0.5 * std::cos(2 * M_PI * (double)i / (double)block), w = 2 * M_PI * fref * (double)j / FS; re += h * x[j] * std::cos(w); im -= h * x[j] * std::sin(w); }
        const double ph = std::atan2(im, re); if (k > 0) { double d = ph - prev; while (d > M_PI) d -= 2 * M_PI; while (d < -M_PI) d += 2 * M_PI; sum += d; cnt++; } prev = ph;
    }
    return fref + (sum / cnt) * FS / (2 * M_PI * (double)block);
}
static double hzOf(int key) { return 440.0 * std::pow(2.0, (key - 69) / 12.0); }
static double cents(double f, double ref) { return 1200.0 * std::log2(f / ref); }
static double dB(double x) { return 20 * std::log10(x + 1e-30); }
// a fresh machine on a patch, effects off, volume up, the stated knobs overridden
static void fresh(PhysModManager& m, int patch) { m.init(); m.setPatch((uint8_t)patch); m.setParam(P_VOL, 127); }
static void knobs(PhysModManager& m, int hard, int decay, int tone, int pos, int detu, int inha, int bark) {
    m.setParam(P_HARD, (uint8_t)hard); m.setParam(P_DECAY, (uint8_t)decay); m.setParam(P_TONE, (uint8_t)tone); m.setParam(P_POS, (uint8_t)pos);
    m.setParam(P_DETU, (uint8_t)detu); m.setParam(P_INHA, (uint8_t)inha); m.setParam(P_BARK, (uint8_t)bark);
}
static Evt& ev(PhysModManager& m, int back) { return m._ring[(m._rw + EVT_RING - back) & (EVT_RING - 1)]; }     // the back-th newest event in the ring (1 = newest)
static std::vector<float> note(PhysModManager& m, int key, int vel, long n) { m.panic(); run(m, 2048); m.noteOn((uint8_t)key, (uint8_t)vel); return run(m, n); }

static void test_filters() {
    // the phase-delay formulas that tune the string, against a direct evaluation of the transfer function
    for (float a : { -0.6f, -0.2f, 0.0f, 0.3f }) for (float w : { 0.01f, 0.1f, 0.5f, 1.5f, 3.0f }) {
        const std::complex<double> z1 = std::polar(1.0, -(double)w); const std::complex<double> H = ((double)a + z1) / (1.0 + (double)a * z1);
        const double ref = -std::arg(H) / w; const double ref2 = ref < 0 ? ref + 2 * M_PI / w : ref; const PmTrig g = pmTrig(w);
        CHECK(std::fabs(pmAllpassDelay(a, g) - ref2) < 2e-3 * (1 + ref2), "all-pass delay a=%.1f w=%.2f: %.5f vs %.5f", a, w, pmAllpassDelay(a, g), ref2);
    }
    for (float a : { 0.0f, 0.2f, 0.6f, 0.9f }) for (float w : { 0.05f, 0.5f, 2.0f }) {
        const std::complex<double> z1 = std::polar(1.0, -(double)w); const std::complex<double> H = (1.0 - a) / (1.0 - (double)a * z1); const PmTrig g = pmTrig(w);
        CHECK(std::fabs(pmLowpassDelay(a, g) + std::arg(H) / w) < 1e-3 && std::fabs(pmLowpassMag(a, g) - std::abs(H)) < 1e-4, "low-pass delay and magnitude a=%.1f w=%.2f", a, w);
    }
    for (float frac : { 0.5f, 0.8f, 1.0f, 1.3f, 1.49f }) for (float w : { 0.01f, 0.3f, 0.9f }) { const PmTrig g = pmTrig(w); CHECK(std::fabs(pmAllpassDelay(pmTuningCoef(frac, g), g) - frac) < 1e-3, "tuning coefficient for %.2f samples at w=%.2f", frac, w); }
}

static void test_tuning() {
    // every model, from A0 to C8: the fundamental is where it should be (unison detune and the pickup curve off)
    static PhysModManager m; double worst[N_MODELS] = { 0, 0, 0, 0 }; int worstKey[N_MODELS] = { 0 }, nTested = 0;
    const int patch[N_MODELS] = { 0, 4, 6, 8 };
    for (int md = 0; md < N_MODELS; md++) {
        for (int key : { 21, 24, 28, 33, 40, 45, 52, 57, 64, 69, 76, 81, 88, 93, 100, 105, 108 }) {
            fresh(m, patch[md]); m.setParam(P_DETU, 0); m.setParam(P_BARK, 0); if (md == M_RHODES) m.setParam(P_DETU, 0);
            m.panic(); run(m, 2048); m.noteOn((uint8_t)key, 100); if (md == M_CLAV) ev(m, 1).nd.pickN = 0;   // the pickup comb tilts a narrow peak: measure the string itself
            auto x = run(m, (long)(FS * 4.0));
            const double f = hzOf(key), t60 = m.infoT60 / 10.0; const double bs = std::max(0.1, 8.0 / f); const size_t block = (size_t)(bs * FS), a0 = (size_t)(0.03 * FS);     // blocks of 8 periods: the image at -f must not bias the phase
            int nb = (int)(0.5 * t60 / bs) + 1; if (nb > 10) nb = 10; if (nb < 3) nb = 3;
            if (rmsOf(x, a0, a0 + block * (size_t)nb) < 1e-4) continue;
            const double e = std::fabs(cents(freqByPhase(x, a0, f, block, nb), f)); nTested++;
            if (e > worst[md]) { worst[md] = e; worstKey[md] = key; }
        }
        printf("   tuning, worst deviation of the fundamental, %-9s %.2f cents (key %d), %d notes measured so far\n", MODEL_NAME[md], worst[md], worstKey[md], nTested);
    }
    CHECK(worst[M_PIANO] < 0.5, "piano: every key within 0.5 cents (worst %.2f)", worst[M_PIANO]);
    CHECK(worst[M_CLAV] < 3.0, "clavinet: every key within 3 cents (a strongly damped loop: its natural frequency leans away from the phase-matching frequency) (worst %.2f)", worst[M_CLAV]);
    CHECK(worst[M_WURLY] < 0.5, "wurlitzer: every key within 0.5 cents (worst %.2f)", worst[M_WURLY]);
    CHECK(worst[M_RHODES] < 0.5, "rhodes: every key within 0.5 cents (the tone bar adds 0.2) (worst %.2f)", worst[M_RHODES]);
}

static void test_stiffness() {
    // the partials of a stiff string sound at k f0 sqrt(1 + B k^2): measured on A2, for the stiffness of the key and for INHA at both ends
    static PhysModManager m; const int key = 45; const double f0 = hzOf(key);
    double got[3]; const int inha[3] = { 0, 64, 127 };
    for (int i = 0; i < 3; i++) {
        fresh(m, 0); knobs(m, 64, 90, 100, 44, 0, inha[i], 0);
        auto x = note(m, key, 110, (long)(FS * 2.0));
        const double B = PhysModManager::stiffness(key) * inharmScaleOf((uint8_t)inha[i]); const int k = 6;
        const double pred = k * f0 * std::sqrt(1 + B * k * k);
        got[i] = peakNear(x, (size_t)(0.05 * FS), (size_t)(1.2 * FS), pred, 0.03);
        CHECK(std::fabs(cents(got[i], pred)) < 6.0, "A2 INHA %3d: partial 6 at %.2f Hz, predicted %.2f (%.1f cents off; the harmonic would be %.2f)", inha[i], got[i], pred, cents(got[i], pred), 6 * f0);
    }
    CHECK(got[2] > got[1] && got[1] > got[0] && cents(got[2], 6 * f0) > 20.0, "more INHA, sharper partials (INHA 127: %.1f cents sharp at the 6th partial)", cents(got[2], 6 * f0));
    CHECK(cents(got[0], 6 * f0) < 3.0, "INHA 0: nearly harmonic (%.1f cents)", cents(got[0], 6 * f0));
    // the fundamental stays on pitch whatever the stiffness
    fresh(m, 0); knobs(m, 64, 90, 100, 44, 0, 127, 0); auto x = note(m, key, 110, (long)(FS * 1.5));
    CHECK(std::fabs(cents(peakNear(x, (size_t)(0.05 * FS), (size_t)(1.0 * FS), f0, 0.02), f0)) < 1.5, "the fundamental is not moved by the stiffness (INHA 127)");
}

// the amplitude of a partial over time: windowed DFT, slope of the dB values -> T60
static double t60Of(const std::vector<float>& x, double hz, double t0, double t1) {
    const size_t w = (size_t)(0.25 * FS); std::vector<double> t, a;
    for (double s = t0; s + 0.25 <= t1; s += 0.125) { t.push_back(s + 0.125); a.push_back(dB(binAmp(x, (size_t)(s * FS), w, hz))); }
    double st = 0, sa = 0, stt = 0, sta = 0; const double n = (double)t.size(); for (size_t i = 0; i < t.size(); i++) { st += t[i]; sa += a[i]; stt += t[i] * t[i]; sta += t[i] * a[i]; }
    const double slope = (n * sta - st * sa) / (n * stt - st * st);                // dB per second
    return -60.0 / slope;
}
static void test_decay() {
    // the decay time follows the design law: long in the bass, shorter in the treble; the high partials die faster than the fundamental
    static PhysModManager m; double prev = 1e9;
    for (int key : { 36, 48, 60, 72, 84 }) {
        fresh(m, 0); knobs(m, 64, 70, 64, 44, 0, 64, 0);
        auto x = note(m, key, 100, (long)(FS * 6.0)); const double f = hzOf(key), d = m.infoT60 / 10.0;
        const double t60 = t60Of(x, f, 0.3, std::min(0.3 + 0.9 * d, 5.0));
        CHECK(t60 > 0.6 * d && t60 < 1.6 * d, "piano key %d: fundamental T60 %.1f s, designed %.1f s", key, t60, d);
        CHECK(d < prev, "T60 falls with pitch (key %d: %.1f s)", key, d); prev = d;
    }
    fresh(m, 0); knobs(m, 90, 70, 64, 44, 0, 64, 0); auto x = note(m, 48, 100, (long)(FS * 3.0)); const double f = hzOf(48);
    const double t1 = t60Of(x, f, 0.2, 2.0);
    const double inh = std::sqrt(1 + PhysModManager::stiffness(48) * 8 * 8);
    const double t8 = t60Of(x, 8 * f * inh, 0.2, 1.2);
    CHECK(t8 < 0.5 * t1, "the 8th partial decays faster than the fundamental (T60 %.2f s vs %.2f s)", t8, t1);
    // DECAY and TONE
    double d0, d1; fresh(m, 0); m.setParam(P_DECAY, 20); note(m, 60, 100, 16); d0 = m.infoT60 / 10.0; m.setParam(P_DECAY, 110); note(m, 60, 100, 16); d1 = m.infoT60 / 10.0;
    CHECK(d1 > 6 * d0, "DECAY 110 rings much longer than DECAY 20 (%.1f s vs %.1f s)", d1, d0);
    fresh(m, 0); m.setParam(P_TONE, 10); auto dull = note(m, 60, 100, (long)(FS * 1.0)); m.setParam(P_TONE, 120); auto bright = note(m, 60, 100, (long)(FS * 1.0));
    const double r0 = binAmp(dull, (size_t)(0.5 * FS), (size_t)(0.4 * FS), 3.0 * 261.6) / binAmp(dull, (size_t)(0.5 * FS), (size_t)(0.4 * FS), 261.6);
    const double r1 = binAmp(bright, (size_t)(0.5 * FS), (size_t)(0.4 * FS), 3.0 * 261.6) / binAmp(bright, (size_t)(0.5 * FS), (size_t)(0.4 * FS), 261.6);
    CHECK(r1 > 3.0 * r0, "TONE opens the loop filter: 3rd/1st partial after 0.5 s %.3f -> %.3f", r0, r1);
}

static double centroid(const std::vector<float>& x, size_t a, size_t n, double f0, int nh) {   // spectral centroid over the first nh harmonics, in units of f0
    double s = 0, w = 0; for (int k = 1; k <= nh; k++) { const double am = binAmp(x, a, n, k * f0); s += k * am; w += am; } return s / (w + 1e-30);
}
static void test_hammer() {
    // harder and louder strokes are brighter (shorter contact pulse) and louder; the pulse width follows the Hertz law
    static PhysModManager m; fresh(m, 0); knobs(m, 64, 70, 64, 44, 0, 64, 0);
    double lev[4], cen[4]; const int vel[4] = { 25, 55, 90, 127 };
    for (int i = 0; i < 4; i++) { auto x = note(m, 55, vel[i], (long)(FS * 0.5)); lev[i] = rmsOf(x, 0, (size_t)(0.3 * FS)); cen[i] = centroid(x, 200, 8192, hzOf(55), 12); }
    CHECK(lev[0] < lev[1] && lev[1] < lev[2] && lev[2] < lev[3] && lev[3] / lev[0] > 8.0, "level rises with velocity: %.4f %.4f %.4f %.4f", lev[0], lev[1], lev[2], lev[3]);
    CHECK(cen[0] < cen[1] && cen[1] < cen[2] && cen[2] < cen[3], "brightness (centroid, in harmonics) rises with velocity: %.2f %.2f %.2f %.2f", cen[0], cen[1], cen[2], cen[3]);
    double cH[2]; const int hd[2] = { 5, 125 };
    for (int i = 0; i < 2; i++) { m.setParam(P_HARD, (uint8_t)hd[i]); auto x = note(m, 55, 90, (long)(FS * 0.5)); cH[i] = centroid(x, 200, 8192, hzOf(55), 12); }
    CHECK(cH[1] > 1.4 * cH[0], "a hard hammer is brighter than a soft one: centroid %.2f -> %.2f", cH[0], cH[1]);
    m.setParam(P_HARD, 64); Evt e; (void)e;
    NoteData a, b; m.noteOn(60, 127); m.noteOn(60, 20); a = ev(m, 2).nd; b = ev(m, 1).nd;
    const double ratio = (1.0 / b.pulseInc) / (1.0 / a.pulseInc), expect = std::pow(127.0 / 20.0, 0.2);
    CHECK(std::fabs(ratio - expect) < 0.03 * expect || (1.0 / b.pulseInc) >= 0.8 * FS / hzOf(60) - 1, "contact time ~ v^-0.2: %.3f vs %.3f", ratio, expect);
}
static void test_strike() {
    // the strike position is a comb: a partial with a node under the hammer is missing. Key 48, beta set so that the 5th partial sits on the node
    static PhysModManager m; fresh(m, 0); knobs(m, 40, 90, 110, 0, 0, 0, 0);
    int bestPos = -1; double bestErr = 9;
    for (int p = 0; p < 128; p++) { const double T = FS / hzOf(48), beta = 0.04 * std::pow(12.5, p / 127.0); const int M = std::max(1, (int)(beta * T + 0.5)); const double e = std::fabs(5.0 * M / T - std::round(5.0 * M / T)); if (e < bestErr) { bestErr = e; bestPos = p; } }
    m.setParam(P_POS, (uint8_t)bestPos);
    auto x = note(m, 48, 100, (long)(FS * 1.2)); const double f = hzOf(48);
    const double a4 = binAmp(x, 3000, 16384, 4 * f), a5 = binAmp(x, 3000, 16384, 5 * f), a6 = binAmp(x, 3000, 16384, 6 * f);
    CHECK(a5 < 0.3 * std::min(a4, a6), "POS %d puts a node on partial 5: %.5f vs neighbours %.5f %.5f (%.1f dB down)", bestPos, a5, a4, a6, dB(a5 / std::min(a4, a6)));
}
static void test_unison() {
    // three strings, detuned: beating. DETU 0: a smooth decay; DETU 100: the amplitude of the fundamental fluctuates
    static PhysModManager m; double depth[2]; const int det[2] = { 0, 100 };
    for (int i = 0; i < 2; i++) {
        fresh(m, 0); knobs(m, 64, 100, 64, 44, det[i], 64, 0);
        auto x = note(m, 64, 100, (long)(FS * 4.0)); const double f = hzOf(64);
        std::vector<double> a; for (double s = 0.4; s < 3.2; s += 0.05) a.push_back(dB(binAmp(x, (size_t)(s * FS), (size_t)(0.1 * FS), f)));
        // remove the trend (straight line) and take the standard deviation
        const size_t n = a.size(); double st = 0, sa = 0, stt = 0, sta = 0; for (size_t k = 0; k < n; k++) { st += k; sa += a[k]; stt += (double)k * k; sta += k * a[k]; }
        const double sl = (n * sta - st * sa) / (n * stt - st * st), ic = (sa - sl * st) / n; double v = 0; for (size_t k = 0; k < n; k++) { const double r = a[k] - (ic + sl * k); v += r * r; } depth[i] = std::sqrt(v / n);
    }
    CHECK(depth[1] > 4 * depth[0] && depth[1] > 0.8, "unison strings beat: fluctuation of the fundamental %.2f dB (DETU 0: %.2f dB)", depth[1], depth[0]);
    fresh(m, 0); m.setParam(P_DETU, 90); m.noteOn(40, 100); m.noteOn(60, 100); m.noteOn(30, 100);
    const NoteData n40 = ev(m, 3).nd, n60 = ev(m, 2).nd, n30 = ev(m, 1).nd;
    CHECK(n30.nStr == 1 && n40.nStr == 2 && n60.nStr == 3, "strings per note: bass 1, tenor 2, treble 3 (%d %d %d)", n30.nStr, n40.nStr, n60.nStr);
}

static void test_dampers() {
    static PhysModManager m; fresh(m, 0);
    auto x = note(m, 60, 100, (long)(FS * 1.0)); const double held = rmsOf(x, (size_t)(0.8 * FS), (size_t)(1.0 * FS));
    m.noteOff(60); auto y = run(m, (long)(FS * 1.0));
    CHECK(rmsOf(y, (size_t)(0.5 * FS), (size_t)(0.7 * FS)) < held * 0.03, "the damper stops the string (release: %.1f dB in 0.5 s)", dB(rmsOf(y, (size_t)(0.5 * FS), (size_t)(0.7 * FS)) / held));
    CHECK(m.activeVoices() == 0, "the voice is freed after the release");
    // pedal: the note goes on ringing after the key is up, and stops when the pedal goes up
    fresh(m, 0); m.setPedal(true); m.noteOn(60, 100); run(m, 4096); m.noteOff(60); auto z = run(m, (long)(FS * 1.0));
    const double after = rmsOf(z, (size_t)(0.8 * FS), (size_t)(1.0 * FS));
    fresh(m, 0); m.noteOn(60, 100); run(m, 4096); m.noteOff(60); auto z2 = run(m, (long)(FS * 1.0)); const double damped = rmsOf(z2, (size_t)(0.8 * FS), (size_t)(1.0 * FS));
    CHECK(after > 100 * damped && after > 1e-3, "with the pedal down the note rings on: %.1f dB louder after 0.8 s than the same note released without the pedal", dB(after / (damped + 1e-12)));
    fresh(m, 0); m.setPedal(true); m.noteOn(60, 100); run(m, 4096); m.noteOff(60); run(m, (long)(FS * 1.0));
    m.setPedal(false); auto w = run(m, (long)(FS * 1.0));
    CHECK(rmsOf(w, (size_t)(0.6 * FS), (size_t)(0.8 * FS)) < 0.05 * after, "pedal up: the strings are damped (%.1f dB)", dB(rmsOf(w, (size_t)(0.6 * FS), (size_t)(0.8 * FS)) / after));
    // the same key struck again while the old note is still ringing: no crash and the old one fades (no pile-up of voices)
    fresh(m, 0); for (int i = 0; i < 20; i++) { m.noteOn(60, 100); run(m, 2000); }
    CHECK(m.activeVoices() <= 3, "a re-struck key does not pile up voices (%d)", m.activeVoices());
}

static void test_reeds() {
    // Wurlitzer: the clamped-free bar partials 1 : 6.27 : 17.55; Rhodes: tine and tone bar
    static PhysModManager m; fresh(m, 4); knobs(m, 90, 70, 100, 64, 0, 64, 0);
    auto x = note(m, 48, 110, (long)(FS * 1.5)); const double f = hzOf(48), win = (size_t)(0.5 * FS);
    const double a1 = binAmp(x, 400, (size_t)win, f), a2 = binAmp(x, 400, (size_t)win, 6.27 * f), a3 = binAmp(x, 400, (size_t)win, 17.55 * f), ah = binAmp(x, 400, (size_t)win, 3.5 * f);
    CHECK(a2 > 10 * ah && a3 > 5 * ah && a1 > a2, "Wurlitzer partials at 6.27 and 17.55 times f0 (%.4f %.4f %.4f; between them %.5f)", a1, a2, a3, ah);
    const double t1 = t60Of(x, f, 0.1, 1.2), t2 = t60Of(x, 6.27 * f, 0.1, 0.5);
    CHECK(t2 < 0.5 * t1, "the bar's upper partial dies quickly (T60 %.2f s vs %.2f s for the fundamental)", t2, t1);
    // the Rhodes tone bar: two fundamentals a few cents apart -> slow beating
    fresh(m, 6); knobs(m, 60, 100, 64, 64, 100, 64, 0);
    auto r = note(m, 60, 100, (long)(FS * 5.0)); const double f6 = hzOf(60), beatHz = f6 * (std::pow(2.0, (0.4 + 7.0 * 100 / 127.0) / 1200.0) - 1);
    std::vector<double> env; for (double s = 0.3; s < 4.5; s += 0.04) env.push_back(binAmp(r, (size_t)(s * FS), (size_t)(0.08 * FS), f6 + 0.5 * beatHz));
    double mx = 0, mn = 1e9; for (double e : env) { mx = std::max(mx, e); mn = std::min(mn, e); }
    int cross = 0; double mean = 0; for (double e : env) mean += e; mean /= (double)env.size(); for (size_t i = 1; i < env.size(); i++) if ((env[i] - mean) * (env[i - 1] - mean) < 0) cross++;
    CHECK(cross >= 2 && mx > 1.5 * mn, "Rhodes: the tine and the tone bar beat (%.2f Hz expected): envelope varies %.1f dB", beatHz, dB(mx / mn));
}
static double harm(const std::vector<float>& x, size_t a, size_t n, double f0, int k) { return binAmp(x, a, n, k * f0); }
static void test_bark() {
    // the pickup: out = x / (1 - c x). At BARK 0 the note is a sum of resonators (no harmonics); with BARK it grows even harmonics, and more of them the harder the stroke
    static PhysModManager m; const double f = hzOf(52);
    fresh(m, 4); knobs(m, 70, 70, 64, 64, 0, 64, 0);
    auto clean = note(m, 52, 120, (long)(FS * 0.6)); const double h2c = harm(clean, 800, 8192, f, 2) / harm(clean, 800, 8192, f, 1);
    fresh(m, 4); knobs(m, 70, 70, 64, 64, 0, 64, 127);
    auto loud = note(m, 52, 120, (long)(FS * 0.6)); auto soft = note(m, 52, 30, (long)(FS * 0.6));
    const double h2l = harm(loud, 800, 8192, f, 2) / harm(loud, 800, 8192, f, 1), h2s = harm(soft, 800, 8192, f, 2) / harm(soft, 800, 8192, f, 1);
    CHECK(h2c < 0.003, "BARK 0: no second harmonic (%.1f dB)", dB(h2c));
    CHECK(h2l > 0.08, "BARK 127, hard stroke: strong 2nd harmonic (%.1f dB)", dB(h2l));
    CHECK(h2l > 3.0 * h2s, "bark grows with the stroke: 2nd harmonic %.1f dB at velocity 120, %.1f dB at velocity 30", dB(h2l), dB(h2s));
    CHECK(std::fabs(dB(harm(loud, 800, 8192, f, 1)) - dB(harm(clean, 800, 8192, f, 1))) < 6.0, "the bark does not change the level much (%.1f dB)", dB(harm(loud, 800, 8192, f, 1)) - dB(harm(clean, 800, 8192, f, 1)));
    // the asymmetry: the positive and the negative peaks differ
    double pp = 0, pn = 0; for (size_t i = 800; i < 12000; i++) { pp = std::max(pp, (double)loud[i]); pn = std::max(pn, (double)-loud[i]); }
    CHECK(std::fabs(dB(pp / pn)) > 1.0, "the pickup is asymmetric: peaks %.3f and %.3f", pp, -pn);
}
static void test_clav() {
    static PhysModManager m; fresh(m, 8); knobs(m, 100, 64, 90, 20, 0, 20, 0);
    auto a = note(m, 48, 100, (long)(FS * 0.6)); knobs(m, 100, 64, 90, 100, 0, 20, 0); auto b = note(m, 48, 100, (long)(FS * 0.6)); const double f = hzOf(48);
    // the pickup comb removes the partials whose node is under the pickup: the two positions give different spectra
    double d = 0; for (int k = 1; k <= 12; k++) d += std::fabs(dB(binAmp(a, 300, 8192, k * f)) - dB(binAmp(b, 300, 8192, k * f)));
    CHECK(d / 12 > 3.0, "the clavinet's pickup position changes the spectrum (mean difference %.1f dB per partial)", d / 12);
    CHECK(m.infoStr == 1, "one string per note");
    const double T60 = m.infoT60 / 10.0; CHECK(T60 < 2.0, "short sustain (%.1f s)", T60);
}

static void test_voices() {
    static PhysModManager m; fresh(m, 0);
    for (int i = 0; i < 12; i++) m.noteOn((uint8_t)(40 + 3 * i), 100);
    auto x = run(m, 8192);
    CHECK(m.activeVoices() <= N_VOICES && m.voicesNow <= N_POLY + 2, "12 notes on %d voices: %d sounding", N_POLY, m.voicesNow);
    int live = 0; for (int i = 0; i < N_VOICES; i++) live += (m._v[i].active && !m._v[i].fast);
    CHECK(live <= N_POLY, "at most %d voices are alive (%d); the stolen ones fade out", N_POLY, live);
    // stealing does not click: the largest step between two samples around a steal is no bigger than in the unstolen signal
    fresh(m, 0); for (int i = 0; i < N_POLY; i++) m.noteOn((uint8_t)(50 + 2 * i), 90); auto y0 = run(m, 6000);
    double base = 0; for (size_t i = 1; i < y0.size(); i++) base = std::max(base, (double)std::fabs(y0[i] - y0[i - 1]));
    m.noteOn(30, 90); m.noteOn(31, 90); auto y1 = run(m, 4000); double st = 0; for (size_t i = 1; i < y1.size(); i++) st = std::max(st, (double)std::fabs(y1[i] - y1[i - 1]));
    CHECK(st < 2.0 * base + 0.02, "stealing a voice makes no click (largest step %.4f, before %.4f)", st, base);
    // the new note is audible
    CHECK(rmsOf(y1, 0, 4000) > 0.0, "the notes sound");
    // notes outside the keyboard are ignored; velocity 0 is a note-off
    fresh(m, 0); m.noteOn(5, 100); m.noteOn(120, 100); run(m, 256); CHECK(m.activeVoices() == 0, "keys outside A0..C8 are ignored");
    m.noteOn(60, 100); run(m, 64); m.noteOn(60, 0); auto z = run(m, (long)(FS * 0.8)); CHECK(rmsOf(z, (size_t)(0.5 * FS), (size_t)(0.8 * FS)) < 0.01 * rmsOf(z, 0, 2000) + 1e-6, "note-on with velocity 0 releases");
}
static void test_patches() {
    // every patch on every key range: finite, bounded, level in a sane band, and it ends
    static PhysModManager m;
    for (int p = 0; p < N_PRESETS; p++) {
        double lo = 9, hi = 0;
        for (int key : { 21, 36, 60, 84, 108 }) {
            fresh(m, p); auto y = note(m, key, 100, (long)(FS * 0.5)); bool fin = true; for (float v : y) if (!std::isfinite(v)) fin = false;
            const double r = rmsOf(y, 0, (size_t)(0.3 * FS)), pk = peakOf(y, 0, y.size()); lo = std::min(lo, r); hi = std::max(hi, r);
            CHECK(fin && pk < 0.98, "%s key %d: finite, peak %.3f", PRESETS[p].name, key, pk);
        }
        CHECK(hi / lo < 2.6, "%s: even level from the bass to the treble (RMS %.3f .. %.3f = %.1f dB)", PRESETS[p].name, lo, hi, dB(hi / lo));
        fresh(m, p); m.noteOn(60, 100); run(m, 4096); m.noteOff(60); auto t = run(m, (long)(FS * 3.0)); CHECK(rmsOf(t, (size_t)(2.5 * FS), t.size()) < 1e-3, "%s: a released note ends", PRESETS[p].name);
    }
    // the four models at their first patch are about equally loud: the same RMS for the three sustained instruments, and the clavinet (a spiky pluck) the same PEAK
    double lv[N_MODELS], pk[N_MODELS]; const int pt[N_MODELS] = { 0, 4, 6, 8 };
    for (int md = 0; md < N_MODELS; md++) { fresh(m, pt[md]); auto y = note(m, 60, 100, (long)(FS * 0.5)); lv[md] = rmsOf(y, 0, (size_t)(0.3 * FS)); pk[md] = peakOf(y, 0, y.size()); }
    CHECK(dB(std::max({ lv[0], lv[1], lv[2] }) / std::min({ lv[0], lv[1], lv[2] })) < 3.0, "piano, Wurlitzer and Rhodes have the same RMS (%.3f %.3f %.3f)", lv[0], lv[1], lv[2]);
    CHECK(dB(std::max({ pk[0], pk[1], pk[2], pk[3] }) / std::min({ pk[0], pk[1], pk[2], pk[3] })) < 9.0, "and all four have peaks within 9 dB (%.3f %.3f %.3f %.3f)", pk[0], pk[1], pk[2], pk[3]);
    // a patch change keeps VOL and the effects
    fresh(m, 0); m.setParam(P_VOL, 77); m.setParam(P_REV, 40); m.setPatch(5); CHECK(m.pv[P_VOL] == 77 && m.pv[P_REV] == 40 && m.model == M_WURLY && m.pv[P_BARK] == PRESETS[5].v[6], "a patch loads the model and the instrument knobs only");
    m.setPatch(23); CHECK(m.patchNo == 23 % N_PRESETS, "program numbers wrap");
}
static void test_extremes() {
    // every knob to both ends, every model: finite, bounded, silent in the end
    static PhysModManager m; int bad = 0; std::mt19937 g(11);
    for (int p : { 0, 2, 4, 5, 6, 7, 8, 9 }) for (int trial = 0; trial < 14; trial++) {
        fresh(m, p); for (int k = 0; k < 7; k++) m.setParam((uint8_t)k, (g() & 1) ? 127 : 0); if (trial >= 8) for (int k = 0; k < 7; k++) m.setParam((uint8_t)k, (uint8_t)(g() % 128));
        const int key = 21 + (int)(g() % 88); m.noteOn((uint8_t)key, (uint8_t)(1 + g() % 127)); m.noteOn((uint8_t)(key + 4 > 108 ? key : key + 4), 127);
        auto y = run(m, 20000); for (float v : y) if (!std::isfinite(v) || std::fabs(v) > 1.0f) { bad++; printf("   bad: patch %d trial %d key %d: peak %.3f\n", p, trial, key, peakOf(y, 0, y.size())); break; }
        m.noteOff((uint8_t)key); m.panic(); auto t = run(m, 44100); if (peakOf(t, 33075, t.size()) > 1e-3) { bad++; printf("   bad: patch %d trial %d not silent 0.75 s after panic %.5f\n", p, trial, peakOf(t, 33075, t.size())); }
    }
    CHECK(bad == 0, "knobs at their extremes: all finite, bounded and silent after a panic (%d bad)", bad);
}

static void test_midi() {
    extern int g_on, g_off, g_cc, g_pc, g_ccLast; extern uint8_t g_noteLast; g_on = g_off = g_cc = g_pc = 0;
    for (uint8_t b : { 0x90, 60, 100, 0x80, 60, 0, 0xB0, 1, 64, 0xC0, 5 }) _parseUartByte(b);
    CHECK(g_on == 1 && g_off == 1 && g_cc == 1 && g_pc == 1, "UART MIDI: note on, note off, CC, program change (%d %d %d %d)", g_on, g_off, g_cc, g_pc);
    g_on = 0; for (uint8_t b : { 0xF0, 0x43, 0x00, 0x09, 0x20, 0x00, 0x11, 0x40, 0x41, 0xF7 }) _parseUartByte(b);       // a SysEx message: its data bytes must not turn into notes
    for (int i = 0; i < 40; i++) _parseUartByte(0x44);
    CHECK(g_on == 0, "SysEx data is skipped (%d notes)", g_on);
    g_on = 0; for (uint8_t b : { 0x90, 60, 0xF8, 100 }) _parseUartByte(b); CHECK(g_on == 1, "a clock byte inside a message does not corrupt it");
    static PhysModManager m; fresh(m, 0);
    CHECK(m.handleCC(1, 99) && m.pv[P_HARD] == 99 && m.handleCC(2, 20) && m.pv[P_DECAY] == 20 && m.handleCC(7, 60) && m.pv[P_VOL] == 60 && m.handleCC(8, 70) && m.pv[P_REV] == 70, "CC 1..8 = the AKAI knobs (hardness, decay, tone, position, detune, bark, volume, reverb)");
    CHECK(m.handleCC(74, 33) && m.pv[P_TONE] == 33 && m.handleCC(72, 44) && m.pv[P_DECAY] == 44 && !m.handleCC(99, 1), "the standard CC numbers; an unknown CC is reported");
    CHECK(m.handleCC(64, 127) && m.pedalDown && m.handleCC(64, 0) && !m.pedalDown, "CC 64 = sustain pedal");
    m.noteOn(60, 100); run(m, 1000); m.pitchBend(8000); run(m, 100); const double f = hzOf(60); auto x = run(m, (long)(FS * 0.4));
    CHECK(std::fabs(cents(peakNear(x, 0, x.size(), f, 0.03), f)) < 3.0, "pitch bend is ignored");
}
static void test_torture() {
    static PhysModManager m; fresh(m, 0); std::mt19937 g(77); long samples = 0;
    for (int round = 0; round < 3000; round++) {
        switch (g() % 9) {
            case 0: case 1: case 2: m.noteOn((uint8_t)(15 + g() % 100), (uint8_t)(1 + g() % 127)); break;
            case 3: case 4: m.noteOff((uint8_t)(15 + g() % 100)); break;
            case 5: m.setParam((uint8_t)(g() % P_WAH), (uint8_t)(g() % 128)); break;
            case 6: m.setPatch((uint8_t)(g() % N_PRESETS)); break;
            case 7: m.setPedal(g() & 1); break;
            default: m.handleCC((uint8_t)(g() % 127), (uint8_t)(g() % 128)); break;
        }
        for (int i = 0; i < 500; i++) { int16_t l, r; m.tick(l, r); samples++; }
        if (round % 500 == 499) m.panic();
    }
    bool sane = true; for (int i = 0; i < N_VOICES; i++) { const Voice& v = m._v[i]; if (!v.active) continue; for (int k = 0; k < 3; k++) if (!std::isfinite(v.lp[k]) || !std::isfinite(v.ay[k]) || std::fabs(v.lp[k]) > 50) sane = false; for (int k = 0; k < N_MODES; k++) if (!std::isfinite(v.my1[k])) sane = false; }
    CHECK(sane, "after %ld samples of random play all voice state is finite", samples);
    m.panic(); auto tail = run(m, 44100 * 2); CHECK(peakOf(tail, 44100, tail.size()) < 1e-3 && m.activeVoices() == 0, "everything ends after a panic");
}
static void test_race() {                      // core 0 hammering while "core 1" ticks: no crash, no sanitizer report
    static PhysModManager m; fresh(m, 0); std::atomic<bool> stop(false);
    std::thread audio([&] { while (!stop) { int16_t l, r; m.tick(l, r); } });
    std::mt19937 g(3);
    for (int i = 0; i < 20000; i++) { m.noteOn((uint8_t)(24 + g() % 80), 100); if (i % 3 == 0) m.noteOff((uint8_t)(24 + g() % 80)); if (i % 50 == 0) m.setParam((uint8_t)(g() % P_WAH), (uint8_t)(g() % 128)); if (i % 700 == 0) m.setPatch((uint8_t)(g() % N_PRESETS)); if (i % 900 == 0) m.panic(); }
    stop = true; audio.join(); CHECK(true, "two-thread hammering finished");
}
int main() {
    test_filters(); test_tuning(); test_stiffness(); test_decay(); test_hammer(); test_strike(); test_unison(); test_dampers(); test_reeds(); test_bark(); test_clav();
    test_voices(); test_patches(); test_extremes(); test_midi(); test_torture(); test_race();
    printf(fails ? "\nPHYSMOD ENGINE TESTS: %d FAILED\n" : "\nALL PHYSMOD ENGINE TESTS PASS\n", fails); return fails ? 1 : 0;
}
int g_on = 0, g_off = 0, g_cc = 0, g_pc = 0, g_ccLast = 0; uint8_t g_noteLast = 0;
void midi_note_on(uint8_t n, uint8_t) { g_on++; g_noteLast = n; } void midi_note_off(uint8_t) { g_off++; } void midi_pitch_bend(int16_t) {} void midi_cc(uint8_t, uint8_t v) { g_cc++; g_ccLast = v; }
void midi_program_change(uint8_t) { g_pc++; } void midi_realtime(uint8_t) {}
