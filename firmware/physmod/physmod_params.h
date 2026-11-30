#pragma once
// ============================================================
//  physmod_params.h  —  the sixteen knobs, the ten patches and the value mappings
//
//  Page 1 shapes the instrument (what a knob does depends on the model, see the table in the README), page 2 is the effects chain
//  shared with the piano and the DX7. Every knob is 0..127. A patch loads the model and the first seven knobs; VOL and the
//  effects are left alone, so a change of patch does not change the loudness or the room.
// ============================================================
#include <stdint.h>
#include <math.h>
#include "config.h"

enum Model : uint8_t { M_PIANO, M_WURLY, M_RHODES, M_CLAV, N_MODELS };
static const char* const MODEL_NAME[N_MODELS] = { "Piano", "Wurlitzer", "Rhodes", "Clavinet" };

enum ParamId : uint8_t { P_HARD, P_DECAY, P_TONE, P_POS, P_DETU, P_INHA, P_BARK, P_VOL,            // page 1: the instrument
                         P_WAH, P_WPOS, P_WLFO, P_TREM, P_TRATE, P_CHOR, P_REV, P_RSIZE,           // page 2: the effects (same as the piano)
                         N_PARAMS };
#define PARAMS_PER_PAGE 8
struct ParamInfo { const char* label; const char* name; const char* cmd; uint8_t cc; };
static const ParamInfo PARAM_INFO[N_PARAMS] = {
    { "HARD", "Hammer hardness", "hard",   73 },     // CC1 (the mod wheel) is mapped to it as well, see paramForCC
    { "DECY", "Decay time",      "decay",  72 },
    { "TONE", "Tone",            "tone",   74 },
    { "POS",  "Position",        "pos",    75 },
    { "DETU", "Detune",          "detune", 21 },
    { "INHA", "Inharmonicity",   "inharm", 22 },
    { "BARK", "Bark / body",     "bark",   23 },
    { "VOL",  "Volume",          "vol",     7 },
    { "WAH",  "Wah",             "wah",    80 },
    { "WPOS", "Wah pedal",       "wpos",   11 },
    { "WLFO", "Wah auto",        "wlfo",   81 },
    { "TREM", "Trem / pan",      "trem",   82 },
    { "TRAT", "Trem rate",       "trate",  83 },
    { "CHOR", "Chorus",          "chor",   93 },
    { "REV",  "Reverb",          "rev",    91 },
    { "RSIZ", "Reverb time",     "rsize",  84 },
};
static const uint8_t PARAM_DEFAULT[N_PARAMS] = { 64, 70, 64, 50, 40, 64, 40, 100,   0, 64, 0, 64, 64, 0, 0, 64 };

struct Preset { const char* name; uint8_t model; uint8_t v[7]; };          // v = HARD DECAY TONE POS DETU INHA BARK
#define N_PRESETS 10
static const Preset PRESETS[N_PRESETS] = {
    { "Grand",        M_PIANO,  {  64,  70,  64,  50,  40,  64,  40 } },
    { "Bright grand", M_PIANO,  {  92,  64,  92,  48,  40,  64,  30 } },
    { "Upright",      M_PIANO,  {  76,  46,  56,  40,  84,  84,  70 } },
    { "Honky-tonk",   M_PIANO,  {  88,  52,  76,  44, 124,  70,  60 } },
    { "Wurly 200A",   M_WURLY,  {  56,  64,  64,  64,   0,  64,  52 } },
    { "Wurly bark",   M_WURLY,  {  96,  56,  80,  80,  10,  64, 104 } },
    { "Rhodes Mk I",  M_RHODES, {  60,  70,  64,  64,  40,  64,  48 } },
    { "Rhodes bell",  M_RHODES, { 100,  78, 100,  90,  64,  76,  72 } },
    { "Clav D6",      M_CLAV,   {  96,  64,  78,  50,   0,  20,  60 } },
    { "Clav funk",    M_CLAV,   { 110,  40, 105,  80,   0,  16, 100 } },
};

// ---- value mappings (all on core 0) ---------------------------------------------------------------------------------
static inline float volGainOf(uint8_t v)  { const float f = v / 127.0f; return f * f * OUT_GAIN; }
static inline float detuneCentsOf(uint8_t v) { const float f = v / 127.0f; return 12.0f * f * f; }          // spread of the unison strings: 0 .. 12 cents (64 = 3 cents)
static inline float inharmScaleOf(uint8_t v) { return powf(2.0f, ((float)v - 64.0f) * (1.0f / 16.0f)); }     // x1/16 .. x15 of the physical stiffness of the string

static inline uint8_t paramForCC(uint8_t cc) {
#if AKAI_REMAP
    switch (cc) {
        case AKAI_K1: return P_HARD; case AKAI_K2: return P_DECAY; case AKAI_K3: return P_TONE; case AKAI_K4: return P_POS;
        case AKAI_K5: return P_DETU; case AKAI_K6: return P_BARK;  case AKAI_K7: return P_VOL;  case AKAI_K8: return P_REV;
        default: break;
    }
#endif
    for (uint8_t i = 0; i < N_PARAMS; i++) if (PARAM_INFO[i].cc == cc) return i;
    return 0xFF;
}
