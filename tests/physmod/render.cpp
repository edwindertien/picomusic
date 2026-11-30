// Offline demo: the REAL engine rendered to a WAV file (what the MP3 on the project page was made from). Not a test.
#include <Arduino.h>
#include <vector>
#include <cstdio>
#include <algorithm>
#include "physmod_manager.h"
volatile uint8_t g_cpu_load_pct = 0;
struct Ev { double t; int kind; int a, b; };       // kind 0 note on, 1 note off, 2 patch, 3 param (a = id, b = value), 4 pedal (a = 0/1)
int main(int argc, char** argv) {
    static PhysModManager m; m.init();
    m.setParam(P_VOL, 100); m.setParam(P_REV, 34); m.setParam(P_RSIZE, 72);
    std::vector<Ev> ev;
    auto note = [&](double t, double d, int key, int vel) { ev.push_back({ t, 0, key, vel }); ev.push_back({ t + d, 1, key, 0 }); };
    auto patch = [&](double t, int p) { ev.push_back({ t - 0.002, 2, p, 0 }); };
    auto par = [&](double t, int id, int v) { ev.push_back({ t - 0.002, 3, id, v }); };
    auto pedal = [&](double t, int on) { ev.push_back({ t, 4, on, 0 }); };
    // 1  Grand: a slow Am9 - Dm9 - G13 - Cmaj9 with the pedal, the melody over it
    patch(0.0, 0); pedal(0.0, 1);
    const int ch[4][5] = { { 45, 57, 60, 64, 71 }, { 50, 57, 60, 65, 72 }, { 43, 55, 59, 64, 69 }, { 48, 55, 59, 64, 67 } };
    const int mel[4][3] = { { 76, 72, 69 }, { 77, 74, 69 }, { 76, 71, 67 }, { 79, 76, 72 } };
    for (int c = 0; c < 4; c++) { const double t = c * 2.4; pedal(t - 0.03, 0); pedal(t + 0.02, 1); for (int k = 0; k < 5; k++) note(t + k * 0.045, 2.3, ch[c][k], 62 + 6 * k); for (int k = 0; k < 3; k++) note(t + 0.6 + k * 0.55, 0.5, mel[c][k], 84 - 6 * k); }
    // 2  the same on the bright grand, soft and then loud: velocity
    pedal(9.6, 0); patch(9.8, 1); for (int i = 0; i < 8; i++) note(9.8 + i * 0.22, 0.4, 60 + 2 * i, 20 + 14 * i);
    for (int i = 0; i < 8; i++) note(11.6 + i * 0.22, 0.4, 74 - 2 * i, 120 - 14 * i);
    // 3  honky-tonk: stomping chords
    patch(13.5, 3); for (int i = 0; i < 4; i++) { const double t = 13.5 + i * 0.5; for (int k : { 0, 4, 7 }) note(t, 0.35, 52 + k, 100); note(t, 0.35, 40, 110); }
    // 4  Wurlitzer: soft chords, then with bark
    patch(16.0, 4); par(16.0, P_TREM, 90); par(16.0, P_TRATE, 70);
    const int wc[3][4] = { { 57, 60, 64, 67 }, { 53, 57, 60, 64 }, { 55, 59, 62, 65 } };
    for (int c = 0; c < 3; c++) for (int k = 0; k < 4; k++) note(16.0 + c * 1.4 + k * 0.03, 1.3, wc[c][k], 55 + 5 * k);
    patch(20.4, 5); for (int i = 0; i < 6; i++) { note(20.4 + i * 0.3, 0.25, 45 + (i % 3) * 3, 125); note(20.4 + i * 0.3 + 0.15, 0.12, 69 + (i % 2) * 5, 70); }
    // 5  Rhodes Mk I with a chorus, then bell
    par(22.6, P_TREM, 64); par(22.6, P_CHOR, 60); patch(22.6, 6);
    const int rc[4][4] = { { 48, 55, 59, 64 }, { 50, 57, 60, 65 }, { 52, 59, 62, 67 }, { 45, 55, 60, 64 } };
    for (int c = 0; c < 4; c++) for (int k = 0; k < 4; k++) note(22.6 + c * 1.5 + k * 0.035, 1.45, rc[c][k], 60 + 8 * k);
    patch(28.6, 7); for (int i = 0; i < 6; i++) note(28.6 + i * 0.4, 0.8, 72 + (i * 5) % 12, 85 + 6 * i);
    // 6  clavinet: a funk riff
    par(31.5, P_CHOR, 0); patch(31.5, 9); { const int r[8] = { 45, 45, 57, 45, 48, 45, 52, 50 }; for (int rep = 0; rep < 3; rep++) for (int i = 0; i < 8; i++) note(31.5 + rep * 2.0 + i * 0.25, 0.14, r[i] + (rep == 2 ? 5 : 0), i % 2 ? 80 : 118); }
    std::sort(ev.begin(), ev.end(), [](const Ev& a, const Ev& b) { return a.t < b.t; });
    const long total = (long)(38.0 * SAMPLE_RATE); std::vector<int16_t> pcm; pcm.reserve((size_t)total * 2);
    size_t e = 0; int peak = 0;
    for (long i = 0; i < total; i++) {
        while (e < ev.size() && ev[e].t * SAMPLE_RATE <= (double)i) { const Ev& v = ev[e++]; if (v.kind == 0) m.noteOn((uint8_t)v.a, (uint8_t)v.b); else if (v.kind == 1) m.noteOff((uint8_t)v.a); else if (v.kind == 2) m.setPatch((uint8_t)v.a); else if (v.kind == 3) m.setParam((uint8_t)v.a, (uint8_t)v.b); else m.setPedal(v.a != 0); }
        int16_t l, r; m.tick(l, r); pcm.push_back(l); pcm.push_back(r); peak = std::max(peak, (int)std::abs(l));
    }
    FILE* f = fopen(argc > 1 ? argv[1] : "demo.wav", "wb"); const uint32_t n = (uint32_t)pcm.size() * 2, sr = SAMPLE_RATE, br = sr * 4; const uint16_t ch1 = 2, bps = 16, ba = 4, fmt = 1; const uint32_t sz = 16, riff = 36 + n;
    fwrite("RIFF", 1, 4, f); fwrite(&riff, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f); fwrite(&sz, 4, 1, f); fwrite(&fmt, 2, 1, f); fwrite(&ch1, 2, 1, f); fwrite(&sr, 4, 1, f); fwrite(&br, 4, 1, f); fwrite(&ba, 2, 1, f); fwrite(&bps, 2, 1, f);
    fwrite("data", 1, 4, f); fwrite(&n, 4, 1, f); fwrite(pcm.data(), 2, pcm.size(), f); fclose(f);
    printf("rendered %.0f s, peak %d / 32767\n", total / (double)SAMPLE_RATE, peak); return 0;
}
