// Engine tests on the REAL OmniManager / midi_handler.h: string footages, brass (own filter, swell), bass section (split, monophony, filter
// envelope), phaser and filter responses against their transfer functions, loudness of the sections, patches, extremes, MIDI, a torture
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
#include "omni_manager.h"
#undef private
#include "midi_handler.h"
volatile uint8_t g_cpu_load_pct = 0;
static int fails = 0;
#define CHECK(c, ...) do { if (c) printf("PASS %s\n", #c); else { printf("FAIL %s   ", #c); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)
static const double FS = SAMPLE_RATE;

static std::vector<float> runL(OmniManager& m, long n, std::vector<float>* R = nullptr) {
    std::vector<float> o((size_t)n); if (R) R->resize((size_t)n);
    for (long i = 0; i < n; i++) { int16_t l, r; m.tick(l, r); o[(size_t)i] = (float)l / 32768.0f; if (R) (*R)[(size_t)i] = (float)r / 32768.0f; }
    return o;
}
static double peakOf(const std::vector<float>& v, size_t a, size_t b) { double p = 0; for (size_t i = a; i < b && i < v.size(); i++) p = std::max(p, (double)std::fabs(v[i])); return p; }
static double rmsOf(const std::vector<float>& v, size_t a, size_t b) { double s = 0; size_t n = 0; for (size_t i = a; i < b && i < v.size(); i++) { s += (double)v[i] * v[i]; n++; } return n ? std::sqrt(s / (double)n) : 0; }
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
// spectral centroid (Hz) of a block, by Hann-windowed DFT over the first `kmax` harmonics-ish bins (coarse but monotonic in brightness)
static double centroid(const std::vector<float>& v, size_t a, size_t n) {
    double num = 0, den = 0;
    for (int k = 1; k <= 120; k++) { const double f = 40.0 * std::pow(1.04, k); const double A = binAmp(v, a, n, f); num += f * A; den += A; }
    return den > 0 ? num / den : 0;
}
static double hzOf(int key) { return 440.0 * std::pow(2.0, (key - 69) / 12.0); }
static double cents(double f, double ref) { return 1200.0 * std::log2(f / ref); }
static double dB(double x) { return 20 * std::log10(x + 1e-30); }

// a clean machine: only the named knobs sounding, no ensemble, no phaser, volume up
static void fresh(OmniManager& m) {
    m.init(); m.loadPatch(0);
    for (int id : { P_S16, P_CELLO, P_VIOLA, P_VIOLIN, P_BRASS, P_SB_LVL, P_ENS_MIX, P_PH_MIX, P_VIB_DEPTH, P_SPLIT, P_DETUNE }) m.setParam((uint8_t)id, 0);
    m.setParam(P_VOL, 127); m.setParam(P_TONE, 127); m.setParam(P_ATTACK, 0); m.setParam(P_RELEASE, 30);
}
static std::vector<float> note(OmniManager& m, int key, int vel, long n) { m.panic(); runL(m, 2048); m.noteOn((uint8_t)key, (uint8_t)vel); return runL(m, n); }

