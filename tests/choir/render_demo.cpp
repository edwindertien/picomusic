// Renders the choir demo (about 92 s) with the REAL engine: audio/demo_choir.mp3 was made from this.
//   tests/render_demos.sh  ->  choir.wav
#include <Arduino.h>
#include <vector>
#include <cstdio>
#include "choir_manager.h"
volatile uint8_t g_cpu_load_pct = 0;
static ChoirManager m;
static std::vector<int16_t> out;
static void run(double s) { const long n = (long)(s * SAMPLE_RATE); for (long i = 0; i < n; i++) { int16_t l, r; m.tick(l, r); out.push_back(l); out.push_back(r); } }
static void chord(std::initializer_list<int> ns, double hold, double gap = 0.0) { for (int n : ns) m.noteOn(n, 90); run(hold); for (int n : ns) m.noteOff(n); if (gap > 0) run(gap); }
// sweep one parameter linearly while time passes (control rate: 1 ms steps)
static void sweep(uint8_t id, int from, int to, double secs) { const int steps = (int)(secs * 1000); for (int i = 0; i <= steps; i++) { m.setParam(id, (uint8_t)(from + (to - from) * i / steps)); run(0.001); } }
static void patchKeep(int p, std::initializer_list<std::pair<uint8_t, uint8_t>> edits) { m.panic(); run(0.2); m.loadPatch(p); for (auto& e : edits) m.setParam(e.first, e.second); }

int main(int argc, char** argv) {
    Wavetable::init(); m.init();
    // 1. Ah choir: Am - F - C - G, slow attack, ensemble
    m.loadPatch(0);
    chord({45, 57, 60, 64, 69}, 3.2, 0.15); chord({41, 53, 60, 65, 69}, 3.2, 0.15); chord({48, 55, 60, 64, 67}, 3.2, 0.15); chord({43, 55, 59, 62, 67}, 3.6, 1.2);
    // 2. one held chord, the vowel knob sweeps a - e - i - o - u and back
    m.loadPatch(0); m.setParam(P_ATTACK, 40); m.setParam(P_TALK_GLIDE, 20); m.setParam(P_VOWEL, 0);
    for (int n : {48, 55, 60, 64, 67, 72}) m.noteOn(n, 90); run(1.5);
    sweep(P_VOWEL, 0, 127, 8.0); run(0.6); sweep(P_VOWEL, 127, 0, 5.0); run(0.4); m.allNotesOff(); run(1.5);
    // 3. voice types: the same figure for bass, tenor, alto, soprano (vowel 'a', then 'o')
    for (int vt = 0; vt < 4; vt++) {
        const int vk = (int)(vt * 127 / 3.0 + 0.5); const int base = 40 + vt * 7;
        patchKeep(0, { {P_VOICE, (uint8_t)vk}, {P_ATTACK, 30}, {P_ENS_MIX, 60} });
        const int fig[] = { 0, 4, 7, 12, 7, 4 }; const int vow[] = { 0, 0, 32, 32, 95, 95 };
        for (int i = 0; i < 6; i++) { m.setParam(P_VOWEL, (uint8_t)vow[i]); m.noteOn(base + fig[i], 100); run(0.5); m.noteOff(base + fig[i]); run(0.04); }
        run(0.6);
    }
    // 4. formant shift: a single note, size sweeps from -6 to +6 semitones (a bigger throat to a smaller one)
    patchKeep(0, { {P_VOICE, 64}, {P_VOWEL, 0}, {P_ATTACK, 40} }); m.noteOn(55, 100); m.noteOn(62, 100); sweep(P_SIZE, 0, 127, 5.0); run(0.5); m.allNotesOff(); run(1.6);
    // 5. Robot Talk: random vowels over a simple bass line and chords
    patchKeep(3, {});
    for (int bar = 0; bar < 6; bar++) { const int roots[] = { 45, 45, 41, 43, 45, 45 }; chord({roots[bar], roots[bar] + 12, roots[bar] + 19}, 2.2, 0.0); }
    run(1.0);
    // 6. Whisper: breath noise through the vowels, a slow talk
    patchKeep(4, {}); for (int n : {52, 59, 64}) m.noteOn(n, 100); sweep(P_VOWEL, 0, 127, 7.0); m.allNotesOff(); run(1.5);
    // 7. Oo Pad with a sub octave, to finish
    patchKeep(1, {}); chord({38, 50, 57, 62, 66}, 5.0, 0.0); chord({40, 52, 59, 62, 67}, 6.0, 2.5);
    FILE* f = fopen(argc > 1 ? argv[1] : "choir.wav", "wb"); const uint32_t n = (uint32_t)(out.size() * 2), sr = SAMPLE_RATE, br = sr * 4, rf = 36 + n; const uint16_t a = 1, ch = 2, bl = 4, bits = 16; const uint32_t fmt = 16;
    fwrite("RIFF", 1, 4, f); fwrite(&rf, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f); fwrite(&fmt, 4, 1, f); fwrite(&a, 2, 1, f); fwrite(&ch, 2, 1, f); fwrite(&sr, 4, 1, f); fwrite(&br, 4, 1, f); fwrite(&bl, 2, 1, f); fwrite(&bits, 2, 1, f);
    fwrite("data", 1, 4, f); fwrite(&n, 4, 1, f); fwrite(out.data(), 2, out.size(), f); fclose(f);
    printf("%.1f s\n", out.size() / 2.0 / SAMPLE_RATE);
}
