// Renders the Furby demo with the REAL engine and whatever ROM is in firmware/furby/furby_rom.h (the units are looked up by
// NAME, so it works with the shipped demo ROM (few units: missing names fall back to unit 0) and with your own ROM).
// Built by hand: g++ -std=gnu++17 -O2 -I mock -I <staged src dir> render_demo.cpp <staged>/wavetable.cpp mock/mock_globals*.cpp -o render_demo
//   tests/render_demos.sh  ->  furby.wav
#include <Arduino.h>
#include <vector>
#include <cstdio>
#include <cstring>
#include <strings.h>
#include "furby_manager.h"
volatile uint8_t g_cpu_load_pct = 0;
static FurbyManager m;
static std::vector<int16_t> out;
static void run(double s) { const long n = (long)(s * SAMPLE_RATE); for (long i = 0; i < n; i++) { int16_t l, r; m.tick(l, r); out.push_back(l); out.push_back(r); } }
static int KEY(const char* nm) {                                  // note that plays the unit called nm (and select its bank)
    for (int u = 0; u < FURBY_N_UNITS; u++) if (!strcasecmp(FURBY_UNITS[u].name, nm)) { m.setParam(P_BANK, (uint8_t)(((u / BANK_KEYS) * 128 + 64) / FURBY_BANKS)); return FIRST_NOTE + u % BANK_KEYS; }
    return FIRST_NOTE;
}
static void play(const char* nm, double secs, int vel = 100) { const int k = KEY(nm); m.noteOn(k, vel); run(secs); m.noteOff(k); }
static void chord(std::initializer_list<int> ns, double hold, double gap = 0.0) { for (int n : ns) m.noteOn(n, 90); run(hold); for (int n : ns) m.noteOff(n); if (gap > 0) run(gap); }
// sweep one parameter linearly while time passes (control rate: 1 ms steps)
static void sweep(uint8_t id, int from, int to, double secs) { const int steps = (int)(secs * 1000); for (int i = 0; i <= steps; i++) { m.setParam(id, (uint8_t)(from + (to - from) * i / steps)); run(0.001); } }
static void patchKeep(int p, std::initializer_list<std::pair<uint8_t, uint8_t>> edits) { m.panic(); run(0.2); m.loadPatch(p); for (auto& e : edits) m.setParam(e.first, e.second); }

int main(int argc, char** argv) {
    Wavetable::init(); m.init();
    // 1. the sounds as recorded: one key, one sound
    m.loadPatch(0);
    for (const char* n : {"ALOH", "MEEMEE", "THANKS", "WEE", "YUCK", "LEEKOO"}) { play(n, 1.6); run(0.15); }
    // 2. four keys at once: the sounds overlap, the ensemble thickens them
    m.setParam(P_ENS_MIX, 70); { const int k[] = { KEY("ALOH"), KEY("DOOMOH"), KEY("MAYLAH"), KEY("ZOOM") }; for (int i = 0; i < 4; i++) { m.noteOn(k[i], 100); run(0.22); } run(2.5); }
    m.setParam(P_ENS_MIX, 40);
    // 3. PITCH knob: the same sound, repeated, pitch from -9 to +16 semitones
    for (int i = 0; i < 6; i++) { m.setParam(P_PITCH, (uint8_t)(50 + i * 10)); play("WAH_WAH", 1.0); run(0.1); }
    m.setParam(P_PITCH, 64); run(0.5);
    // 4. FORM knob: the same sound, formants from -12 to +12 semitones, the pitch stays
    for (int i = 0; i < 6; i++) { m.setParam(P_FORM, (uint8_t)(i * 25)); play("ALOH", 1.1); run(0.1); }
    m.setParam(P_FORM, 64); run(0.5);
    // 5. SPEED knob: slow, normal, fast (neither pitch nor formants change)
    for (int sp : {10, 64, 120}) { m.setParam(P_SPEED, (uint8_t)sp); play("koo-koo-kachoo", 3.0 / speedFactor((uint8_t)sp) + 0.2); run(0.1); }
    m.setParam(P_SPEED, 64); run(0.5);
    // 6. Robot: flatten to a monotone, the MONO knob sweeps while a long sound plays
    m.loadPatch(1); { const int k = KEY("DAH_ALOH_NAHBAH"); m.noteOn(k, 100); sweep(P_MONO, 10, 110, 2.0); run(0.5); m.noteOff(k); } run(0.6);
    // 7. Choir Furby: a long sung sound, FLAT goes from the recorded melody to the monotone and back
    m.loadPatch(4); { const int k = KEY("SING_TWINKLE0"); m.noteOn(k, 100); run(0.8); sweep(P_FLAT, 0, 127, 2.5); run(1.0); sweep(P_FLAT, 127, 0, 2.5); run(1.0); m.noteOff(k); } run(1.5);
    // 8. Deep Furby and Chipmunk
    m.loadPatch(2); play("MEEMEE", 2.0); play("THANKS", 2.2); m.loadPatch(3); play("MEEMEE", 1.2); play("THANKS", 1.5); run(0.5);
    // 9. Whisper
    m.loadPatch(5); play("ALOH", 1.5); play("THANKS", 2.0); play("SING_TWINKLE1", 3.2); run(1.2);
    FILE* f = fopen(argc > 1 ? argv[1] : "furby.wav", "wb"); const uint32_t n = (uint32_t)(out.size() * 2), sr = SAMPLE_RATE, br = sr * 4, rf = 36 + n; const uint16_t a = 1, ch = 2, bl = 4, bits = 16; const uint32_t fmt = 16;
    fwrite("RIFF", 1, 4, f); fwrite(&rf, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f); fwrite(&fmt, 4, 1, f); fwrite(&a, 2, 1, f); fwrite(&ch, 2, 1, f); fwrite(&sr, 4, 1, f); fwrite(&br, 4, 1, f); fwrite(&bl, 2, 1, f); fwrite(&bits, 2, 1, f);
    fwrite("data", 1, 4, f); fwrite(&n, 4, 1, f); fwrite(out.data(), 2, out.size(), f); fclose(f);
    printf("%.1f s\n", out.size() / 2.0 / SAMPLE_RATE);
}