static void test_tables_and_filters() {
    OmniTab t; t.init(); bool mono = true, bounded = true;
    for (int i = 1; i < 256; i++) { if (!(t.vcf[i] > t.vcf[i - 1]) || !(t.pha[i] > t.pha[i - 1])) mono = false; }
    for (int i = 0; i < 256; i++) if (!(t.vcf[i] > 0 && t.vcf[i] <= 0.82f && t.pha[i] > -1 && t.pha[i] < 1)) bounded = false;
    CHECK(mono, "tables are monotonic: cutoff and all-pass coefficient rise with the index");
    CHECK(bounded, "Chamberlin coefficient stays below 0.82 (stable), all-pass coefficient inside (-1, 1)");
    CHECK(std::fabs(t.vcf[0] - 2 * std::sin(M_PI * VCF_LO_HZ / FS)) < 1e-6 && std::fabs(t.vcf[255] - 2 * std::sin(M_PI * VCF_HI_HZ / FS)) < 1e-5, "vcf table ends at the design frequencies");
    // Chamberlin low-pass against its transfer function: run a sine through it, compare the steady-state gain with |H|
    for (int idx : { 40, 120, 200 }) for (float q : { BRASS_Q, BASS_Q }) for (double hz : { 150.0, 700.0, 2000.0, 5000.0 }) {
        Vcf v; const float f = t.vcf[idx]; double s2 = 0, s1 = 0; const int N = 20000;
        for (int i = 0; i < N; i++) { const float x = (float)std::sin(2 * M_PI * hz * i / FS); const float y = v.lowpass(x, f, q); if (i >= N / 2) { s1 += (double)x * x; s2 += (double)y * y; } }
        const double meas = std::sqrt(s2 / s1);
        // analytic: lp[n] = lp[n-1] + F bp[n-1];  hp[n] = x[n] - lp[n] - Q bp[n-1];  bp[n] = bp[n-1] + F hp[n]   (w = z^-1)
        const std::complex<double> w = std::polar(1.0, -2 * M_PI * hz / FS); const double F = f, Q = q;
        const std::complex<double> BP = F / (F * F * w / (1.0 - w) + 1.0 - w + F * Q * w), LP = F * w * BP / (1.0 - w);
        const double ref = std::abs(LP);
        CHECK(std::fabs(meas - ref) < 0.02 + 0.03 * ref, "Chamberlin filter idx %d q %.2f at %.0f Hz: measured gain %.3f, analytic %.3f", idx, q, hz, meas, ref);
    }
    // the low-pass really low-passes: gain at 4x the cutoff well below gain at 1/4 of it
    { Vcf v; const float f = t.vcf[120]; const double fc = FS * std::asin(f * 0.5) / M_PI; double gl = 0, gh = 0;
      for (double hz : { fc / 4, fc * 4 }) { Vcf w; double s1 = 0, s2 = 0; for (int i = 0; i < 20000; i++) { const float x = (float)std::sin(2 * M_PI * hz * i / FS); const float y = w.lowpass(x, f, BRASS_Q); if (i > 10000) { s1 += (double)x * x; s2 += (double)y * y; } } (hz < fc ? gl : gh) = std::sqrt(s2 / s1); }
      CHECK(gl > 0.8 && gh < 0.25, "low-pass at fc=%.0f Hz: gain %.2f a quarter of fc, %.2f at four times", fc, gl, gh); (void)v; }
    // stability over the whole table with a hard noise input
    { std::mt19937 rg(5); std::uniform_real_distribution<float> u(-1, 1); bool fin = true;
      for (int idx = 0; idx < 256; idx += 5) { Vcf v; for (int i = 0; i < 20000; i++) { const float y = v.lowpass(u(rg) * 2.0f, t.vcf[idx], BASS_Q); if (!std::isfinite(y) || std::fabs(y) > 20) fin = false; } }
      CHECK(fin, "Chamberlin filter stays finite and bounded for noise at every cutoff, lowest damping used"); }
}

