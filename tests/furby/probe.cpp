// Scriptable probe around the REAL FurbyManager: reads commands on stdin, records audio, answers queries.
#include <Arduino.h>
#include <vector>
#include <string>
#include <sstream>
#include <iostream>
#define private public
#include "furby_manager.h"
#undef private
volatile uint8_t g_cpu_load_pct = 0;
static FurbyManager m;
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
        else if (c == "units")   { printf("UNITS %d bank %d\n", FURBY_N_UNITS, bankIndex(m.pv[P_BANK])); }
        else { printf("ERR unknown command %s\n", c.c_str()); }
    }
    return 0;
}
