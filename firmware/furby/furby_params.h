#pragma once
// ============================================================
//  furby_params.h  —  every user-facing parameter, in one table
//  (same pattern as the choir and the string machine: panel, MIDI, serial and patches all go through setParam())
// ============================================================
#include <stdint.h>
#include <math.h>
#include "config.h"
// your own ROM (tools/furby/build_rom.py or fetch_furbysounds.py writes it) wins over the demo ROM the repository ships
#if __has_include("furby_rom_user.h")
#include "furby_rom_user.h"
#else
#include "furby_rom.h"
#endif

// Order = joystick navigation order.
enum ParamId : uint8_t {
    P_BANK, P_PITCH, P_FLAT, P_MONO,                    // which page of sounds the keys play, pitch offset, flatten to a monotone, its pitch
    P_FORM, P_SPEED, P_BRIGHT, P_JITTER,                // formant shift, playback speed, EQ tilt, pitch jitter
    P_GATE, P_ATTACK, P_RELEASE, P_MODE, P_BEND,                // note behaviour: one-shot or gated, envelope; key mode (sounds / syllables / quote choir)
    P_BUZZ, P_BREATH,                                   // voiced buzz level, breath noise
    P_VIB_DEPTH, P_VIB_RATE,                            // vibrato
    P_ENS_DEPTH, P_ENS_RATE, P_ENS_MIX, P_ENS_SHIMMER,  // ensemble
    P_VOL,
    N_PARAMS
};
#define N_KNOBS  N_PARAMS    // every parameter has a knob

// Order must match GROUP_COL[] in lcd.cpp
enum ParamGroup : uint8_t { G_SEL, G_VOICE, G_ENV, G_SRC, G_MOD, G_ENS, G_OUT };
enum ParamFmt   : uint8_t { F_INT, F_SECONDS, F_HZ, F_SEMI, F_BANK, F_SPEED, F_GATE, F_PCT, F_MODE };

struct ParamInfo {
    const char* label;    // knob label (<= 4 chars)
    const char* name;     // name shown in the top bar
    const char* cmd;      // serial name:  set <cmd> <0-127>
    uint8_t     cc;       // primary MIDI CC
    uint8_t     group;
    uint8_t     col, row; // knob grid cell
    uint8_t     fmt;      // how the value is shown
};

static const ParamInfo PARAM_INFO[N_PARAMS] = {
    //  label   name              cmd       cc                group    col row fmt
    { "BANK", "Bank",           "bank",   CC_BANK,         G_SEL,   0, 0, F_BANK },
    { "PITC", "Pitch",          "pitch",  CC_PITCH,        G_SEL,   1, 0, F_SEMI },
    { "FLAT", "Flatten Pitch",  "flat",   CC_FLAT,         G_SEL,   2, 0, F_PCT },
    { "MONO", "Monotone Pitch", "mono",   CC_MONO,         G_SEL,   3, 0, F_HZ },
    { "FORM", "Formant Shift",  "form",   CC_FORMANT,      G_VOICE, 0, 1, F_SEMI },
    { "SPED", "Speed",          "speed",  CC_SPEED,        G_VOICE, 1, 1, F_SPEED },
    { "BRIT", "Brightness",     "bright", CC_BRIGHT,       G_VOICE, 2, 1, F_INT },
    { "JITT", "Pitch Jitter",   "jitter", CC_JITTER,       G_VOICE, 3, 1, F_PCT },
    { "GATE", "Key Mode",       "gate",   CC_GATE,         G_ENV,   0, 2, F_GATE },
    { "ATK",  "Attack",         "atk",    CC_ATTACK,       G_ENV,   1, 2, F_SECONDS },
    { "REL",  "Release",        "rel",    CC_RELEASE,      G_ENV,   2, 2, F_SECONDS },
    { "MODE", "Key Mode",       "mode",   CC_MODE,         G_SEL,   3, 2, F_MODE },
    { "BNDR", "Circuit Bender", "bender", CC_BENDER,       G_MOD,   5, 2, F_PCT },
    { "BUZZ", "Buzz Level",     "buzz",   CC_BUZZ,         G_SRC,   4, 0, F_PCT },
    { "BRTH", "Breath Noise",   "breath", CC_BREATH,       G_SRC,   5, 0, F_PCT },
    { "VIB",  "Vibrato Depth",  "vib",    CC_VIB_DEPTH,    G_MOD,   6, 0, F_INT },
    { "VRT",  "Vibrato Rate",   "vrate",  CC_VIB_RATE,     G_MOD,   7, 0, F_HZ },
    { "DEPT", "Ensemble Depth", "edepth", CC_ENS_DEPTH,    G_ENS,   4, 1, F_INT },
    { "RATE", "Ensemble Rate",  "erate",  CC_ENS_RATE,     G_ENS,   5, 1, F_HZ },
    { "MIX",  "Ensemble Mix",   "emix",   CC_ENS_MIX,      G_ENS,   6, 1, F_INT },
    { "SHIM", "Ensemble Shimmer","eshim", CC_ENS_SHIMMER,  G_ENS,   7, 1, F_INT },
    { "VOL",  "Volume",         "vol",    CC_MASTER_VOL,   G_OUT,   4, 2, F_INT },
};