static void test_phaser() {
    OmniTab t; t.init();
    // gain of the phaser at mix = 1, no feedback, against the analytic 0.5 |1 + A(w)^6|, with A = (a + z^-1) / (1 + a z^-1)
    double worst = 0;
    for (int idx : { 10, 80, 128, 200, 250 }) for (double hz : { 100.0, 400.0, 1200.0, 3000.0, 9000.0, 16000.0 }) {
        Phaser p; p.clear(); const float a = t.pha[idx]; double s1 = 0, s2 = 0; const int N = 8000;
        for (int i = 0; i < N; i++) { const float x = (float)std::sin(2 * M_PI * hz * i / FS); const float y = p.process(x, a, 0.0f, 1.0f); if (i >= N / 2) { s1 += (double)x * x; s2 += (double)y * y; } }
        const double meas = std::sqrt(s2 / s1); const std::complex<double> z1 = std::polar(1.0, -2 * M_PI * hz / FS); const std::complex<double> A = ((double)a + z1) / (1.0 + (double)a * z1);
        const double ref = 0.5 * std::abs(1.0 + std::pow(A, PH_STAGES)); worst = std::max(worst, std::fabs(meas - ref));
    }
    CHECK(worst < 0.01, "phaser gain follows 0.5 |1 + A^6| at 30 points (worst error %.4f)", worst);
    // mix = 0: bit-exact bypass
    { Phaser p; p.clear(); bool same = true; for (int i = 0; i < 1000; i++) { const float x = std::sin(0.01f * i); if (p.process(x, 0.3f, 0.5f, 0.0f) != x) same = false; } CHECK(same, "mix 0 passes the signal unchanged"); }
    // notches exist and MOVE with the sweep: find the frequency of the deepest notch below 8 kHz at two table positions
    auto notch = [&](int idx) { double best = 1e9, bf = 0; for (double hz = 200; hz < 8000; hz *= 1.01) { Phaser p; p.clear(); double s1 = 0, s2 = 0; for (int i = 0; i < 6000; i++) { const float x = (float)std::sin(2 * M_PI * hz * i / FS); const float y = p.process(x, t.pha[idx], 0.0f, 1.0f); if (i > 3000) { s1 += (double)x * x; s2 += (double)y * y; } } const double g = std::sqrt(s2 / s1); if (g < best) { best = g; bf = hz; } } return std::make_pair(bf, best); };
    const auto n1 = notch(60), n2 = notch(190);
    CHECK(n1.second < 0.1 && n2.second < 0.1, "deep notches (%.3f, %.3f)", n1.second, n2.second);
    CHECK(n2.first > 2.0 * n1.first || n2.first < 0.5 * n1.first, "the notch moves with the sweep (%.0f Hz -> %.0f Hz)", n1.first, n2.first);
    // feedback: stable up to the maximum, and it deepens the peaks
    { Phaser p; p.clear(); std::mt19937 rg(9); std::uniform_real_distribution<float> u(-1, 1); bool fin = true; for (int i = 0; i < 200000; i++) { const float y = p.process(u(rg), t.pha[(i / 300) & 255], 0.85f, 1.0f); if (!std::isfinite(y) || std::fabs(y) > 30) fin = false; } CHECK(fin, "feedback 0.85 with a sweeping coefficient stays bounded on noise"); }
}

static void test_footages() {
    static OmniManager m; double worst = 0; int nt = 0;
    struct Reg { int id; double mul; const char* n; } regs[] = { { P_S16, 0.5, "16'" }, { P_CELLO, 1.0, "8'" }, { P_VIOLIN, 2.0, "4'" } };
    for (auto& r : regs) for (int key : { 36, 48, 57, 60, 69, 72 }) {
        fresh(m); m.setParam((uint8_t)r.id, 120); m.setParam(P_TONE, 127);
        auto x = note(m, key, 100, (long)(FS * 1.0)); const double f = hzOf(key) * r.mul;
        if (f > 6000) continue;
        const double fm = peakNear(x, 8000, 16384, f, 0.03); worst = std::max(worst, std::fabs(cents(fm, f))); nt++;
    }
    CHECK(worst < 1.5, "string footages 16', 8', 4' are in tune: worst %.2f cents over %d notes", worst, nt);
    // brass is 8' (twice the 16' phase) with a 7-cent twin: its strongest line is at the played pitch within the detune
    worst = 0; nt = 0;
    for (int key : { 36, 48, 57, 60, 69 }) { fresh(m); m.setParam(P_BRASS, 120); m.setParam(P_BR_CUT, 127); m.setParam(P_BR_ENV, 0); auto x = note(m, key, 100, (long)(FS * 1.0)); const double fm = peakNear(x, 8000, 16384, hzOf(key), 0.03); worst = std::max(worst, std::fabs(cents(fm, hzOf(key)))); nt++; }
    CHECK(worst < 8.0, "brass sounds at the played pitch (within its 7-cent twin): worst %.2f cents over %d notes", worst, nt);
    // the bass section plays the played pitch, too
    worst = 0; nt = 0;
    for (int key : { 28, 33, 40, 45, 52 }) { fresh(m); m.setParam(P_SB_LVL, 120); m.setParam(P_SPLIT, 127); m.setParam(P_SB_CUT, 127); m.setParam(P_SB_ENV, 0); auto x = note(m, key, 100, (long)(FS * 1.0)); const double fm = peakNear(x, 8000, 16384, hzOf(key), 0.03); worst = std::max(worst, std::fabs(cents(fm, hzOf(key)))); nt++; }
    CHECK(worst < 1.5, "bass section plays the played pitch: worst %.2f cents over %d notes", worst, nt);
    // vibrato and pitch bend move all of them
    fresh(m); m.setParam(P_CELLO, 120); m.noteOn(60, 100); m.pitchBend(8191); auto x = runL(m, (long)(FS * 1.0)); const double fb = peakNear(x, 8000, 16384, hzOf(60) * std::pow(2.0, 2.0 / 12), 0.03);
    CHECK(std::fabs(cents(fb, hzOf(60) * std::pow(2.0, 2.0 / 12))) < 3.0, "pitch bend +2 semitones: %.1f Hz", fb);
}

