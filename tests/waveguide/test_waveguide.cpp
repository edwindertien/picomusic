// Waveguide engine tests on the REAL WaveguideManager (ASan + UBSan + float-cast-overflow): loss and tuning filters, pitch of both models, decay,
// pick position and hardness, dampers, the bow (attack, release, pressure, noise, stability), body, levels, polyphony, MIDI, torture, race.
#include <Arduino.h>
#include <thread>
#include <atomic>
#include <chrono>
#include <vector>
#include <random>
#include <cmath>
#include <complex>
#define private public
#include "waveguide_manager.h"
#undef private
volatile uint8_t g_cpu_load_pct = 0;
static int fails = 0;
#define CHECK(c, ...) do { if (c) printf("PASS %s\n", #c); else { printf("FAIL %s   ", #c); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)
typedef std::vector<float> V;
static const int FS = SAMPLE_RATE;
static double f0Of(int key) { return 440.0 * std::pow(2.0, (key - 69) / 12.0); }
static V render(WaveguideManager& m, double sec) { const long n = (long)(sec * FS); V x(n); for (long i = 0; i < n; i++) { int16_t l, r; m.tick(l, r); x[i] = l / 32768.0f; } return x; }
static void quiet(WaveguideManager& m, int patch) { m.init(); m.setPatch((uint8_t)patch); m.setParam(P_VOL, 127); m.setParam(P_BODY, 0); m.setParam(P_REV, 0); m.setParam(P_CHOR, 0); m.setParam(P_TREM, 64); }
static double rms(const V& x, double a, double b) { long i0 = (long)(a * FS), i1 = std::min<long>((long)(b * FS), x.size()); double s = 0; for (long i = i0; i < i1; i++) s += (double)x[i] * x[i]; return i1 > i0 ? std::sqrt(s / (i1 - i0)) : 0; }
static double peakOf(const V& x) { double p = 0; for (float v : x) p = std::max(p, (double)std::fabs(v)); return p; }
static double goertzel(const V& x, long i0, long n, double f) { double w = 2 * M_PI * f / FS, c = 2 * std::cos(w), s1 = 0, s2 = 0; for (long i = i0; i < i0 + n; i++) { const double hw = 0.5 - 0.5 * std::cos(2 * M_PI * (i - i0) / n); const double s = x[i] * hw + c * s1 - s2; s2 = s1; s1 = s; } return std::sqrt(s1 * s1 + s2 * s2 - c * s1 * s2) / n * 4; }
static double pitchOf(const V& x, long i0, long n, double f0) {
    const int T = (int)(FS / f0 + 0.5), lo = std::max(2, T - T / 8 - 1), hi = T + T / 8 + 1; double best = -1e30; int bi = lo; std::vector<double> c(hi + 2);
    for (int lag = lo; lag <= hi; lag++) { double s = 0; for (long i = i0; i + lag < i0 + n; i++) s += (double)x[i] * x[i + lag]; c[lag] = s; if (s > best) { best = s; bi = lag; } }
    const double a = c[bi - 1], b = c[bi], d = c[bi + 1], den = a - 2 * b + d, off = den != 0 ? 0.5 * (a - d) / den : 0; return FS / (bi + off);
}
static double cents(double f, double f0) { return 1200 * std::log2(f / f0); }
static double hfRatio(const V& x, double a, double b) { long i0 = (long)(a * FS), i1 = (long)(b * FS); double d = 0, s = 0; for (long i = i0 + 1; i < i1; i++) { d += (double)(x[i] - x[i - 1]) * (x[i] - x[i - 1]); s += (double)x[i] * x[i]; } return s > 0 ? std::sqrt(d / s) : 0; }
static bool finite(const V& x) { for (float v : x) if (!std::isfinite(v)) return false; return true; }

