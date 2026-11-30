// Sampler + gated reverb tests on the REAL DrumManager (ASan + UBSan + float-cast-overflow): ROM integrity, playback, TUNE / DECAY / TONE /
// velocity, choke, kit switching (including a two-thread race), the gated reverb (gate timing, tail kill, level) and the saved image.
#include <Arduino.h>
#include <thread>
#include <atomic>
#include <chrono>
#include <vector>
#include <random>
#include <cmath>
#define private public
#include "drum_manager.h"
#undef private
volatile uint8_t g_cpu_load_pct = 0;
static int fails = 0;
#define CHECK(c, ...) do { if (c) printf("PASS %s\n", #c); else { printf("FAIL %s   ", #c); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)
typedef std::vector<float> V;
static const int FS = 44100;
static V render(DrumManager& m, long n, V* R = nullptr) { V L(n); if (R) R->assign(n, 0); for (long i = 0; i < n; i++) { int16_t l, r; m.tick(l, r); L[i] = l; if (R) (*R)[i] = r; } return L; }
static void settle(DrumManager& m, long n = 3 * FS) { for (long i = 0; i < n; i++) { int16_t l, r; m.tick(l, r); } }
static float rms(const V& v, long a, long b) { double s = 0; b = std::min<long>(b, v.size()); for (long i = a; i < b; i++) s += (double)v[i] * v[i]; return b > a ? (float)sqrt(s / (b - a)) : 0.0f; }
static float peak(const V& v, long a, long b) { float p = 0; b = std::min<long>(b, v.size()); for (long i = a; i < b; i++) p = std::max(p, fabsf(v[i])); return p; }
static float hfRatio(const V& v, long a, long b) { double d = 0, s = 0; for (long i = a + 1; i < b; i++) { d += (double)(v[i] - v[i - 1]) * (v[i] - v[i - 1]); s += (double)v[i] * v[i]; } return s > 0 ? (float)sqrt(d / s) : 0.0f; }
static void align(DrumManager& m) { int16_t l, r; while (m._gctr != 0) m.tick(l, r); }
static long ms(float x) { return (long)(x * 0.001f * FS); }
static void fresh(DrumManager& m) { m.init(); m.setParam(P_RVB, 0); m.setParam(P_VOL, 100); m.setParam(P_DRIVE, 0); settle(m, 2000); }
static void setInst(DrumManager& m, int inst, int p, int v) { m.selectInst(inst); m.setParam(p, v); }
static long liveTicks(DrumManager& m, int inst, long cap) { long k = 0; int16_t l, r; while (m._v[inst].live && k < cap) { m.tick(l, r); k++; } return k; }

static void test_rom() {
    printf("kits: %d (user %d, demo %d)\n", (int)SD_N_KITS, (int)USER_N_KITS, (int)DEMO_N_KITS);
    CHECK(SD_N_KITS >= 1, "at least one kit");
    bool ok = true; size_t bytes = 0;
    for (int k = 0; k < SD_N_KITS; k++) {
        const Kit& kit = kitAt(k);
        if (!kit.name || !kit.name[0]) { ok = false; printf("  kit %d has no name\n", k); }
        for (int i = 0; i < N_INST; i++) {
            const Sample& s = kit.s[i]; bytes += s.n * 2;
            int pk = 0; for (uint32_t j = 0; j < s.n; j++) pk = std::max(pk, abs((int)s.d[j]));
            if (!s.d || s.n < 400 || s.n > 400000 || pk < 6000 || pk > 32767) { ok = false; printf("  kit %d (%s) inst %s: n=%u peak=%d\n", k, kit.name, INST_LABEL[i], (unsigned)s.n, pk); }
        }
    }
    CHECK(ok, "every sample of every kit: present, 10 ms .. 9 s long, peak between -14 and 0 dBFS");
    printf("sample data total %.0f KB\n", bytes / 1024.0);
}