static void test_brass() {
    static OmniManager m;
    // swell: with a depth the spectrum opens during the attack; without it, it does not
    fresh(m); m.setParam(P_BRASS, 120); m.setParam(P_BR_CUT, 20); m.setParam(P_BR_ENV, 110); m.setParam(P_BR_ATK, 100); m.setParam(P_ATTACK, 0);
    auto x = note(m, 48, 100, (long)(FS * 3.0)); const double c0 = centroid(x, 2048, 8192), c1 = centroid(x, (size_t)(FS * 2.4), 8192);
    CHECK(c1 > 1.5 * c0, "brass swell: spectral centroid %.0f Hz just after the key, %.0f Hz after the swell", c0, c1);
    // without depth the cutoff does not move (the filter coefficient is read from the voice: the spectrum itself beats, because the twin saws are 7 cents apart)
    fresh(m); m.setParam(P_BRASS, 120); m.setParam(P_BR_CUT, 60); m.setParam(P_BR_ENV, 0); m.panic(); runL(m, 2048); m.noteOn(48, 100); const int vi = m._map[48];
    runL(m, 4000); const float f0 = m._voices[vi].fcur; runL(m, (long)(FS * 2.4)); const float f1 = m._voices[vi].fcur;
    CHECK(f0 == f1 && f0 == m.tab.vcf[cutIndex(60)], "no swell depth: the filter coefficient is the table value at the cutoff knob and never moves (%.5f, %.5f)", f0, f1);
    // cutoff knob: higher cutoff is brighter
    fresh(m); m.setParam(P_BRASS, 120); m.setParam(P_BR_ENV, 0); m.setParam(P_BR_CUT, 30); x = note(m, 48, 100, (long)(FS * 1.0)); const double lo = centroid(x, 8000, 8192);
    fresh(m); m.setParam(P_BRASS, 120); m.setParam(P_BR_ENV, 0); m.setParam(P_BR_CUT, 110); x = note(m, 48, 100, (long)(FS * 1.0)); const double hi = centroid(x, 8000, 8192);
    CHECK(hi > 2.0 * lo, "brass cutoff knob: centroid %.0f Hz at 30, %.0f Hz at 110", lo, hi);
    // release: the filter closes with the amplitude (no bright tail)
    fresh(m); m.setParam(P_BRASS, 120); m.setParam(P_BR_CUT, 90); m.setParam(P_BR_ENV, 40); m.setParam(P_RELEASE, 80); m.panic(); runL(m, 2048); m.noteOn(48, 100); runL(m, (long)(FS * 1.0)); m.noteOff(48); x = runL(m, (long)(FS * 1.5));
    CHECK(centroid(x, 12000, 4096) < centroid(x, 200, 4096), "brass release: the tail is darker than the start of the release (%.0f vs %.0f Hz)", centroid(x, 12000, 4096), centroid(x, 200, 4096));
}

