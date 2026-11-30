#pragma once
// ============================================================
//  omni_params.h  —  every user-facing parameter, in one table
//  (same pattern as the string machine: panel, MIDI, serial and patches all go through setParam())
//
//  Four pages of eight knobs (page 4 has three):
//    1  string section   S16 CELL VLA VLN | ATK REL DET TONE
//    2  brass and bass   BRSS BRAT BRCT BREN | BSLV BSCT BSEN BSDC
//    3  ensemble, phaser DEPT RATE MIX | PHRT PHDP PHFB PHMX | VOL
//    4  keyboard, vibrato SPLT VIB VRT
// ============================================================
#include <stdint.h>
#include <math.h>
#include "config.h"

enum ParamId : uint8_t {
    P_S16, P_CELLO, P_VIOLA, P_VIOLIN, P_ATTACK, P_RELEASE, P_DETUNE, P_TONE,                              // page 1
    P_BRASS, P_BR_ATK, P_BR_CUT, P_BR_ENV, P_SB_LVL, P_SB_CUT, P_SB_ENV, P_SB_DEC,                         // page 2
    P_ENS_DEPTH, P_ENS_RATE, P_ENS_MIX, P_PH_RATE, P_PH_DEPTH, P_PH_FB, P_PH_MIX, P_VOL,                   // page 3
    P_SPLIT, P_VIB_DEPTH, P_VIB_RATE,                                                                      // page 4
    N_PARAMS
};
#define N_PAGES ((N_PARAMS + PARAMS_PER_PAGE - 1) / PARAMS_PER_PAGE)

struct ParamInfo { const char* label; const char* name; const char* cmd; uint8_t cc; };
static const ParamInfo PARAM_INFO[N_PARAMS] = {
    { "S16",  "Strings bass 16'",  "s16",    CC_S16 },
    { "CELL", "Strings cello 8'",  "cello",  CC_CELLO },
    { "VLA",  "Strings viola 8'",  "viola",  CC_VIOLA },
    { "VLN",  "Strings violin 4'", "violin", CC_VIOLIN },
    { "ATK",  "Strings attack",    "atk",    CC_ATTACK },
    { "REL",  "Release",           "rel",    CC_RELEASE },
    { "DET",  "Unison detune",     "det",    CC_DETUNE },
    { "TONE", "Tone",              "tone",   CC_TONE },
    { "BRSS", "Brass level",       "brass",  CC_BRASS },
    { "BRAT", "Brass swell time",  "bratk",  CC_BR_ATK },
    { "BRCT", "Brass cutoff",      "brcut",  CC_BR_CUT },
    { "BREN", "Brass swell depth", "brenv",  CC_BR_ENV },
    { "BSLV", "Bass level",        "bslev",  CC_SB_LVL },
    { "BSCT", "Bass cutoff",       "bscut",  CC_SB_CUT },
    { "BSEN", "Bass filter env",   "bsenv",  CC_SB_ENV },
    { "BSDC", "Bass filter decay", "bsdec",  CC_SB_DEC },
    { "DEPT", "Ensemble depth",    "edepth", CC_ENS_DEPTH },
    { "RATE", "Ensemble rate",     "erate",  CC_ENS_RATE },
    { "MIX",  "Ensemble mix",      "emix",   CC_ENS_MIX },
    { "PHRT", "Phaser rate",       "phrate", CC_PH_RATE },
    { "PHDP", "Phaser depth",      "phdepth",CC_PH_DEPTH },
    { "PHFB", "Phaser feedback",   "phfb",   CC_PH_FB },
    { "PHMX", "Phaser mix",        "phmix",  CC_PH_MIX },
    { "VOL",  "Volume",            "vol",    CC_MASTER_VOL },
    { "SPLT", "Bass split key",    "split",  CC_SPLIT },
    { "VIB",  "Vibrato depth",     "vib",    CC_VIB_DEPTH },
    { "VRT",  "Vibrato rate",      "vrate",  CC_VIB_RATE },
};

