#pragma once
// ============================================================
//  choir_params.h  —  every user-facing parameter, in one table, plus the vowel data
//  (same pattern as the string machine: panel, MIDI, serial and patches all go through setParam())
// ============================================================
#include <stdint.h>
#include <math.h>
#include "config.h"

// Order = joystick navigation order (grouped, not strictly row-major).
enum ParamId : uint8_t {
    P_VOWEL, P_VOICE, P_SIZE, P_BW,                      // what is sung: vowel A-E-I-O-U, voice type, formant shift, bandwidth
    P_BUZZ, P_BREATH, P_TILT, P_SUB, P_DETUNE,           // the source: voiced level, breath noise, brightness, sub-octave, unison
    P_TALK, P_TALK_RATE, P_TALK_GLIDE,                   // chatter: random vowels, how fast, how smoothly
    P_ATTACK, P_RELEASE, P_VIB_DEPTH, P_VIB_RATE,        // note envelope + vibrato
    P_ENS_DEPTH, P_ENS_RATE, P_ENS_MIX, P_ENS_SHIMMER,   // ensemble
    P_VOL,
    N_PARAMS
};
#define N_KNOBS  N_PARAMS    // every parameter has a knob

// Order must match GROUP_COL[] in lcd.cpp
enum ParamGroup : uint8_t { G_VOWEL, G_SRC, G_TALK, G_ENV, G_MOD, G_ENS, G_OUT };
enum ParamFmt   : uint8_t { F_INT, F_SECONDS, F_HZ, F_CENTS, F_VOWEL, F_VOICE, F_SEMI };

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
    { "VOWL", "Vowel",          "vowel",  CC_VOWEL,        G_VOWEL, 0, 0, F_VOWEL },
    { "VOIC", "Voice",          "voice",  CC_VOICE,        G_VOWEL, 1, 0, F_VOICE },
    { "SIZE", "Formant Shift",  "size",   CC_SIZE,         G_VOWEL, 2, 0, F_SEMI },
    { "BW",   "Bandwidth",      "bw",     CC_BANDWIDTH,    G_VOWEL, 3, 0, F_INT },
    { "BUZZ", "Voiced Level",   "buzz",   CC_BUZZ,         G_SRC,   0, 1, F_INT },
    { "BRTH", "Breath Noise",   "breath", CC_BREATH,       G_SRC,   1, 1, F_INT },
    { "TILT", "Brightness",     "tilt",   CC_TILT,         G_SRC,   2, 1, F_HZ },
    { "SUB",  "Sub Octave",     "sub",    CC_SUB,          G_SRC,   3, 1, F_INT },
    { "DET",  "Unison Detune",  "det",    CC_DETUNE,       G_SRC,   3, 2, F_CENTS },
    { "TALK", "Talk Amount",    "talk",   CC_TALK,         G_TALK,  0, 2, F_INT },
    { "TRTE", "Talk Rate",      "trate",  CC_TALK_RATE,    G_TALK,  1, 2, F_HZ },
    { "GLID", "Talk Glide",     "glide",  CC_TALK_GLIDE,   G_TALK,  2, 2, F_SECONDS },
    { "ATK",  "Attack",         "atk",    CC_ATTACK,       G_ENV,   4, 0, F_SECONDS },
    { "REL",  "Release",        "rel",    CC_RELEASE,      G_ENV,   5, 0, F_SECONDS },
    { "VIB",  "Vibrato Depth",  "vib",    CC_VIB_DEPTH,    G_MOD,   6, 0, F_INT },
    { "VRT",  "Vibrato Rate",   "vrate",  CC_VIB_RATE,     G_MOD,   7, 0, F_HZ },
    { "DEPT", "Ensemble Depth", "edepth", CC_ENS_DEPTH,    G_ENS,   4, 1, F_INT },
    { "RATE", "Ensemble Rate",  "erate",  CC_ENS_RATE,     G_ENS,   5, 1, F_HZ },
    { "MIX",  "Ensemble Mix",   "emix",   CC_ENS_MIX,      G_ENS,   6, 1, F_INT },
    { "SHIM", "Ensemble Shimmer","eshim", CC_ENS_SHIMMER,  G_ENS,   7, 1, F_INT },
    { "VOL",  "Volume",         "vol",    CC_MASTER_VOL,   G_OUT,   4, 2, F_INT },
};