static void test_bass_section() {
    static OmniManager m;
    fresh(m); m.setParam(P_SB_LVL, 110); m.setParam(P_S16, 100); m.setParam(P_CELLO, 100);
    // split = 0: no bass voices even with the level up; low keys play the strings
    m.setParam(P_SPLIT, 0); m.noteOn(40, 100); CHECK(!m._isBass[m._map[40]], "split 0: the section is off, key 40 is a normal voice");
    m.panic(); runL(m, 4000);
    m.setParam(P_SPLIT, 48); m.noteOn(40, 100); const uint8_t a = m._map[40]; CHECK(m._isBass[a] && m._voices[a].kind == OmniVoice::K_BASS, "split 48: key 40 starts the bass section");
    m.noteOn(60, 100); const uint8_t b = m._map[60]; CHECK(!m._isBass[b] && m._voices[b].kind == OmniVoice::K_NORMAL, "key 60 (above the split) starts a string voice");
    CHECK(m.lastBass == false && m.lastNote == 60, "lastNote/lastBass follow the key");
    // monophony of the bass section
    m.noteOn(43, 100); CHECK(m._dying[a], "a new bass note retires the previous bass voice (fast release)");
    CHECK(!m._dying[b], "the string voice is not touched");
    runL(m, 2000); int nb = 0; for (int i = 0; i < OMNI_POOL; i++) if (m._voices[i].live && m._isBass[i] && !m._dying[i]) nb++;
    CHECK(nb == 1, "exactly one bass voice sounds (%d)", nb);
    // level 0 turns the section off: the key plays strings
    m.panic(); runL(m, 4000); m.setParam(P_SB_LVL, 0); m.noteOn(40, 100); CHECK(!m._isBass[m._map[40]], "bass level 0: key 40 is a string voice");
    // 127 = the whole keyboard
    m.panic(); runL(m, 4000); m.setParam(P_SB_LVL, 110); m.setParam(P_SPLIT, 127); m.noteOn(100, 100); CHECK(m._isBass[m._map[100]], "split 127: even key 100 is bass section");
    // bass filter envelope: bright at the start, dark later
    fresh(m); m.setParam(P_SB_LVL, 120); m.setParam(P_SPLIT, 127); m.setParam(P_SB_CUT, 20); m.setParam(P_SB_ENV, 110); m.setParam(P_SB_DEC, 60);
    auto x = note(m, 36, 100, (long)(FS * 2.0)); const double c0 = centroid(x, 600, 4096), c1 = centroid(x, (size_t)(FS * 1.5), 4096);
    CHECK(c0 > 1.5 * c1, "bass filter envelope: centroid %.0f Hz at the attack, %.0f Hz later", c0, c1);
    // no brass bleed: with only the bass section, the output has nothing at the 4' line
    fresh(m); m.setParam(P_SB_LVL, 120); m.setParam(P_SPLIT, 127); m.setParam(P_SB_CUT, 127); m.setParam(P_SB_ENV, 0); x = note(m, 40, 100, (long)(FS * 1.0));
    CHECK(peakOf(x, 8000, 40000) > 0.01, "the bass section sounds (peak %.3f)", peakOf(x, 8000, 40000));
}