static void test_tables() {
    for (int i = 0; i < N_PARAMS; i++) { const uint8_t id = paramForCC(PARAM_INFO[i].cc); CHECK(id == i || (PARAM_INFO[i].cc == 73 && id == P_HARD), "CC %d maps to parameter %d (got %d)", PARAM_INFO[i].cc, i, id); }
    CHECK(paramForCC(1) == P_HARD && paramForCC(8) == P_REV && paramForCC(7) == P_VOL && paramForCC(99) == 0xFF, "AKAI remap: K1 = hard / pressure (the mod wheel), K8 = reverb; unknown CC rejected");
    bool ok = true; for (int i = 0; i < N_PRESETS; i++) { ok &= PRESETS[i].model < N_MODELS; for (int k = 0; k < 7; k++) ok &= PRESETS[i].v[k] <= 127; ok &= PRESETS[i].name[0] != 0; }
    CHECK(ok, "all %d patches valid", N_PRESETS);
    int nb = 0, np = 0; for (int i = 0; i < N_PRESETS; i++) (PRESETS[i].model == M_BOW ? nb : np)++;
    CHECK(nb >= 4 && np >= 4, "%d plucked and %d bowed patches", np, nb);
    // the loss filter: magnitude and phase delay of the one-pole against brute force
    const double a = 0.37, w = 0.4; const PmTrig g = pmTrig((float)w);
    std::complex<double> H = (1 - a) / (1.0 - a * std::exp(std::complex<double>(0, -w)));
    CHECK(std::fabs(std::abs(H) - pmLowpassMag((float)a, g)) < 1e-5, "one-pole magnitude formula");
    CHECK(std::fabs(-std::arg(H) / w - pmLowpassDelay((float)a, g)) < 1e-4, "one-pole phase delay formula");
    // the tuning all-pass gives the wanted fractional delay
    double worst = 0; for (double f : { 41.0, 200.0, 1000.0, 2600.0, 4000.0 }) for (double fr : { 0.5, 0.8, 1.0, 1.3, 1.49 }) {
        const PmTrig gg = pmTrig((float)(2 * M_PI * f / FS)); const double aa = pmTuningCoef((float)fr, gg), ww = 2 * M_PI * f / FS;
        std::complex<double> z = std::exp(std::complex<double>(0, -ww)), Hz = (aa + z) / (1.0 + aa * z); worst = std::max(worst, std::fabs(-std::arg(Hz) / ww - fr)); }
    CHECK(worst < 2e-3, "tuning all-pass delay within 0.002 sample (worst %.5f)", worst);
    // the loss fit: T60 at the fundamental and at 4 kHz as asked
    double wt = 0; for (double f0 : { 82.0, 262.0, 880.0 }) for (double T60 : { 0.5, 3.0, 12.0 }) for (double tone : { 10.0, 64.0, 120.0 }) {
        const PmTrig g0 = pmTrig((float)(2 * M_PI * f0 / FS)); float aa, G, L0; WaveguideManager::_loss((float)f0, (float)T60, (float)tone, aa, G, L0, g0);
        const double per = G * pmLowpassMag(aa, g0), Tm = -3.0 / (f0 * std::log10(per)); wt = std::max(wt, std::fabs(std::log(Tm / T60))); CHECK(G < 1.0f && G > 0.0f && aa >= 0 && aa < 1, "loop stable"); }
    CHECK(wt < 0.02, "fundamental decay time as designed (worst %.1f %%)", wt * 100);
}

static void test_pitch() {
    static WaveguideManager m; double wp = 0, wb = 0;
    for (int p = 0; p < N_PRESETS; p++) for (int key = KEY_LO; key <= 100; key += 6) {
        quiet(m, p); m.noteOn((uint8_t)key, 100); V x = render(m, 1.2); const double f0 = f0Of(key);
        const double err = std::fabs(cents(pitchOf(x, FS / 3, 8192, f0), f0));
        if (PRESETS[p].model == M_PLUCK) { if (rms(x, 0.3, 0.7) > 1e-3) wp = std::max(wp, err); } else if (key <= 82) wb = std::max(wb, err);
    }
    CHECK(wp < 2.0, "plucked strings in tune on every key (worst %.2f cents)", wp);
    CHECK(wb < 6.0, "bowed strings in tune from E1 to E5 (worst %.2f cents: the friction pulls the pitch a little, more at high pitch)", wb);
    double hi = 0; for (int key = 88; key <= 100; key += 6) { quiet(m, 5); m.noteOn((uint8_t)key, 100); V x = render(m, 1.2); hi = std::max(hi, std::fabs(cents(pitchOf(x, FS / 3, 4096, f0Of(key)), f0Of(key)))); }
    printf("bowed notes above E6 (keys 88, 94, 100): worst %.1f cents off (friction pulls the pitch; stated as a limitation)\n", hi);
    CHECK(hi < 20.0, "even the top bowed notes within 20 cents");
}