// ---- value mappings (shared by the engine and the display) -------------------
#define FURBY_BANKS   ((FURBY_N_UNITS + BANK_KEYS - 1) / BANK_KEYS)        // pages of sounds (keys play whole sounds)
#define FURBY_SEG_BANKS ((FURBY_N_SEGS + BANK_KEYS - 1) / BANK_KEYS)       // pages of syllables
static inline int   bankIndexN(uint8_t v, int n){ int b = (int)v * n / 128; return b >= n ? n - 1 : b; }
static inline int   bankIndex(uint8_t v)        { return bankIndexN(v, FURBY_BANKS); }
// key modes: what a key does
enum KeyMode : uint8_t { M_SOUNDS = 0, M_SYLLABLES = 1, M_CHOIR = 2 };
static inline uint8_t modeOf(uint8_t v)         { return v < 43 ? M_SOUNDS : v < 85 ? M_SYLLABLES : M_CHOIR; }
static inline const char* modeName(uint8_t m)   { return m == M_SOUNDS ? "sounds" : m == M_SYLLABLES ? "syllables" : "choir"; }
static inline int   quoteInPage(uint8_t v)      { return (int)v * BANK_KEYS / 128; }                    // choir mode: MONO knob = which sound of the page
static inline float pitchSemitones(uint8_t v)   { return ((float)v - 64.0f) * (24.0f / 63.0f); }   // -24 .. +24, 64 = as recorded
static inline float formSemitones(uint8_t v)    { return ((float)v - 64.0f) * (12.0f / 63.0f); }   // -12 .. +12, 64 = as recorded
static inline float monoHz(uint8_t v)           { return 80.0f * powf(2.0f, v * (2.5f / 127.0f)); }  // 80 .. 453 Hz
static inline float speedFactor(uint8_t v)      { return powf(2.0f, ((float)v - 64.0f) / 64.0f); }   // 0.5x .. 2x, 64 = 1x
static inline float brightDb(uint8_t v)         { return v * (12.0f / 127.0f) - 3.0f; }              // high shelf -3 .. +9 dB, 64 = +3 (the measured correction)
static inline float jitterFrac(uint8_t v)       { return v * (NOISE_JITTER_MAX / 127.0f); }
static inline float attackSeconds(uint8_t v)    { return 0.002f * powf(200.0f, v / 127.0f); }          // 2 ms .. 0.4 s
static inline float releaseSeconds(uint8_t v)   { return 0.02f  * powf(300.0f, v / 127.0f); }          // 20 ms .. 6 s
static inline float vibHz(uint8_t v)            { return 0.5f   * powf(16.0f,  v / 127.0f); }          // 0.5 .. 8 Hz
static inline float ensHz(uint8_t v)            { return 0.15f  * powf(8.0f,   v / 127.0f); }          // 0.15 .. 1.2 Hz
static inline bool  gated(uint8_t v)            { return v >= 64; }

// ---- Patches: complete parameter sets ----------------------------------------
#define N_PATCHES 9
static const char* const PATCH_NAMES[N_PATCHES] = { "Furby", "Robot", "Deep", "Chipmunk", "Choir", "Whisper", "Syllable", "FurChoir", "Bender" };
static const uint8_t PATCHES[N_PATCHES][N_PARAMS] = {
    // BANK PITC FLAT MONO | FORM SPED BRIT JITT | GATE ATK REL MODE BNDR | BUZZ BRTH | VIB VRT | DEPT RATE MIX SHIM | VOL
    {   0,  64,   0,  64,  64,  64,  64,  25,   0,   0,  30,   0,   0, 127,   0,   0,  60,  60,  40,  40,  40, 100 },  // Furby: as recorded, one-shot
    {   0,  64, 127,  70,  64,  64,  64,   0,   0,   0,  30,   0,   0, 127,   0,   0,  60,  40,  40,  60,  40, 100 },  // Robot: flat monotone
    {   0,  40,   0,  64,  44,  54,  64,  25,   0,   0,  30,   0,   0, 127,   0,   0,  60,  40,  40,  50,  40, 100 },  // Deep: lower pitch and formants, slower
    {   0, 100,   0,  64,  98,  84,  70,  25,   0,   0,  30,   0,   0, 127,   0,   0,  60,  30,  40,  30,  40, 100 },  // Chipmunk: higher, faster
    {   0,  64, 127,  90,  64,  64,  64,  15, 127,  60,  90,   0,   0, 127,   0,  40,  70,  90,  40, 100,  70, 100 },  // Choir: monotone, gated, slow envelope, ensemble
    {   0,  64,   0,  64,  64,  64,  64,   0,   0,  10,  60,   0,   0,   0, 127,   0,  60,  30,  40,  40,  40, 110 },  // Whisper: no buzz, breath only
    {   0,  64,   0,  64,  64,  64,  64,  15,   0,   0,  40,  64,   0, 127,   0,   0,  60,  50,  40,  40,  40, 100 },  // Syllable: one syllable per key (what the sounds are made of)
    {   0,  64,  90,  64,  64,  64,  64,  15, 127,  40,  80, 127,   0, 127,   0,  30,  70,  90,  40, 100,  70, 100 },  // FurChoir: a quote, played from the keys
    {   0,  64,   0,  64,  64,  64,  64,  15,   0,   0,  30,   0,  100, 127,   0,   0,  60,  60,  40,  40,  40, 100 },  // Bender: circuit-bent; the pitch wheel detunes up to +-2 octaves and glitches
};

// ---- CC -> parameter ----------------------------------------------------------
static inline uint8_t paramForCC(uint8_t cc) {
    if (cc == CC_EXPRESSION) return P_VOL;
#if AKAI_REMAP
    switch (cc) {
        case AKAI_K1: return P_BANK;
        case AKAI_K2: return P_PITCH;
        case AKAI_K3: return P_FLAT;
        case AKAI_K4: return P_FORM;
        case AKAI_K5: return P_SPEED;
        case AKAI_K6: return P_BREATH;
        case AKAI_K7: return P_VOL;
        case AKAI_K8: return P_BEND;       // the circuit bender (the ensemble mix keeps CC93)
        default: break;
    }
#endif
    for (uint8_t i = 0; i < N_PARAMS; i++)
        if (PARAM_INFO[i].cc == cc) return i;
    return 0xFF;
}