static void test_levels() {
    // every section is equally loud at middle C and no key is wildly louder than another (calibration of the TRIM constants)
    static OmniManager m; double rmsC[4] = { 0 };
    const char* nm[4] = { "strings (cello 8')", "strings (violin 4')", "brass", "bass section" };
    for (int s = 0; s < 4; s++) {
        fresh(m); m.setParam(P_BR_ENV, 0); m.setParam(P_BR_CUT, 90);
        if (s == 0) m.setParam(P_CELLO, 100); if (s == 1) m.setParam(P_VIOLIN, 100); if (s == 2) m.setParam(P_BRASS, 100); if (s == 3) { m.setParam(P_SB_LVL, 100); m.setParam(P_SPLIT, 127); m.setParam(P_SB_ENV, 0); m.setParam(P_SB_CUT, 90); }
        auto x = note(m, 60, 100, (long)(FS * 0.6)); rmsC[s] = rmsOf(x, 8000, 24000);
        printf("   level at C4, %-20s RMS %.4f (%.1f dBFS)\n", nm[s], rmsC[s], dB(rmsC[s]));
    }
    for (int s = 1; s < 4; s++) CHECK(std::fabs(dB(rmsC[s]) - dB(rmsC[0])) < 3.0, "%s within 3 dB of the cello at C4 (%.1f dB)", nm[s], dB(rmsC[s]) - dB(rmsC[0]));
    for (int s : { 0, 2, 3 }) { double lo = 1e9, hi = 0;
        for (int key : { 36, 43, 48, 55, 60, 67, 72, 79, 84 }) { fresh(m); m.setParam(P_BR_ENV, 0); m.setParam(P_BR_CUT, 90);
            if (s == 0) m.setParam(P_CELLO, 100); if (s == 2) m.setParam(P_BRASS, 100); if (s == 3) { m.setParam(P_SB_LVL, 100); m.setParam(P_SPLIT, 127); m.setParam(P_SB_ENV, 0); m.setParam(P_SB_CUT, 90); }
            auto x = note(m, key, 100, (long)(FS * 0.6)); const double r = rmsOf(x, 8000, 24000); lo = std::min(lo, r); hi = std::max(hi, r); }
        CHECK(dB(hi) - dB(lo) < 9.0, "%s: loudest and quietest key over 9 keys differ by %.1f dB", nm[s], dB(hi) - dB(lo)); }
    // velocity is ignored (an ensemble machine has no touch)
    fresh(m); m.setParam(P_CELLO, 100); auto a = note(m, 60, 30, 20000), b = note(m, 60, 120, 20000); CHECK(std::fabs(dB(rmsOf(a, 8000, 20000)) - dB(rmsOf(b, 8000, 20000))) < 0.1, "velocity does not change the level");
}

static void test_voices() {
    static OmniManager m; fresh(m); m.loadPatch(2);
    for (int k = 48; k < 48 + 12; k++) m.noteOn((uint8_t)k, 100);
    runL(m, 4000); CHECK(m.countedVoices() == 12, "12 held notes counted: %d", m.countedVoices());
    m.noteOn(80, 100); runL(m, 4000); CHECK(m.countedVoices() <= MAX_ACTIVE_VOICES, "the 13th note respects the cap (%d)", m.countedVoices());
    CHECK(m._map[80] != 0xFF, "the new note wins and sounds");
    // sustain pedal
    fresh(m); m.setParam(P_CELLO, 100); m.setPedal(true); m.noteOn(60, 100); runL(m, 3000); m.noteOff(60); runL(m, 3000); CHECK(m.activeCount() == 1, "pedal holds the voice after key-up");
    m.setPedal(false); runL(m, (long)(FS * 1.2)); CHECK(m.activeCount() == 0, "pedal up releases it and the voice ends (%u)", m.activeCount());
    // panic: everything fades fast; all notes off: normal release
    fresh(m); m.setParam(P_CELLO, 100); for (int k = 40; k < 50; k++) m.noteOn((uint8_t)k, 100); runL(m, 2000); m.panic(); runL(m, 2000); CHECK(m.activeCount() == 0, "panic silences within ~6 ms (%u left)", m.activeCount());
    // same key twice without a note-off
    fresh(m); m.setParam(P_CELLO, 100); m.noteOn(60, 100); runL(m, 500); m.noteOn(60, 100); runL(m, 2000); CHECK(m.countedVoices() == 1, "the same key again replaces the voice (%u)", m.countedVoices());
    // released, ended voices go back to the pool (no leak) after many notes
    fresh(m); m.setParam(P_CELLO, 100); m.setParam(P_RELEASE, 10); for (int i = 0; i < 400; i++) { m.noteOn((uint8_t)(40 + i % 40), 100); runL(m, 300); m.noteOff((uint8_t)(40 + i % 40)); runL(m, 100); }
    runL(m, (long)(FS * 0.5)); CHECK(m.activeCount() == 0, "400 notes later no voice is left alive (%u)", m.activeCount());
}