static void test_pluck() {
    static WaveguideManager m;
    // decay knob: longer
    double r[3]; int dk[3] = { 20, 64, 110 };
    for (int i = 0; i < 3; i++) { quiet(m, 0); m.setParam(P_DECAY, (uint8_t)dk[i]); m.noteOn(52, 100); V x = render(m, 4.0); r[i] = rms(x, 2.0, 3.0) / (rms(x, 0.1, 0.4) + 1e-12); }
    CHECK(r[0] < r[1] && r[1] < r[2], "DECAY: later/earlier level %.4f < %.4f < %.4f", r[0], r[1], r[2]);
    { quiet(m, 0); m.noteOn(52, 100); V x = render(m, 6.0); const double T60 = m.infoT60 / 10.0, drop = 20 * std::log10(rms(x, 0.5, 0.6) / rms(x, 3.5, 3.6));
      printf("T60 designed %.1f s; level drop between 0.5 and 3.5 s: %.1f dB (-> T60 %.1f s)\n", T60, drop, 60.0 * 3.0 / drop);
      CHECK(60.0 * 3.0 / drop > 0.5 * T60 && 60.0 * 3.0 / drop < 1.2 * T60, "measured decay is about the designed T60 (the highs die first, so the whole is a little shorter)"); }
    // pick position: with the pick at 1/4 of the string the 4th partial is missing
    double h4[2];
    for (int k = 0; k < 2; k++) {
        quiet(m, 0); m.setParam(P_POS, k ? 87 : 20); m.setParam(P_HARD, 100); m.setParam(P_ATTACK, 0); m.noteOn(40, 110); V x = render(m, 1.0); const double f0 = f0Of(40);
        h4[k] = goertzel(x, FS / 10, 16384, 4 * f0) / goertzel(x, FS / 10, 16384, f0); printf("pos %d: beta %d %%, h4/h1 = %.3f\n", k ? 87 : 20, m.infoStr, h4[k]); }
    CHECK(h4[1] < 0.05 * h4[0], "the pick at a quarter of the string kills the 4th partial (%.3f vs %.3f: more than 26 dB down)", h4[1], h4[0]);
    // hardness: brighter
    double hf[2]; for (int k = 0; k < 2; k++) { quiet(m, 0); m.setParam(P_HARD, k ? 120 : 5); m.noteOn(52, 100); V x = render(m, 0.4); hf[k] = hfRatio(x, 0.02, 0.2); }
    CHECK(hf[1] > 1.5 * hf[0], "harder pick is brighter (%.3f vs %.3f)", hf[1], hf[0]);
    // tone: brighter
    for (int k = 0; k < 2; k++) { quiet(m, 0); m.setParam(P_TONE, k ? 120 : 5); m.noteOn(52, 100); V x = render(m, 0.6); hf[k] = hfRatio(x, 0.3, 0.5); }
    CHECK(hf[1] > 1.5 * hf[0], "TONE: bright string rings brighter (%.3f vs %.3f)", hf[1], hf[0]);
    // velocity
    double lv[3]; int vv[3] = { 20, 64, 127 }; for (int k = 0; k < 3; k++) { quiet(m, 1); m.noteOn(52, (uint8_t)vv[k]); V x = render(m, 0.4); lv[k] = rms(x, 0, 0.3); }
    CHECK(lv[0] < lv[1] && lv[1] < lv[2] && lv[0] < 0.4 * lv[2], "velocity: %.4f < %.4f < %.4f", lv[0], lv[1], lv[2]);
    // scratch
    { quiet(m, 0); m.setParam(P_ATTACK, 0); m.noteOn(52, 100); V a = render(m, 0.2); quiet(m, 0); m.setParam(P_ATTACK, 127); m.noteOn(52, 100); V b = render(m, 0.2); CHECK(hfRatio(b, 0, 0.05) > hfRatio(a, 0, 0.05), "pick noise adds scratch"); }
    // damper: a released string dies faster; the pedal holds it
    double d[3];
    for (int k = 0; k < 3; k++) { quiet(m, 0); m.noteOn(52, 100); render(m, 0.3); if (k == 2) m.setPedal(true); if (k) m.noteOff(52); V x = render(m, 0.8); d[k] = rms(x, 0.5, 0.8); }
    CHECK(d[1] < 0.1 * d[0], "key release damps the string (%.5f vs %.5f)", d[1], d[0]);
    CHECK(d[2] > 0.8 * d[0], "the pedal keeps it ringing (%.5f)", d[2]);
}