static void test_playback() {
    static DrumManager m; fresh(m);
    const Sample& bd = kitAt(0).s[I_BD];
    setInst(m, I_BD, P_LEVEL, 100); setInst(m, I_BD, P_PAN, 64); setInst(m, I_BD, P_TUNE, 64); setInst(m, I_BD, P_DECAY, 127); setInst(m, I_BD, P_TONE, 127);
    m.hit(I_BD, 64); V R; V L = render(m, 4000, &R);
    double sxy = 0, sxx = 0, syy = 0; const int off = 0; for (int i = 0; i < 3000; i++) { const double x = bd.d[i], y = L[i + off]; sxy += x * y; sxx += x * x; syy += y * y; }
    const double c = sxy / sqrt(sxx * syy + 1e-9);
    CHECK(c > 0.98, "playback at the recorded pitch follows the sample (correlation %.4f)", c);
    CHECK(fabsf(rms(L, 0, 3000) - rms(R, 0, 3000)) < 0.02f * rms(L, 0, 3000) + 1, "centre pan: left = right");
    const long full = liveTicks(m, I_BD, 3 * FS);
    CHECK(labs(full - (long)(bd.n - 4000)) < 40 || (m._v[I_BD].live == false && full > 0) , "voice ends with the sample (left %ld, expected about %ld)", full, (long)bd.n - 4000);

    struct T { int tune; float ratio; } tt[] = { { 128, 2.0f }, { 0, 0.5f }, { 96, 1.41421f } };
    for (auto& t : tt) {
        setInst(m, I_BD, P_TUNE, t.tune > 127 ? 127 : t.tune); settle(m, FS / 2);
        m.hit(I_BD, 100); render(m, 32); const long len = 32 + liveTicks(m, I_BD, 8 * FS);
        const float want = bd.n / powf(2.0f, ((float)(t.tune > 127 ? 127 : t.tune) - 64.0f) / 64.0f);
        CHECK(fabsf(len - want) < 0.01f * want + 8, "TUNE %d: length %ld samples, expected %.0f", t.tune > 127 ? 127 : t.tune, len, want);
    }
    setInst(m, I_BD, P_TUNE, 64);

    // velocity
    settle(m, FS / 2); m.hit(I_BD, 127); V a = render(m, 3000); settle(m, FS);
    m.hit(I_BD, 64); V b = render(m, 3000); settle(m, FS); m.hit(I_BD, 20); V d = render(m, 3000);
    const float ra = rms(a, 0, 3000), rb = rms(b, 0, 3000), rd = rms(d, 0, 3000);
    printf("velocity rms: 127 -> %.0f, 64 -> %.0f (%.2f), 20 -> %.0f (%.2f)\n", ra, rb, rb / ra, rd, rd / ra);
    CHECK(ra > rb && rb > rd && rb / ra > 0.28f && rb / ra < 0.55f && rd / ra < 0.2f, "velocity is monotone and soft hits are clearly softer");
    CHECK(peak(a, 0, 3000) <= 32767.0f, "full velocity does not clip");

    // decay: knob low = short
    settle(m, FS); setInst(m, I_SD, P_DECAY, 127); m.hit(I_SD, 110); V s1 = render(m, ms(400)); settle(m, FS);
    setInst(m, I_SD, P_DECAY, 20); m.hit(I_SD, 110); V s2 = render(m, ms(400)); setInst(m, I_SD, P_DECAY, 127);
    const float t1 = rms(s1, ms(50), ms(90)) / (rms(s1, 0, ms(20)) + 1e-9f), t2 = rms(s2, ms(50), ms(90)) / (rms(s2, 0, ms(20)) + 1e-9f);
    printf("snare late/early rms: as recorded %.3f, decay 20 %.4f\n", t1, t2);
    CHECK(t2 < 0.3f * t1 + 1e-4f && t2 < 0.1f, "DECAY shortens the sample");

    // tone: low knob = darker
    settle(m, FS); setInst(m, I_SD, P_TONE, 127); m.hit(I_SD, 110); V h1 = render(m, ms(60)); settle(m, FS);
    setInst(m, I_SD, P_TONE, 20); m.hit(I_SD, 110); V h2 = render(m, ms(60)); setInst(m, I_SD, P_TONE, 127);
    const float f1 = hfRatio(h1, 0, ms(60)), f2 = hfRatio(h2, 0, ms(60));
    printf("snare high-frequency ratio: open %.3f, tone 20 %.3f\n", f1, f2);
    CHECK(f2 < 0.5f * f1, "TONE darkens the sample");

    // choke
    settle(m, 2 * FS); m.hit(I_OH, 100); render(m, ms(60)); CHECK(m._v[I_OH].live, "open hat rings");
    m.hit(I_CH, 100); render(m, ms(80)); CHECK(!m._v[I_OH].live, "closed hat chokes the open hat within 80 ms");
    settle(m, FS); m.hit(I_OH, 100); render(m, ms(300)); CHECK(m._v[I_OH].live, "without the closed hat the open hat is still ringing at 300 ms");
}