// ---- value mappings (shared by the engine and the display) -------------------
static inline float vowelPos(uint8_t v)       { return v * (4.0f / 127.0f); }      // 0 = A, 1 = E, 2 = I, 3 = O, 4 = U
static inline float voicePos(uint8_t v)       { return v * (3.0f / 127.0f); }      // 0 = bass, 1 = tenor, 2 = alto, 3 = soprano
static inline float sizeSemitones(uint8_t v)  { return ((float)v - 64.0f) * (12.0f / 127.0f); }   // -6 .. +6, 64 = unchanged
static inline float attackSeconds(uint8_t v)  { return 0.004f * powf(600.0f, v / 127.0f); }   // 4 ms .. 2.4 s
static inline float releaseSeconds(uint8_t v) { return 0.02f  * powf(300.0f, v / 127.0f); }   // 20 ms .. 6 s
static inline float glideSeconds(uint8_t v)   { return 0.004f * powf(250.0f, v / 127.0f); }   // 4 ms .. 1 s
static inline float vibHz(uint8_t v)          { return 0.5f   * powf(16.0f,  v / 127.0f); }   // 0.5 .. 8 Hz
static inline float talkHz(uint8_t v)         { return 0.3f   * powf(40.0f,  v / 127.0f); }   // 0.3 .. 12 Hz
static inline float ensHz(uint8_t v)          { return 0.15f  * powf(8.0f,   v / 127.0f); }   // 0.15 .. 1.2 Hz
static inline float detuneCents(uint8_t v)    { return v * (18.0f / 127.0f); }                // 0 .. 18 cents
static inline float tiltHz(uint8_t v)         { return 300.0f * powf(2.0f, v * (5.0f / 127.0f)); }   // source low-pass, 300 Hz .. 9.6 kHz

// ---- the vowels ------------------------------------------------------------------
//  Five formants per vowel (centre Hz, level dB re F1, bandwidth Hz) for four voice types,
//  after the widely used table of the Csound manual (soprano / alto / tenor / bass, vowels a e i o u).
//  The knobs interpolate between neighbouring vowels and voice types.
struct FormantRow { float hz, db, bw; };
#define N_VOICE_TYPES 4
#define N_VOWELS      5
// index: [voice type: bass, tenor, alto, soprano][vowel: a e i o u][formant 1..5]
static const FormantRow FORMANT_TAB[N_VOICE_TYPES][N_VOWELS][N_FORMANTS] = {
  { // bass
    {{600,0,60},{1040,-7,70},{2250,-9,110},{2450,-9,120},{2750,-20,130}},      // a
    {{400,0,40},{1620,-12,80},{2400,-9,100},{2800,-12,120},{3100,-18,120}},    // e
    {{250,0,60},{1750,-30,90},{2600,-16,100},{3050,-22,120},{3340,-28,120}},   // i
    {{400,0,40},{750,-11,80},{2400,-21,100},{2600,-20,120},{2900,-40,120}},    // o
    {{350,0,40},{600,-20,60},{2400,-32,100},{2675,-28,120},{2950,-36,120}},    // u
  },
  { // tenor
    {{650,0,80},{1080,-6,90},{2650,-7,120},{2900,-8,130},{3250,-22,140}},
    {{400,0,70},{1700,-14,80},{2600,-12,100},{3200,-14,120},{3580,-20,120}},
    {{290,0,40},{1870,-15,90},{2800,-18,100},{3250,-20,120},{3540,-30,120}},
    {{400,0,40},{800,-10,80},{2600,-12,100},{2800,-12,120},{3000,-26,120}},
    {{350,0,40},{600,-20,60},{2700,-17,100},{2900,-14,120},{3300,-26,120}},
  },
  { // alto
    {{800,0,80},{1150,-4,90},{2800,-20,120},{3500,-36,130},{4950,-60,140}},
    {{400,0,60},{1600,-24,80},{2700,-30,120},{3300,-35,150},{4950,-60,200}},
    {{350,0,50},{1700,-20,100},{2700,-30,120},{3700,-36,150},{4950,-60,200}},
    {{450,0,70},{800,-9,80},{2830,-16,100},{3500,-28,130},{4950,-55,135}},
    {{325,0,50},{700,-12,60},{2530,-30,170},{3500,-40,180},{4950,-64,200}},
  },
  { // soprano
    {{800,0,80},{1150,-6,90},{2900,-32,120},{3900,-20,130},{4950,-50,140}},
    {{350,0,60},{2000,-20,100},{2800,-15,120},{3600,-40,150},{4950,-56,200}},
    {{270,0,60},{2140,-12,90},{2950,-26,100},{3900,-26,120},{4950,-44,120}},
    {{450,0,70},{800,-11,80},{2830,-22,100},{3800,-22,130},{4950,-50,135}},
    {{325,0,50},{700,-16,60},{2700,-35,170},{3800,-40,180},{4950,-60,200}},
  },
};
// Loudness trim per [voice type][vowel], calibrated by tests/choir/calibrate_trims.py so that every vowel is equally loud
// (mean over the singing range) with the formant levels above.
static const float VOWEL_TRIM[N_VOICE_TYPES][N_VOWELS] = {
    { 1.835f, 1.158f, 0.926f, 1.141f, 1.958f },
    { 1.832f, 0.646f, 1.102f, 0.677f, 1.330f },
    { 1.274f, 0.667f, 1.024f, 0.992f, 0.991f },
    { 1.058f, 1.112f, 0.764f, 1.145f, 1.454f },
};