static void test_bow() {
    static WaveguideManager m;
    quiet(m, 5); m.noteOn(57, 100); V x = render(m, 3.0);
    const double a = rms(x, 0.5, 1.0), b = rms(x, 1.5, 2.0), c = rms(x, 2.5, 3.0);
    CHECK(a > 0.02 && b > 0.5 * a && b < 2.0 * a && c > 0.5 * a && c < 2.0 * a, "the bowed note sustains steadily: %.3f %.3f %.3f", a, b, c);
    CHECK(finite(x) && peakOf(x) < 1.0, "bounded (peak %.3f)", peakOf(x));
    CHECK(m.activeVoices() == 1, "still sounding after 3 s");
    // attack time
    double t50[2]; for (int k = 0; k < 2; k++) { quiet(m, 5); m.setParam(P_ATTACK, k ? 120 : 0); m.noteOn(57, 100); V y = render(m, 3.0); const double fin = rms(y, 2.0, 3.0); long i = 0; const long w = 441; for (; i + w < (long)y.size(); i += w) { if (rms(y, (double)i / FS, (double)(i + w) / FS) > 0.5 * fin) break; } t50[k] = (double)i / FS; }
    printf("time to half level: ATTACK 0 -> %.3f s, 120 -> %.3f s\n", t50[0], t50[1]);
    CHECK(t50[1] > 3.0 * t50[0] && t50[0] < 0.2, "ATTACK sets how fast the stroke starts");
    // release: the sound stops, the voice frees itself
    for (int k = 0; k < 2; k++) { quiet(m, 5); m.setParam(P_DECAY, k ? 110 : 10); m.noteOn(57, 100); render(m, 1.0); m.noteOff(57); V y = render(m, 4.0); double tq = 4.0; for (double t = 0; t < 3.9; t += 0.02) if (rms(y, t, t + 0.02) < 0.01 * rms(x, 1.0, 1.5)) { tq = t; break; } t50[k] = tq; }
    printf("time to -40 dB after the key: DECAY 10 -> %.2f s, 110 -> %.2f s\n", t50[0], t50[1]);
    CHECK(t50[0] < 0.6 && t50[1] > 1.5 * t50[0], "DECAY = release time of the bow");
    { quiet(m, 5); m.noteOn(57, 100); render(m, 1.0); m.noteOff(57); render(m, 6.0); CHECK(m.activeVoices() == 0, "the voice frees itself after the release"); }
    // pressure: changes the spectrum; the mod wheel (CC1) moves it live
    double hf[2]; for (int k = 0; k < 2; k++) { quiet(m, 5); m.setParam(P_HARD, k ? 127 : 20); m.noteOn(57, 100); V y = render(m, 1.5); hf[k] = hfRatio(y, 0.8, 1.4); }
    printf("brightness (diff rms / rms): pressure 20 -> %.3f, 127 -> %.3f\n", hf[0], hf[1]);
    CHECK(std::fabs(hf[0] - hf[1]) > 0.05 * hf[0], "bow pressure changes the tone");
    { quiet(m, 5); m.noteOn(57, 100); render(m, 0.8); const float s0 = m._slope; m.handleCC(1, 127); CHECK(m._slope < s0, "the mod wheel (CC1) changes the pressure live (%.2f -> %.2f)", s0, (float)m._slope); }
    // noise: less periodic
    double pe[2]; for (int k = 0; k < 2; k++) { quiet(m, 5); m.setParam(P_NOISE, k ? 127 : 0); m.noteOn(57, 100); V y = render(m, 1.5); const double f0 = f0Of(57); const int T = (int)(FS / f0 + 0.5); double c0 = 0, c1 = 0; for (long i = FS / 2; i < FS / 2 + 8192; i++) { c0 += (double)y[i] * y[i]; c1 += (double)y[i] * y[i + T]; } pe[k] = c1 / c0; }
    CHECK(pe[1] < pe[0] && pe[0] > 0.9, "rosin noise makes the note less periodic (autocorrelation %.3f -> %.3f)", pe[0], pe[1]);
    // position
    { double bp[2]; for (int k = 0; k < 2; k++) { quiet(m, 5); m.setParam(P_POS, k ? 120 : 5); m.noteOn(57, 100); V y = render(m, 1.2); bp[k] = hfRatio(y, 0.6, 1.1); } printf("bow position: near the bridge %.3f, far %.3f\n", bp[0], bp[1]); CHECK(bp[0] != bp[1], "bow position changes the tone"); }
    // stability over the whole range and all velocities
    { bool ok = true; double worst = 0; for (int p : { 5, 6, 7, 8, 9 }) for (int key = KEY_LO; key <= KEY_HI; key += 4) for (int v : { 1, 64, 127 }) {
        quiet(m, p); m.noteOn((uint8_t)key, (uint8_t)v); V y = render(m, 0.5); ok &= finite(y); worst = std::max(worst, peakOf(y)); if (v == 127) ok &= rms(y, 0.3, 0.5) > 1e-3; }
      CHECK(ok && worst < 1.0, "every bowed patch, key and velocity: finite, sounding, bounded (peak %.3f)", worst); }
}

