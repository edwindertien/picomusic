// Scriptable probe around the REAL ChoirManager: reads commands on stdin, records audio, answers queries.
#include <Arduino.h>
#include <vector>
#include <string>
#include <sstream>
#include <iostream>
#define private public
#include "choir_manager.h"
#undef private
volatile uint8_t g_cpu_load_pct = 0;
static ChoirManager m;
static std::vector<int16_t> rec;

int main(int argc, char** argv) {
    Wavetable::init(); m.init();
    std::string line;
    while (std::getline(std::cin, line)) {
        std::istringstream is(line); std::string c; is >> c; if (c.empty() || c[0] == '#') continue;
        if (c == "set")      { std::string n; int v; is >> n >> v; int id = -1; for (int i = 0; i < N_PARAMS; i++) if (n == PARAM_INFO[i].cmd) id = i; if (id < 0) { printf("ERR unknown param %s\n", n.c_str()); continue; } m.setParam(id, v); }
        else if (c == "patch")  { int p; is >> p; m.loadPatch(p); }
        else if (c == "on")     { int n; is >> n; m.noteOn(n, 100); }
        else if (c == "onv")    { int n, v; is >> n >> v; m.noteOn(n, v); }
        else if (c == "off")    { int n; is >> n; m.noteOff(n); }
        else if (c == "pedal")  { int v; is >> v; m.setPedal(v); }
        else if (c == "bend")   { int v; is >> v; m.pitchBend(v); }
        else if (c == "panic")  { m.panic(); }
        else if (c == "all")    { m.allNotesOff(); }
        else if (c == "run")    { long n; is >> n; for (long i = 0; i < n; i++) { int16_t l, r; m.tick(l, r); rec.push_back(l); rec.push_back(r); } }
        else if (c == "skip")   { long n; is >> n; for (long i = 0; i < n; i++) { int16_t l, r; m.tick(l, r); } }
        else if (c == "write")  { std::string p; is >> p; FILE* f = fopen(p.c_str(), "wb"); fwrite(rec.data(), 2, rec.size(), f); fclose(f); rec.clear(); }
        else if (c == "voices") { printf("VOICES counted=%d active=%d\n", m.countedVoices(), m.activeCount()); }
        else if (c == "formants") { m._vpInit = false; for (int i = 0; i < 2 * CONTROL_DIV; i++) { int16_t l, r; m.tick(l, r); }
            printf("FORMANTS"); for (int k = 0; k < N_FORMANTS; k++) printf(" %.3f", m.fHz[k]); printf(" W"); for (int k = 0; k < N_FORMANTS; k++) printf(" %.6f", m._w[k]); printf("\n"); }
        else if (c == "formimp") {                                  // impulse response of the five weighted formant filters, as the engine has them now
            int n; std::string p; is >> n >> p; m._vpInit = false; for (int i = 0; i < 2 * CONTROL_DIV; i++) { int16_t l, r; m.tick(l, r); }
            Svf f[N_FORMANTS]; for (int k = 0; k < N_FORMANTS; k++) { f[k] = m._f[k]; f[k].reset(); }
            std::vector<float> o(n);
            for (int i = 0; i < n; i++) { float acc = 0, lp, bp, hp; const float x = (i == 0) ? 1.0f : 0.0f; for (int k = 0; k < N_FORMANTS; k++) { f[k].tick(x, lp, bp, hp); acc += m._w[k] * bp; } o[i] = acc; }
            FILE* fp = fopen(p.c_str(), "wb"); fwrite(o.data(), 4, n, fp); fclose(fp);
        }
        else if (c == "ensprobe") {                                 // the Ensemble alone, impulse train -> stereo floats
            float depth, shim, mix; int rateV, n; std::string p; is >> depth >> shim >> mix >> rateV >> n >> p;
            static Ensemble e; e.clear(); e.phS = 0; e.phF = 0; const uint32_t inc = (uint32_t)hzToInc(ensHz(rateV)); std::vector<float> o(2 * n);
            for (int i = 0; i < n; i++) { float L, R; e.process((i % 1000 == 0) ? 1.0f : 0.0f, depth, shim, mix, inc, L, R); o[2 * i] = L; o[2 * i + 1] = R; }
            FILE* f = fopen(p.c_str(), "wb"); fwrite(o.data(), 4, 2 * n, f); fclose(f);
        }
        else if (c == "rawsaw") {                                   // the voice's PolyBLEP saw vs a naive one
            float hz; int n, naive; std::string p; is >> hz >> n >> naive >> p; std::vector<float> o(n); uint32_t ph = 0; const uint32_t inc = (uint32_t)hzToInc(hz); const float dt = hz / SAMPLE_RATE;
            for (int i = 0; i < n; i++) { ph += inc; float t = (float)ph * (1.0f / 4294967296.0f); o[i] = naive ? (2 * t - 1) : sawBlep(t, dt); }
            FILE* f = fopen(p.c_str(), "wb"); fwrite(o.data(), 4, n, f); fclose(f);
        }
        else { printf("ERR unknown command %s\n", c.c_str()); }
    }
    return 0;
}