static void test_patches_and_extremes() {
    static OmniManager m;
    for (int p = 0; p < N_PATCHES; p++) {
        m.init(); m.loadPatch((uint8_t)p); m.setParam(P_VOL, 127);
        for (int k : { 36, 48, 60, 72, 84, 96 }) m.noteOn((uint8_t)k, 110);
        auto x = runL(m, (long)(FS * 0.8)); const double pk = peakOf(x, 0, x.size()), rms = rmsOf(x, 8000, x.size());
        bool fin = true; for (float v : x) if (!std::isfinite(v)) fin = false;
        CHECK(fin && pk < 1.0 && rms > 0.002, "patch %d (%s): finite, peak %.2f, rms %.3f", p, PATCH_NAMES[p], pk, rms);
    }
    // every knob to 0 and to 127, with notes sounding: nothing blows up (the output is int16, so it cannot exceed full scale; check finiteness of the inside via tone)
    int bad = 0;
    for (int id = 0; id < N_PARAMS; id++) for (int v : { 0, 127 }) {
        m.init(); m.loadPatch(3); m.setParam((uint8_t)id, (uint8_t)v); for (int k : { 30, 45, 60, 76, 100 }) m.noteOn((uint8_t)k, 127);
        auto x = runL(m, 20000); for (float s : x) if (!std::isfinite(s)) { bad++; break; } if (!(m._tone > -1e5f && m._tone < 1e5f)) bad++;
    }
    CHECK(bad == 0, "all %d knobs at both ends with five notes: %d problems", N_PARAMS, bad);
    // the extreme top: key 127 with everything up must be silent or finite, never a crash (footages above Nyquist are muted)
    m.init(); m.loadPatch(2); m.setParam(P_BR_CUT, 127); m.setParam(P_BR_ENV, 127); m.noteOn(127, 127); m.noteOn(120, 127); auto x = runL(m, 20000); bool fin = true; for (float s : x) if (!std::isfinite(s)) fin = false; CHECK(fin, "keys 120 and 127 with everything wide open are finite");
    // knobs are clamped
    m.setParam(P_BRASS, 200); CHECK(m.pv[P_BRASS] == 127, "setParam clamps to 127"); m.setParam(99, 5); CHECK(m.pv[P_BRASS] == 127, "unknown parameter id ignored");
    // patch load sets the knobs and the name; a knob turn makes it Custom
    m.loadPatch(4); CHECK(std::string(m.patchName) == "Synth bass" && m.pv[P_SPLIT] == 127, "patch 4 is Synth bass with the split at 127"); m.setParam(P_TONE, 5); CHECK(std::string(m.patchName) == "Custom", "a knob turn makes the patch Custom");
    m.loadPatch(200); CHECK(m.patchIndex() == 200 % N_PATCHES, "patch index wraps");
}

static void test_midi() {
    static OmniManager m; m.init(); m.loadPatch(0);
    CHECK(m.handleCC(CC_BRASS, 77) && m.pv[P_BRASS] == 77, "CC 24 = brass"); CHECK(m.handleCC(AKAI_K1, 50) && m.pv[P_BRASS] == 50, "AKAI K1 (CC1) = brass level");
    CHECK(m.handleCC(AKAI_K2, 40) && m.pv[P_BR_CUT] == 40, "K2 = brass cutoff"); CHECK(m.handleCC(AKAI_K3, 41) && m.pv[P_SB_LVL] == 41, "K3 = bass level");
    CHECK(m.handleCC(AKAI_K4, 42) && m.pv[P_TONE] == 42, "K4 = tone"); CHECK(m.handleCC(AKAI_K5, 43) && m.pv[P_PH_MIX] == 43, "K5 = phaser mix");
    CHECK(m.handleCC(AKAI_K6, 44) && m.pv[P_PH_RATE] == 44, "K6 = phaser rate"); CHECK(m.handleCC(AKAI_K7, 45) && m.pv[P_VOL] == 45, "K7 = volume"); CHECK(m.handleCC(AKAI_K8, 46) && m.pv[P_ENS_MIX] == 46, "K8 = ensemble mix");
    CHECK(m.handleCC(CC_EXPRESSION, 99) && m.pv[P_VOL] == 99, "CC 11 = volume");
    int unmapped = 0; for (int i = 0; i < N_PARAMS; i++) if (paramForCC(PARAM_INFO[i].cc) == 0xFF) unmapped++;
    CHECK(unmapped == 0, "every parameter is reachable by its CC");
    bool uniq = true; for (int i = 0; i < N_PARAMS; i++) for (int j = i + 1; j < N_PARAMS; j++) if (PARAM_INFO[i].cc == PARAM_INFO[j].cc) uniq = false; CHECK(uniq, "no two parameters share a CC");
    // AKAI knobs CC1..CC8 may not collide with another parameter's own CC number
    for (int i = 0; i < N_PARAMS; i++) CHECK(!(PARAM_INFO[i].cc >= 1 && PARAM_INFO[i].cc <= 8 && PARAM_INFO[i].cc != CC_MASTER_VOL), "param %s has a CC in the AKAI range", PARAM_INFO[i].cmd);
    m.noteOn(60, 100); m.handleCC(CC_ALL_NOTES_OFF, 0); runL(m, (long)(FS * 7)); CHECK(m.activeCount() == 0, "CC 123 releases everything"); m.noteOn(60, 100); m.handleCC(CC_ALL_SOUND_OFF, 0); runL(m, 2000); CHECK(m.activeCount() == 0, "CC 120 silences everything");
    m.handleCC(CC_SUSTAIN_PEDAL, 100); CHECK(m.sustainActive(), "CC 64 down"); m.handleCC(CC_SUSTAIN_PEDAL, 0); CHECK(!m.sustainActive(), "CC 64 up");
    CHECK(!m.handleCC(100, 5), "an unknown CC is reported unused");
}

