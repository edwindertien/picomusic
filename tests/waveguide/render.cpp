// Offline demo (about 54 s): the REAL engine rendered to a WAV file (what the MP3 on the project page was made from). Not a test.
#include <Arduino.h>
#include <vector>
#include <cstdio>
#include <algorithm>
#include "waveguide_manager.h"
volatile uint8_t g_cpu_load_pct = 0;
struct Ev { double t; int kind; int a, b; };       // kind 0 note on, 1 note off, 2 patch, 3 param (a = id, b = value), 4 pedal (a = 0/1)
int main(int argc, char** argv) {
    static WaveguideManager m; m.init();
    m.setParam(P_VOL, 100); m.setParam(P_REV, 34); m.setParam(P_RSIZE, 72);
    std::vector<Ev> ev;
    auto note = [&](double t, double d, int key, int vel) { ev.push_back({ t, 0, key, vel }); ev.push_back({ t + d, 1, key, 0 }); };
    auto patch = [&](double t, int p) { ev.push_back({ t - 0.002, 2, p, 0 }); };
    auto par = [&](double t, int id, int v) { ev.push_back({ t - 0.002, 3, id, v }); };
    auto pedal = [&](double t, int on) { ev.push_back({ t, 4, on, 0 }); };
    // 1  Nylon guitar: Am - F - C - G, picked arpeggios (0 - 9.6 s)
    patch(0.0, 0); par(0.0, P_REV, 40);
    const int arp[4][6] = { { 45, 52, 57, 60, 64, 69 }, { 41, 48, 53, 57, 60, 65 }, { 48, 55, 60, 64, 67, 72 }, { 43, 50, 55, 59, 62, 67 } };
    for (int c = 0; c < 4; c++) for (int i = 0; i < 16; i++) { const int s = i % 8 < 6 ? i % 8 : 10 - i % 8; note(c * 2.4 + i * 0.15, 1.6, arp[c][s], 58 + (i % 4 == 0 ? 22 : 0) + 4 * (i % 3)); }
    // 2  Steel guitar: strummed chords (9.6 - 15.6 s)
    patch(9.6, 1); const int st[3][6] = { { 40, 47, 52, 56, 59, 64 }, { 45, 52, 57, 61, 64, 69 }, { 38, 45, 50, 54, 57, 62 } };
    for (int c = 0; c < 6; c++) for (int k = 0; k < 6; k++) note(9.6 + c * 1.0 + k * 0.022, 1.3, st[c % 3][k], 70 + 4 * k);
    // 3  Harp: rising glissando and arpeggio (15.6 - 21.6 s)
    patch(15.6, 2); { const int sc[7] = { 0, 2, 4, 5, 7, 9, 11 }; for (int i = 0; i < 28; i++) note(15.6 + i * 0.07, 3.0, 48 + 12 * (i / 7) + sc[i % 7], 60 + i); for (int i = 0; i < 16; i++) note(18.0 + i * 0.2, 2.4, 60 + sc[(i * 2) % 7] + (i % 2) * 12, 70); }
    // 4  Banjo: a roll (21.6 - 24.4 s)
    patch(21.6, 3); { const int r[8] = { 55, 59, 62, 59, 55, 62, 67, 62 }; for (int rep = 0; rep < 3; rep++) for (int i = 0; i < 8; i++) note(21.6 + rep * 0.95 + i * 0.12, 0.3, r[i] + 12 * (i == 7), 90 + (i % 2) * 20); }
    // 5  Pluck bass (24.6 - 26.6 s)
    patch(24.6, 4); { const int b[8] = { 33, 33, 40, 33, 36, 36, 31, 31 }; for (int i = 0; i < 4; i++) note(24.6 + i * 0.5, 0.45, b[i], 100); }
    par(26.6, P_REV, 50);
    // 6  Violin (two phrases, the second with more bow pressure), cello in fifths, then the bowed pad chord (26.6 - 51 s)
    patch(26.6, 5);
    { const int mel[6] = { 76, 79, 77, 74, 72, 69 }; const double dur[6] = { 1.2, 1.2, 1.0, 1.0, 1.4, 2.4 }; double t = 26.6; for (int i = 0; i < 6; i++) { note(t, dur[i] - 0.05, mel[i], 80 + 5 * (i % 3)); t += dur[i]; } }
    par(34.4, P_HARD, 105); { const int mel[4] = { 81, 79, 76, 72 }; double t = 34.4; for (int i = 0; i < 4; i++) { note(t, 1.2, mel[i], 100); t += 1.25; } }
    patch(39.6, 6); par(39.6, P_HARD, 60); { const int cel[4] = { 45, 43, 41, 40 }; double t = 39.6; for (int i = 0; i < 4; i++) { note(t, 1.7, cel[i], 90); note(t + 0.3, 1.4, cel[i] + 7, 80); t += 1.75; } }
    patch(46.6, 8); par(46.6, P_REV, 70); { for (int k : { 45, 52, 57, 60, 64 }) note(46.6 + (k - 45) * 0.01, 4.0, k, 70); }
    std::sort(ev.begin(), ev.end(), [](const Ev& a, const Ev& b) { return a.t < b.t; });
    const long total = (long)(54.0 * SAMPLE_RATE); std::vector<int16_t> pcm; pcm.reserve((size_t)total * 2);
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