// ---- Patches: complete parameter sets ----------------------------------------
#define N_PATCHES 6
static const char* const PATCH_NAMES[N_PATCHES] = { "Ah Choir", "Oo Pad", "Bass Choir", "Robot Talk", "Whisper", "Vowel Lead" };
static const uint8_t PATCHES[N_PATCHES][N_PARAMS] = {
    // VOWL VOIC SIZE BW | BUZZ BRTH TILT SUB DET | TALK TRTE GLID | ATK REL VIB VRT | DEPT RATE MIX SHIM | VOL
    {    0,  100,  64, 64,   127,  12,  60,  0,  40,    0,  60,  60,   80,  85,  30,  70,    90,  40, 100,  70,   90 },  // Ah Choir: the classic sustained "aah"
    {  127,   90,  64, 64,   127,  20,  45, 30,  35,    0,  60,  60,  100, 100,  20,  65,   100,  35, 110,  60,   79 },  // Oo Pad: dark, slow, with a sub octave
    {   40,    8,  50, 70,   127,  10,  50, 70,  30,    0,  60,  60,   60,  70,  10,  60,    60,  30,  80,  50,   84 },  // Bass Choir: low voices, vowel between e and a
    {   60,   40,  64, 60,   127,   8,  75,  0,   0,  110,  75,  30,    5,  40,   0,  60,    30,  30,  40,  30,   66 },  // Robot Talk: random vowels at about 3 Hz
    {   60,   64,  64, 55,     0, 120,  70,  0,   0,   40,  55,  40,   30,  60,   0,  60,    50,  30,  50,  40,   93 },  // Whisper: breath noise only, through the vowels
    {   30,  110,  70, 70,   127,   6,  85,  0,  25,    0,  60,  60,   20,  50,  50,  75,    45,  40,  45,  40,   79 },  // Vowel Lead: soprano, vibrato, a little ensemble
};

// ---- CC -> parameter ----------------------------------------------------------
static inline uint8_t paramForCC(uint8_t cc) {
    if (cc == CC_EXPRESSION) return P_VOL;
#if AKAI_REMAP
    switch (cc) {
        case AKAI_K1: return P_VOWEL;
        case AKAI_K2: return P_VOICE;
        case AKAI_K3: return P_BREATH;
        case AKAI_K4: return P_TALK;
        case AKAI_K5: return P_ATTACK;
        case AKAI_K6: return P_RELEASE;
        case AKAI_K7: return P_VOL;
        case AKAI_K8: return P_ENS_MIX;
        default: break;
    }
#endif
    for (uint8_t i = 0; i < N_PARAMS; i++)
        if (PARAM_INFO[i].cc == cc) return i;
    return 0xFF;
}