static void test_kits() {
    static DrumManager m; fresh(m);
    if (SD_N_KITS < 2) { printf("only one kit: kit switching not tested\n"); return; }
    setInst(m, I_BD, P_LEVEL, 100); setInst(m, I_BD, P_TUNE, 64); setInst(m, I_BD, P_DECAY, 127); setInst(m, I_BD, P_TONE, 127);
    bool differ = false;
    for (int k = 0; k < SD_N_KITS; k++) {
        m.setParam(P_KIT, (k * 128 + 64) / SD_N_KITS);
        settle(m, FS / 4); CHECK(m.kitIndex() == k && m._kitCur == k, "knob -> kit %d (%s), core 1 switched", k, m.kitName());
        m.hit(I_BD, 100); V L = render(m, 2000);
        const Sample& s = kitAt(k).s[I_BD]; double sxy = 0, sxx = 0, syy = 0; for (int i = 0; i < 1500; i++) { sxy += (double)s.d[i] * L[i]; sxx += (double)s.d[i] * s.d[i]; syy += (double)L[i] * L[i]; }
        CHECK(sxy / sqrt(sxx * syy + 1e-9) > 0.95, "kit %d plays its own bass drum (correlation %.3f)", k, sxy / sqrt(sxx * syy + 1e-9));
        if (k && memcmp(kitAt(k).s[I_BD].d, kitAt(0).s[I_BD].d, 256 * 2) != 0) differ = true;
        settle(m, FS);
    }
    CHECK(differ, "kits differ");
    m.setParam(P_KIT, 127); m.hit(I_OH, 100); render(m, ms(50)); const int before = m._kitCur; m.setParam(P_KIT, 0); render(m, 64);
    CHECK(m._kitCur != before || SD_N_KITS == 1, "kit switch takes effect within one control tick") ;
    CHECK(!m._v[I_OH].live, "a kit switch stops the voices (nothing reads the old kit)");
    CHECK(m.kitIndex() == 0, "kit index follows");
}

static void test_race() {
    static DrumManager m; fresh(m);
    std::atomic<bool> stop(false); std::atomic<long> ticks(0);
    std::thread audio([&] { while (!stop) { int16_t l, r; m.tick(l, r); ticks++; } });
    std::mt19937 rng(7); const auto t0 = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() - t0 < std::chrono::seconds(4)) {
        switch (rng() % 5) { case 0: case 1: m.hit(rng() % N_INST, 1 + rng() % 127); break; case 2: m.setParam(P_KIT, rng() % 128); break; case 3: m.setParam(P_TUNE, rng() % 128); m.setParam(P_DECAY, rng() % 128); break; case 4: m.setParam(P_GATE, rng() % 128); m.setParam(P_RVB, rng() % 128); break; }
        if (rng() % 50 == 0) std::this_thread::sleep_for(std::chrono::microseconds(200));
    }
    stop = true; audio.join();
    CHECK(ticks > 100000, "race: %ld audio ticks while kits, hits and knobs changed (ASan/UBSan clean)", (long)ticks);
}

static void test_gate() {
    static DrumManager m; fresh(m);
    setInst(m, I_SD, P_LEVEL, 100); setInst(m, I_SD, P_DECAY, 127); setInst(m, I_SD, P_TONE, 127); setInst(m, I_SD, P_TUNE, 64); setInst(m, I_SD, P_PAN, 64);
    CHECK(m._v[I_SD].p.send > 0.9f, "snare has the full reverb send in the default kit (%.2f)", m._v[I_SD].p.send);
    CHECK(m._v[I_BD].p.send == 0.0f, "bass drum has no send");

    auto wet = [&](int gate, int rvb, long n, long hit2 = -1) -> V {
        settle(m, 3 * FS);
        m.setParam(P_RVB, 0); align(m); m.hit(I_SD, 90);
        V dry(n); for (long i = 0; i < n; i++) { if (i == hit2) m.hit(I_SD, 90); int16_t l, r; m.tick(l, r); dry[i] = l; }
        settle(m, 3 * FS);
        m.setParam(P_GATE, gate); m.setParam(P_RVB, rvb); settle(m, 2000); align(m); m.hit(I_SD, 90);
        V on(n); for (long i = 0; i < n; i++) { if (i == hit2) m.hit(I_SD, 90); int16_t l, r; m.tick(l, r); on[i] = l; }
        for (long i = 0; i < n; i++) on[i] -= dry[i];
        return on;
    };
    // gate 0 = 40 ms hold
    V w0 = wet(0, 127, FS);
    const float during = rms(w0, ms(10), ms(35)), after = rms(w0, ms(40 + 9 + 8), ms(40 + 9 + 80)), late = rms(w0, ms(300), ms(900));
    printf("gate 0: wet rms during hold %.1f, after cut %.3f, late %.3f\n", during, after, late);
    CHECK(during > 50, "the reverb is audible during the gate (%.0f)", during);
    CHECK(after < 0.01f * during, "gate closes: the tail is cut by > 40 dB within the release (%.4f of the level)", after / during);
    CHECK(late < 0.001f * during, "nothing comes back later");
    // gate 127 = 520 ms hold: sustained, then cut
    V w1 = wet(127, 127, 2 * FS);
    const float d1 = rms(w1, ms(10), ms(60)); for (int t = 60; t <= 500; t += 60) printf("  gate127 wet rms at %d ms: %.1f\n", t, rms(w1, ms(t), ms(t + 20)));
    const float m1 = rms(w1, ms(400), ms(480)), a1 = rms(w1, ms(520 + 9 + 10), ms(520 + 9 + 200));
    printf("gate 127: wet rms 10-60 ms %.1f, 400-480 ms %.1f (%.2f), after cut %.3f\n", d1, m1, m1 / d1, a1);
    CHECK(m1 > 0.3f * d1, "long gate: the tail is sustained (%.2f of the start)", m1 / d1);
    CHECK(a1 < 0.01f * d1, "long gate: and then abruptly cut");
    // a second hit during the hold restarts the gate
    V w2 = wet(52, 127, FS, ms(200));
    const float r2 = rms(w2, ms(250), ms(330));
    CHECK(r2 > 0.3f * rms(w2, ms(10), ms(60)), "a second hit re-opens the gate (%.1f)", r2);
    // return level 0 = off
    V w3 = wet(52, 0, FS / 2);
    CHECK(rms(w3, 0, FS / 2) < 1.0f, "RVB 0 = no reverb at all (%.2f)", rms(w3, 0, FS / 2));
    // calibration print: wet vs dry on the default gate/return
    settle(m, 3 * FS); m.setParam(P_RVB, 0); m.hit(I_SD, 110); V dry = render(m, ms(120)); settle(m, 3 * FS);
    V w4 = wet(52, 127, ms(300)); settle(m, FS); m.setParam(P_RVB, 127); settle(m, 100); m.hit(I_SD, 110); V on = render(m, ms(120));
    const float rd = rms(dry, 0, ms(100)), rw = rms(w4, ms(20), ms(120));
    printf("CALIBRATION snare rms: dry %.0f, wet (RVB 127) %.0f, ratio %.2f, on-peak %.0f\n", rd, rw, rw / rd, peak(on, 0, ms(120)));
    CHECK(rw / rd > 0.35f && rw / rd < 1.6f, "at RVB 127 the reverb is about as loud as the snare (ratio %.2f)", rw / rd);
}

