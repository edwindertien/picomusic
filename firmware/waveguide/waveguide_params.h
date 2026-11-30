#pragma once
// ============================================================
//  waveguide_params.h  —  the sixteen knobs, the ten patches (plucked and bowed strings) and the value mappings
//
//  Page 1 shapes the instrument (what a knob does depends on the model, see the table in the README), page 2 is the effects chain
//  shared with the piano and the DX7. Every knob is 0..127. A patch loads the model and the first seven knobs; VOL and the
//  effects are left alone, so a change of patch does not change the loudness or the room.
// ============================================================
#include <stdint.h>
#include <math.h>
#include "config.h"

enum Model : uint8_t { M_PLUCK, M_BOW, N_MODELS };
static const char* const MODEL_NAME[N_MODELS] = { "Plucked string", "Bowed string" };

enum ParamId : uint8_t { P_HARD, P_DECAY, P_TONE, P_POS, P_ATTACK, P_BODY, P_NOISE, P_VOL,          // page 1: the instrument
                         P_WAH, P_WPOS, P_WLFO, P_TREM, P_TRATE, P_CHOR, P_REV, P_RSIZE,           // page 2: the effects (same as the piano)
                         N_PARAMS };
#define PARAMS_PER_PAGE 8
struct ParamInfo { const char* label; const char* name; const char* cmd; uint8_t cc; };
//  what the first seven knobs do:   PLUCKED                             BOWED
//     HARD   pick hardness (bright / soft)         bow pressure (the mod wheel = CC1 moves it live)
//     DECY   decay time of the string (T60)        release time (the bow leaves the string)
//     TONE   string brightness (loop loss)          string brightness
//     POS    pick position (comb)                   bow position (near the bridge: bright, raspy)
//     ATCK   pick noise ("scratch")                 bow attack time (how fast the stroke starts)
//     BODY   body resonance                         body resonance
//     NOIS   string noise                           bow noise (rosin hiss)
static const ParamInfo PARAM_INFO[N_PARAMS] = {
    { "HARD", "Pick/bow press", "hard",   73 },     // CC1 (the mod wheel) is mapped to it as well, see paramForCC
    { "DECY", "Decay/release",    "decay",  72 },
    { "TONE", "Tone",                "tone",   74 },
    { "POS",  "Pick/bow pos", "pos",    75 },
    { "ATCK", "Attack/scratch", "attack", 21 },
    { "BODY", "Body",      "body",   22 },
    { "NOIS", "String noise",  "noise",  23 },
    { "VOL",  "Volume",              "vol",     7 },
    { "WAH",  "Wah",                 "wah",    80 },
    { "WPOS", "Wah pedal",           "wpos",   11 },
    { "WLFO", "Wah auto",            "wlfo",   81 },
    { "TREM", "Trem / pan",          "trem",   82 },
    { "TRAT", "Trem rate",           "trate",  83 },
    { "CHOR", "Chorus",              "chor",   93 },
    { "REV",  "Reverb",              "rev",    91 },
    { "RSIZ", "Reverb time",         "rsize",  84 },
};
static const uint8_t PARAM_DEFAULT[N_PARAMS] = { 64, 70, 64, 40, 40, 60, 30, 100,   0, 64, 0, 64, 64, 0, 40, 64 };

struct Preset { const char* name; uint8_t model; uint8_t v[7]; };          // v = HARD DECAY TONE POS ATTACK BODY NOISE
#define N_PRESETS 10
static const Preset PRESETS[N_PRESETS] = {
    { "Nylon guitar",  M_PLUCK, {  40,  60,  46,  40,  20,  80,  20 } },
    { "Steel guitar",  M_PLUCK, {  84,  74,  96,  36,  30,  80,  26 } },
    { "Harp",          M_PLUCK, {  50,  88,  84,  16,  10,  60,  10 } },
    { "Banjo",         M_PLUCK, { 110,  34, 110,  12,  60,  40,  40 } },
    { "Pluck bass",    M_PLUCK, {  36,  80,  30,  50,  10,  70,  10 } },
    { "Violin",        M_BOW,   {  70,  50,  84,  20,  30,  90,  26 } },
    { "Cello",         M_BOW,   {  60,  56,  60,  26,  44,  96,  22 } },
    { "Double bass",   M_BOW,   {  56,  60,  44,  30,  60,  90,  18 } },
    { "Bowed pad",     M_BOW,   {  40, 100,  70,  36, 110,  70,  10 } },
    { "Scratchy bow",  M_BOW,   { 110,  30, 120,  10,  16,  80, 100 } },
};

// ---- value mappings (all on core 0) ---------------------------------------------------------------------------------
static inline float volGainOf(uint8_t v)  { const float f = v / 127.0f; return f * f * OUT_GAIN; }

static inline uint8_t paramForCC(uint8_t cc) {
#if AKAI_REMAP
    switch (cc) {
        case AKAI_K1: return P_HARD; case AKAI_K2: return P_DECAY; case AKAI_K3: return P_TONE; case AKAI_K4: return P_POS;
        case AKAI_K5: return P_ATTACK; case AKAI_K6: return P_BODY;  case AKAI_K7: return P_VOL;  case AKAI_K8: return P_REV;
        default: break;
    }
#endif
    for (uint8_t i = 0; i < N_PARAMS; i++) if (PARAM_INFO[i].cc == cc) return i;
    return 0xFF;
}