static void test_levels() {
    static WaveguideManager m;
    for (int md = 0; md < 2; md++) {
        const int p = md ? 5 : 0; double lo = 1e9, hi = 0;
        for (int key = KEY_LO; key <= 100; key += 6) { quiet(m, p); m.noteOn((uint8_t)key, 100); V x = render(m, md ? 1.4 : 0.35); const double r = md ? rms(x, 0.4, 1.4) : rms(x, 0, 0.3); lo = std::min(lo, r); hi = std::max(hi, r); }
        printf("%s level across the keyboard: %.4f .. %.4f (%.1f dB)\n", MODEL_NAME[md], lo, hi, 20 * std::log10(hi / lo));
        CHECK(20 * std::log10(hi / lo) < (md ? 6.0 : 3.0), "%s: velocity-100 level within %d dB from E1 to E7 (the bow settles into a different stick-slip regime on some notes, run to run, so its tolerance is wider)", MODEL_NAME[md], md ? 6 : 3);
    }
    // the patches are alike in loudness (within 8 dB)
    double lo = 1e9, hi = 0; for (int p = 0; p < N_PRESETS; p++) { quiet(m, p); m.noteOn(52, 100); V x = render(m, 1.4); const double r = PRESETS[p].model == M_BOW ? rms(x, 0.5, 1.4) : rms(x, 0, 0.3); lo = std::min(lo, r); hi = std::max(hi, r); printf("  patch %-14s %.4f\n", PRESETS[p].name, r); }
    CHECK(20 * std::log10(hi / lo) < 9.0, "patch levels within 9 dB of each other (%.1f dB)", 20 * std::log10(hi / lo));
    // the worst case never reaches full scale
    double pk = 0; for (int p = 0; p < N_PRESETS; p++) { quiet(m, p); m.setParam(P_BODY, 127); for (int k = 0; k < 8; k++) m.noteOn((uint8_t)(40 + 3 * k), 127); V x = render(m, 1.5); pk = std::max(pk, peakOf(x)); }
    CHECK(pk < 1.0, "8 notes at velocity 127, every patch, body at maximum: peak %.3f (soft limiter, never wraps)", pk);
    // no DC
    { quiet(m, 5); m.noteOn(57, 127); V x = render(m, 2.0); double s = 0; for (long i = FS; i < (long)x.size(); i++) s += x[i]; CHECK(std::fabs(s / (x.size() - FS)) < 0.002, "no DC offset (%.5f)", s / (x.size() - FS)); }
}

static void test_body() {
    static WaveguideManager m; double a[2];
    for (int k = 0; k < 2; k++) { quiet(m, 5); m.setParam(P_BODY, k ? 127 : 0); m.noteOn(45, 100); V x = render(m, 1.5); a[k] = goertzel(x, FS / 2, 16384, 280.0) + goertzel(x, FS / 2, 16384, 460.0); }
    CHECK(a[1] > 1.15 * a[0], "violin body adds energy around 280 / 460 Hz (%.4f vs %.4f)", a[1], a[0]);
    for (int k = 0; k < 2; k++) { quiet(m, 0); m.setParam(P_BODY, k ? 127 : 0); m.noteOn(40, 100); V x = render(m, 1.0); a[k] = goertzel(x, FS / 10, 16384, 205.0) + goertzel(x, FS / 10, 16384, 100.0); }
    CHECK(a[1] > a[0], "guitar body adds energy around 100 / 205 Hz (%.4f vs %.4f)", a[1], a[0]);
    quiet(m, 0); m.setParam(P_BODY, 127); m.setPatch(5); CHECK(std::fabs(m._bc[0] - 2.0f * expf(-6.9078f / (0.12f * FS)) * cosf(6.28318530718f * 280.0f / FS)) < 1e-4, "a patch change retunes the body resonators");
}