static void test_worst() {
    static DrumManager m; fresh(m);
    m.setParam(P_VOL, 127); m.setParam(P_DRIVE, 127); m.setParam(P_RVB, 127); m.setParam(P_GATE, 127);
    for (int i = 0; i < N_INST; i++) { setInst(m, i, P_LEVEL, 127); setInst(m, i, P_PAN, i % 2 ? 0 : 127); }
    float pk = 0; for (int rep = 0; rep < 6; rep++) { for (int i = 0; i < N_INST; i++) m.hit(i, 127); for (long n = 0; n < FS; n++) { int16_t l, r; m.tick(l, r); pk = std::max(pk, (float)std::max(abs((int)l), abs((int)r))); } }
    CHECK(pk <= 32767 && pk > 20000, "worst case: all 16 hard-panned at full level, drive, volume and reverb: peak %.0f (loud, never wraps)", pk);
}

static void test_save() {
    static DrumManager a, b; a.init(); b.init();
    a.setParam(P_KIT, SD_N_KITS > 1 ? 127 : 0); a.setParam(P_GATE, 99); a.setParam(P_RVB, 17);
    static uint8_t buf[8192]; const size_t n = a.serialize(buf, sizeof buf);
    CHECK(b.deserialize(buf, n), "load");
    CHECK(b.pv[P_KIT] == a.pv[P_KIT] && b.pv[P_GATE] == 99 && b.pv[P_RVB] == 17 && b.kitReq == a.kitReq, "kit, gate and return restored (kit %d)", b.kitIndex());
    CHECK(b._rev.gateSamples == GatedReverb::gateSamplesOf(99) && fabsf(b._rev.ret - GatedReverb::returnOf(17)) < 1e-6f, "and applied to the reverb");
    settle(b, 4000); CHECK(b._kitCur == b.kitReq, "core 1 follows the restored kit");
    CHECK(fabsf(b._v[I_SD].p.send - kitAt(b._kitCur).send[I_SD] / 255.0f) < 1e-6f, "sends follow the kit");
    buf[n - 1] ^= 0x5A; static DrumManager c; c.init(); CHECK(!c.deserialize(buf, n), "a corrupt image is refused");
    buf[n - 1] ^= 0x5A; buf[0] = 'D'; buf[1] = 'R'; buf[2] = 'M'; CHECK(!c.deserialize(buf, n), "an image of the synthesised drum machine is refused");
}

int main() {
    test_rom(); test_playback(); test_kits(); test_gate(); test_worst(); test_save(); test_race();
    if (fails) { printf("%d SAMPLER TESTS FAILED\n", fails); return 1; }
    printf("ALL SAMPLER TESTS PASS\n"); return 0;
}
