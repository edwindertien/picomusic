// Offline demo: the REAL engine rendered to a WAV file (what the MP3 on the project page was made from). Not a test.
#include <Arduino.h>
#include <vector>
#include <cstdio>
#include <algorithm>
#include "omni_manager.h"
volatile uint8_t g_cpu_load_pct = 0;
struct Ev { double t; int kind; int a, b; };       // kind 0 note on, 1 note off, 2 patch, 3 param (a = id, b = value), 4 pedal (a = 0/1)
int main(int argc, char** argv) {
    static OmniManager m; m.init();
    std::vector<Ev> ev;
    auto note = [&](double t, double d, int key, int vel = 100) { ev.push_back({ t, 0, key, vel }); ev.push_back({ t + d, 1, key, 0 }); };
    auto patch = [&](double t, int p) { ev.push_back({ t - 0.002, 2, p, 0 }); };
    auto par = [&](double t, int id, int v) { ev.push_back({ t - 0.002, 3, id, v }); };
    const int ch[4][4] = { { 57, 60, 64, 67 }, { 53, 57, 60, 65 }, { 55, 59, 62, 67 }, { 52, 59, 64, 67 } };
    // 1  Omni strings: slow chords under the slow phaser
    patch(0.0, 0); for (int c = 0; c < 4; c++) for (int k = 0; k < 4; k++) note(c * 2.6 + k * 0.04, 2.5, ch[c][k]);
    // 2  the same chords on the Phase swirl patch: fast, deep phaser with feedback
    patch(10.6, 5); for (int c = 0; c < 4; c++) for (int k = 0; k < 4; k++) note(10.6 + c * 2.0 + k * 0.04, 1.95, ch[c][k]);
    // 3  Brass: stabs, the filter opening after each key
    patch(18.8, 1); for (int i = 0; i < 6; i++) { const double t = 18.8 + i * 0.9; for (int k : { 0, 4, 7 }) note(t, 0.7, 55 + k + (i % 3) * 2); }
    // 4  Strings + Brass layered, with the brass swell slowed down
    patch(24.6, 2); par(24.6, P_BR_ATK, 95); for (int c = 0; c < 4; c++) for (int k = 0; k < 4; k++) note(24.6 + c * 1.9 + k * 0.03, 1.85, ch[c][k] + 5);
    // 5  Bass + Strings: bass line below the split, chords above
    patch(32.4, 3); { const int bl[8] = { 45, 45, 52, 45, 48, 48, 50, 43 }; for (int i = 0; i < 16; i++) note(32.4 + i * 0.35, 0.3, bl[i % 8]); for (int c = 0; c < 2; c++) for (int k = 0; k < 4; k++) note(32.4 + c * 2.8, 2.7, ch[c][k] + 7); }
    // 6  Synth bass on its own
    patch(38.2, 4); { const int bl[8] = { 33, 33, 45, 33, 36, 36, 38, 31 }; for (int i = 0; i < 16; i++) note(38.2 + i * 0.28, 0.24, bl[i % 8]); }
    std::sort(ev.begin(), ev.end(), [](const Ev& a, const Ev& b) { return a.t < b.t; });
    const long total = (long)(44.0 * SAMPLE_RATE); std::vector<int16_t> pcm; pcm.reserve((size_t)total * 2);
    size_t e = 0; int peak = 0;
    for (long i = 0; i < total; i++) {
        while (e < ev.size() && ev[e].t * SAMPLE_RATE <= (double)i) { const Ev& v = ev[e++]; if (v.kind == 0) m.noteOn((uint8_t)v.a, (uint8_t)v.b); else if (v.kind == 1) m.noteOff((uint8_t)v.a); else if (v.kind == 2) m.loadPatch((uint8_t)v.a); else if (v.kind == 3) m.setParam((uint8_t)v.a, (uint8_t)v.b); else m.setPedal(v.a != 0); }
        int16_t l, r; m.tick(l, r); pcm.push_back(l); pcm.push_back(r); peak = std::max(peak, (int)std::abs(l));
    }
    FILE* f = fopen(argc > 1 ? argv[1] : "demo.wav", "wb"); const uint32_t n = (uint32_t)pcm.size() * 2, sr = SAMPLE_RATE, br = sr * 4; const uint16_t ch1 = 2, bps = 16, ba = 4, fmt = 1; const uint32_t sz = 16, riff = 36 + n;
    fwrite("RIFF", 1, 4, f); fwrite(&riff, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f); fwrite(&sz, 4, 1, f); fwrite(&fmt, 2, 1, f); fwrite(&ch1, 2, 1, f); fwrite(&sr, 4, 1, f); fwrite(&br, 4, 1, f); fwrite(&ba, 2, 1, f); fwrite(&bps, 2, 1, f);
    fwrite("data", 1, 4, f); fwrite(&n, 4, 1, f); fwrite(pcm.data(), 2, pcm.size(), f); fclose(f);
    printf("rendered %.0f s, peak %d / 32767\n", total / (double)SAMPLE_RATE, peak); return 0;
}