static void test_poly() {
    static WaveguideManager m; quiet(m, 0);
    for (int i = 0; i < 8; i++) m.noteOn((uint8_t)(40 + i), 100); render(m, 0.1);
    CHECK(m.activeVoices() == 8 && m.voicesNow == 8, "8 notes: 8 voices (%d)", m.activeVoices());
    m.noteOn(60, 100); render(m, 0.2);
    int slow = 0; for (int i = 0; i < N_VOICES; i++) slow += m._v[i].active && !m._v[i].fast; CHECK(slow <= N_POLY, "the 9th note steals a voice (%d full voices)", slow);
    quiet(m, 0); m.noteOn(50, 100); render(m, 0.05); m.noteOn(50, 100); render(m, 0.05); CHECK(m.activeVoices() <= 2, "a re-struck key fades the old note");
    quiet(m, 5); for (int i = 0; i < 4; i++) m.noteOn((uint8_t)(50 + i), 100); render(m, 0.5); m.panic(); render(m, 0.3); CHECK(m.activeVoices() == 0, "panic");
    quiet(m, 5); m.noteOn(50, 100); render(m, 0.3); m.handleCC(123, 0); render(m, 5.0); CHECK(m.activeVoices() == 0, "all notes off releases the bow");
    quiet(m, 5); m.setPedal(true); m.noteOn(50, 100); render(m, 0.5); m.noteOff(50); render(m, 1.5); CHECK(m.activeVoices() == 1, "the pedal holds a bowed note"); m.setPedal(false); render(m, 5.0); CHECK(m.activeVoices() == 0, "released with the pedal");
    quiet(m, 0); m.noteOn(20, 100); m.noteOn(109, 100); m.noteOn(60, 0); render(m, 0.05); CHECK(m.activeVoices() == 0, "keys outside E1..C8 and velocity 0 ignored");
    m.setPatch(200); CHECK(m.patchNo < N_PRESETS, "program change wraps");
}

static void test_torture() {
    static WaveguideManager m; quiet(m, 0); std::mt19937 rng(11); bool ok = true; double pk = 0;
    for (long n = 0; n < 250000; n++) {
        if (rng() % 40 == 0) switch (rng() % 9) {
            case 0: case 1: case 2: m.noteOn(KEY_LO + rng() % (KEY_HI - KEY_LO + 1), rng() % 128); break;
            case 3: case 4: m.noteOff(KEY_LO + rng() % (KEY_HI - KEY_LO + 1)); break;
            case 5: m.setParam(rng() % N_PARAMS, rng() % 140); break;
            case 6: m.setPatch(rng() % 12); break;
            case 7: m.handleCC(rng() % 128, rng() % 128); break;
            case 8: if (rng() % 8 == 0) m.panic(); break; }
        int16_t l, r; m.tick(l, r); pk = std::max(pk, (double)std::abs(l)); ok &= m.activeVoices() <= N_VOICES;
    }
    CHECK(ok && pk > 1000, "250,000 random events: pool never exceeded, output alive (peak %.0f)", pk);
}

static void test_race() {
    static WaveguideManager m; quiet(m, 5); std::atomic<bool> stop(false); std::atomic<long> ticks(0);
    std::thread audio([&] { while (!stop) { int16_t l, r; m.tick(l, r); ticks++; } });
    std::mt19937 rng(5); const auto t0 = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() - t0 < std::chrono::seconds(4)) {
        switch (rng() % 5) { case 0: case 1: m.noteOn(KEY_LO + rng() % 80, 1 + rng() % 127); break; case 2: m.noteOff(KEY_LO + rng() % 80); break; case 3: m.setParam(rng() % N_PARAMS, rng() % 128); break; case 4: if (rng() % 10 == 0) m.setPatch(rng() % N_PRESETS); break; }
        if (rng() % 50 == 0) std::this_thread::sleep_for(std::chrono::microseconds(200));
    }
    stop = true; audio.join(); CHECK(ticks > 100000, "race: %ld audio ticks while notes, knobs and patches changed (ASan/UBSan clean)", (long)ticks);
}

int main() {
    test_tables(); test_pitch(); test_pluck(); test_bow(); test_levels(); test_body(); test_poly(); test_torture(); test_race();
    if (fails) { printf("%d WAVEGUIDE ENGINE TESTS FAILED\n", fails); return 1; }
    printf("ALL WAVEGUIDE ENGINE TESTS PASS\n"); return 0;
}