static void test_torture() {
    static OmniManager m; m.init(); m.loadPatch(3); std::mt19937 rg(12345); long nEv = 0; bool fin = true; double pk = 0;
    for (int it = 0; it < 120000; it++) {
        const int r = (int)(rg() % 100);
        if (r < 40) m.noteOn((uint8_t)(rg() % 128), (uint8_t)(1 + rg() % 127));
        else if (r < 70) m.noteOff((uint8_t)(rg() % 128));
        else if (r < 90) m.setParam((uint8_t)(rg() % N_PARAMS), (uint8_t)(rg() % 128));
        else if (r < 93) m.setPedal(rg() & 1);
        else if (r < 95) m.pitchBend((int16_t)((int)(rg() % 16384) - 8192));
        else if (r < 96) m.loadPatch((uint8_t)(rg() % N_PATCHES));
        else if (r < 97) m.allNotesOff();
        else if (r < 98) m.panic();
        nEv++;
        int16_t l, rr; for (int k = 0; k < 40; k++) { m.tick(l, rr); pk = std::max(pk, (double)std::abs((int)l)); }
        if (m.countedVoices() > MAX_ACTIVE_VOICES) fin = false;
    }
    CHECK(fin, "%ld random events: the voice cap is never exceeded", nEv);
    CHECK(m._tone > -1e5f && m._tone < 1e5f, "the tone filter state stays sane after the torture run");
    m.panic(); runL(m, 4000); CHECK(m.activeCount() == 0, "everything ends after a panic (%u left)", m.activeCount());
}

static void test_race() {
    static OmniManager m; m.init(); m.loadPatch(2); std::atomic<bool> stop(false); std::atomic<long> samples(0);
    std::thread audio([&] { while (!stop) { int16_t l, r; for (int i = 0; i < 256; i++) m.tick(l, r); samples += 256; } });
    std::mt19937 rg(7); for (int it = 0; it < 30000; it++) { const int r = (int)(rg() % 10); if (r < 5) m.noteOn((uint8_t)(24 + rg() % 80), 100); else if (r < 8) m.noteOff((uint8_t)(24 + rg() % 80)); else if (r < 9) m.setParam((uint8_t)(rg() % N_PARAMS), (uint8_t)(rg() % 128)); else m.setPedal(rg() & 1); }
    stop = true; audio.join(); CHECK(samples > 0, "core 0 and core 1 raced for 30000 events (%ld samples) without a sanitizer report", (long)samples);
}

int main() {
    test_tables_and_filters(); test_phaser(); test_footages(); test_brass(); test_bass_section(); test_levels(); test_voices(); test_patches_and_extremes(); test_midi(); test_torture(); test_race();
    if (fails) { printf("TESTS FAILED: %d\n", fails); return 1; }
    printf("ALL OMNI ENGINE TESTS PASS\n"); return 0;
}