// ---- value mappings (shared by the engine and the display) -------------------
static inline float attackSeconds(uint8_t v)  { return 0.004f * powf(600.0f, v / 127.0f); }    // 4 ms .. 2.4 s
static inline float releaseSeconds(uint8_t v) { return 0.02f  * powf(300.0f, v / 127.0f); }    // 20 ms .. 6 s
static inline float swellSeconds(uint8_t v)   { return 0.01f  * powf(300.0f, v / 127.0f); }    // brass filter swell 10 ms .. 3 s
static inline float bassDecaySeconds(uint8_t v){ return 0.04f * powf(40.0f,  v / 127.0f); }   // 40 ms .. 1.6 s
static inline float vibHz(uint8_t v)          { return 0.5f   * powf(16.0f,  v / 127.0f); }    // 0.5 .. 8 Hz
static inline float ensHz(uint8_t v)          { return 0.15f  * powf(8.0f,   v / 127.0f); }    // 0.15 .. 1.2 Hz
static inline float phaserHz(uint8_t v)       { return 0.05f  * powf(160.0f, v / 127.0f); }    // 0.05 .. 8 Hz
static inline float detuneCents(uint8_t v)    { return v * (18.0f / 127.0f); }                 // 0 .. 18 cents
static inline float toneHz(uint8_t v)         { return 600.0f * powf(2.0f, v * (5.0f / 127.0f)); }   // 600 Hz .. 19 kHz
static inline int   cutIndex(int v)           { return v * 2; }                                // knob 0..127 -> table step 0..254

// ---- Patches: complete parameter sets ----------------------------------------
#define N_PATCHES 7
static const char* const PATCH_NAMES[N_PATCHES] = { "Omni strings", "Brass", "Strings+Brass", "Bass+Strings", "Synth bass", "Phase swirl", "Ensemble" };
static const uint8_t PATCHES[N_PATCHES][N_PARAMS] = {
    //  S16 CELL VLA VLN ATK REL DET TONE | BRSS BRAT BRCT BREN BSLV BSCT BSEN BSDC | DEPT RATE MIX PHRT PHDP PHFB PHMX VOL | SPLT VIB VRT
    {   40,  90,  70, 90,  70,  80, 50, 100,    0,  40,  60,  40,   0,  60,  40,  60,   100,  40, 110,  30,  90,  70,  80,  90,    0,  0, 60 },   // Omni strings: the big slow-phaser string sound
    {    0,   0,   0,  0,  20,  50, 30, 110,  110,  50,  50,  70,   0,  60,  40,  60,    60,  40,  60,   0,   0,   0,   0,  90,    0,  0, 60 },   // Brass: the filter swells open after the key
    {   20,  70,  50, 60,  50,  70, 40, 100,   90,  45,  55,  60,   0,  60,  40,  60,    90,  40,  90,  25,  80,  60,  70,  88,    0,  0, 60 },   // Strings + Brass
    {   30,  80,  60, 70,  60,  70, 45, 100,   60,  40,  55,  50, 100,  55,  60,  55,    90,  40, 100,  30,  80,  60,  60,  88,   48,  0, 60 },   // Bass + Strings: split at C3
    {    0,   0,   0,  0,  10,  60, 20, 110,    0,  40,  60,  40, 110,  40,  90,  45,     0,  40,   0,   0,   0,   0,   0,  92,  127,  0, 60 },   // Synth bass: bass section on the whole keyboard
    {   10,  80,  60, 80,  90, 100, 60, 105,   40,  70,  60,  60,   0,  60,  40,  60,   110,  25, 110,  50, 120, 100, 110,  85,    0, 20, 55 },   // Phase swirl: fast, deep phaser with feedback
    {   40,  90,  70, 90,  70,  80, 50, 100,    0,  40,  60,  40,   0,  60,  40,  60,   100,  40, 110,   0,   0,   0,   0,  90,    0,  0, 60 },   // Ensemble: strings with the chorus only
};

// ---- CC -> parameter ----------------------------------------------------------
static inline uint8_t paramForCC(uint8_t cc) {
    if (cc == CC_EXPRESSION) return P_VOL;
#if AKAI_REMAP
    switch (cc) {
        case AKAI_K1: return P_BRASS;   case AKAI_K2: return P_BR_CUT; case AKAI_K3: return P_SB_LVL; case AKAI_K4: return P_TONE;
        case AKAI_K5: return P_PH_MIX;  case AKAI_K6: return P_PH_RATE; case AKAI_K7: return P_VOL;   case AKAI_K8: return P_ENS_MIX;
        default: break;
    }
#endif
    for (uint8_t i = 0; i < N_PARAMS; i++) if (PARAM_INFO[i].cc == cc) return i;
    return 0xFF;
}
