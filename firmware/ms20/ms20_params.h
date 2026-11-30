#pragma once
// ============================================================
//  ms20_params.h  —  parameters, value mappings, patches, demo patterns
//
//  34 parameters on two knob pages (OSC, FILT). Every knob is 0..127. Mapping functions are shared by the voice, the
//  display and the tests.
// ============================================================
#include <stdint.h>
#include <math.h>
#include "config.h"

enum ParamId : uint8_t {
    // OSC page: oscillators, mixer, modulation generator
    P_WAV1, P_PW, P_OCT1, P_WAV2, P_OCT2, P_PIT2, P_MIX1, P_MIX2,
    P_NOISE, P_MGR, P_MGW, P_MPIT, P_MPW, P_MFIL, P_E1P, P_PORT,
    // FILT page: filters, envelopes, play
    P_HPF, P_HPK, P_LPF, P_LPK, P_KEY, P_E1L, P_E1H, P_GATE,
    P_E1D, P_E1A, P_E1R, P_E2A, P_E2D, P_E2S, P_E2R, P_VOL,
    P_TEMPO, P_SWING,
    N_PARAMS
};
enum ParamGroup : uint8_t { G_OSC, G_MIX, G_FILT, G_FENV, G_AENV, G_PLAY };      // colour order, see lcd.cpp
enum ParamFmt   : uint8_t { F_INT, F_WAV1, F_WAV2, F_MGW, F_OCT, F_SEMI, F_GLIDE, F_HZ, F_PCT, F_PEAK, F_BIPO, F_BIPS, F_MGHZ, F_TIME, F_ATTK, F_BPM };
struct ParamInfo { const char* label; const char* name; const char* cmd; uint8_t cc, group, page, col, row, fmt; };
static const ParamInfo PARAM_INFO[N_PARAMS] = {
    //  label   name              cmd      cc  group    page col row fmt
    { "WAV1", "VCO1 wave",     "wav1",   14, G_OSC,  0, 0, 0, F_WAV1 },
    { "PW",   "Pulse width",   "pw",     15, G_OSC,  0, 1, 0, F_PCT  },
    { "OCT1", "VCO1 octave",   "oct1",   16, G_OSC,  0, 2, 0, F_OCT  },
    { "WAV2", "VCO2 wave",     "wav2",   17, G_OSC,  0, 3, 0, F_WAV2 },
    { "OCT2", "VCO2 octave",   "oct2",   18, G_OSC,  0, 4, 0, F_OCT  },
    { "PIT2", "VCO2 pitch",    "pit2",   19, G_OSC,  0, 5, 0, F_SEMI },
    { "MIX1", "VCO1 level",    "mix1",   20, G_MIX,  0, 6, 0, F_INT  },
    { "MIX2", "VCO2 level",    "mix2",   21, G_MIX,  0, 7, 0, F_INT  },
    { "NOIS", "Noise level",   "noise",  22, G_MIX,  0, 0, 1, F_INT  },
    { "MG-R", "MG rate",       "mgr",    23, G_OSC,  0, 1, 1, F_MGHZ },
    { "MG-W", "MG wave",       "mgw",    24, G_OSC,  0, 2, 1, F_MGW  },
    { "M>P",  "MG to pitch",   "mpit",   25, G_OSC,  0, 3, 1, F_SEMI },
    { "M>PW", "MG to pw",      "mpw",    26, G_OSC,  0, 4, 1, F_PCT  },
    { "M>F",  "MG to filters", "mfil",   27, G_OSC,  0, 5, 1, F_OCT  },
    { "E1>P", "EG1 to pitch",  "e1p",    60, G_FENV, 0, 6, 1, F_BIPS },
    { "PORT", "Portamento",    "port",    5, G_PLAY, 0, 7, 1, F_GLIDE},
    { "HPF",  "HPF cutoff",    "hpf",    29, G_FILT, 1, 0, 0, F_HZ   },
    { "HPK",  "HPF peak",      "hpk",    30, G_FILT, 1, 1, 0, F_PEAK },
    { "LPF",  "LPF cutoff",    "lpf",    74, G_FILT, 1, 2, 0, F_HZ   },
    { "LPK",  "LPF peak",      "lpk",    71, G_FILT, 1, 3, 0, F_PEAK },
    { "KEY",  "Key track",     "key",    31, G_FILT, 1, 4, 0, F_PCT  },
    { "E1>L", "EG1 to LPF",    "e1l",    32, G_FENV, 1, 5, 0, F_BIPO },
    { "E1>H", "EG1 to HPF",    "e1h",    33, G_FENV, 1, 6, 0, F_BIPO },
    { "GATE", "Gate length",   "gate",   55, G_PLAY, 1, 7, 0, F_PCT  },
    { "E1-D", "EG1 delay",     "e1d",    35, G_FENV, 1, 0, 1, F_TIME },
    { "E1-A", "EG1 attack",    "e1a",    52, G_FENV, 1, 1, 1, F_ATTK },
    { "E1-R", "EG1 release",   "e1r",    53, G_FENV, 1, 2, 1, F_TIME },
    { "E2-A", "EG2 attack",    "e2a",    73, G_AENV, 1, 3, 1, F_ATTK },
    { "E2-D", "EG2 decay",     "e2d",    75, G_AENV, 1, 4, 1, F_TIME },
    { "E2-S", "EG2 sustain",   "e2s",    54, G_AENV, 1, 5, 1, F_PCT  },
    { "E2-R", "EG2 release",   "e2r",    72, G_AENV, 1, 6, 1, F_TIME },
    { "VOL",  "Volume",        "vol",     7, G_PLAY, 1, 7, 1, F_INT  },
    { "BPM",  "Tempo",         "tempo",  57, G_PLAY, 1, 0, 2, F_BPM  },
    { "SWNG", "Swing",         "swing",  58, G_PLAY, 1, 1, 2, F_PCT  },
};

// ---- value mappings (0..127 -> physical) ---------------------------------------------------------
static inline int   wav1Of(uint8_t v)    { return (v * 4) >> 7; }                       // 0 saw, 1 triangle, 2 square, 3 pulse (width = PW)
static inline int   wav2Of(uint8_t v)    { return (v * 4) >> 7; }                       // 0 saw, 1 square, 2 triangle, 3 ring modulator (VCO1 x VCO2)
static inline int   mgWavOf(uint8_t v)   { return (v * 4) >> 7; }                       // 0 triangle, 1 saw, 2 square, 3 sample & hold
static inline int   octOf(uint8_t v)     { return (int)(v >> 5) - 1; }                  // -1, 0, +1, +2 octaves
static inline float pit2Of(uint8_t v)    { return ((float)v - 64.0f) * (12.0f / 64.0f); }   // VCO2 pitch: +-12 semitones, 64 = unison
static inline float pwOf(uint8_t v)      { float w = 0.5f + 0.90f * ((float)v - 64.0f) / 127.0f; return w < 0.05f ? 0.05f : w > 0.95f ? 0.95f : w; }   // pulse width 5 .. 95 %, 64 = exactly 50 %
static inline float mixOf(uint8_t v)     { const float f = v / 127.0f; return f * f; }
static inline float mgHzOf(uint8_t v)    { return 0.1f * powf(600.0f, v / 127.0f); }    // 0.1 .. 60 Hz
static inline float mPitOf(uint8_t v)    { const float f = v / 127.0f; return 12.0f * f * f; }   // MG -> pitch: 0 .. 12 semitones
static inline float mPwOf(uint8_t v)     { return 0.45f * v / 127.0f; }                 // MG -> pulse width, fraction of the period
static inline float mFiltOf(uint8_t v)   { return 4.0f * v / 127.0f; }                  // MG -> both cutoffs: 0 .. 4 octaves
static inline float cutOctOf(uint8_t v)  { return (float)v * (FILTER_OCTAVES / 127.0f); }   // octaves above FILTER_MIN_HZ
static inline float cutHzOf(uint8_t v)   { return FILTER_MIN_HZ * powf(2.0f, cutOctOf(v)); }
// damping k of the state-variable filter: sqrt(2) (Butterworth) with PEAK off, 0 at about 96 %, slightly negative at 100 % (self-oscillation)
static inline float dampOf(uint8_t v)    { return 1.4142f - 1.52f * powf(v / 127.0f, 1.5f); }
static inline float bipOctsOf(uint8_t v) { return ((float)v - 64.0f) * (6.0f / 64.0f); }    // EG1 -> cutoff: +-6 octaves, 64 = none
static inline float bipSemiOf(uint8_t v) { return ((float)v - 64.0f) * (24.0f / 64.0f); }   // EG1 -> pitch: +-24 semitones
static inline float attackSecOf(uint8_t v){ return 0.001f * powf(2000.0f, v / 127.0f); }  // 1 ms .. 2 s
static inline float timeSecOf(uint8_t v) { return 0.005f * powf(600.0f, v / 127.0f); }    // 5 ms .. 3 s: time to within 1 % of the target
static inline float delaySecOf(uint8_t v){ return v < 1 ? 0.0f : 0.005f * powf(400.0f, v / 127.0f); }   // EG1 delay: off, 5 ms .. 2 s
static inline float glideSecOf(uint8_t v){ return 0.01f * powf(300.0f, v / 127.0f); }     // 10 ms .. 3 s (0 = off)
static inline float gateFracOf(uint8_t v){ return 0.10f + 0.85f * v / 127.0f; }           // 10 .. 95 % of a step
static inline float bpmFromKnob(uint8_t v)   { return (float)(TEMPO_KNOB_BASE + v); }
static inline float swingFromKnob(uint8_t v) { return 0.5f + SWING_MAX * (float)v / 127.0f; }
static inline float decayCoef(float seconds) { return expf(-4.6f * (float)CONTROL_DIV / ((float)SAMPLE_RATE * seconds)); }   // per control tick

// ---- sequence step data --------------------------------------------------------------------------
enum : uint8_t { F_GATE = 1, F_SLIDE = 2, F_ACCENT = 4 };
#define NOTE_MIN 12
#define NOTE_MAX 96
static const char* const NOTE_NAMES[12] = { "C","C#","D","D#","E","F","F#","G","G#","A","A#","B" };
static inline void noteName(int n, char* out) {                                   // MIDI 36 = C2
    const int o = n / 12 - 1; const char* s = NOTE_NAMES[n % 12];
    int k = 0; while (*s) out[k++] = *s++;
    if (o < 0) { out[k++] = '-'; out[k++] = (char)('0' + (-o)); } else out[k++] = (char)('0' + o);
    out[k] = 0;
}
// "C2" "C#2" "D#3s" "C2a" "G1sa" and "." for a rest.  s = slide into the next step, a = accent
static inline bool parseStep(const char* t, uint8_t& note, uint8_t& flags) {
    note = 36; flags = 0;
    if (t[0] == '.' || t[0] == 0) return true;
    static const int semi[7] = { 9, 11, 0, 2, 4, 5, 7 };                         // A B C D E F G
    if (t[0] < 'A' || t[0] > 'G') return false;
    int n = semi[t[0] - 'A']; int i = 1;
    if (t[i] == '#') { n++; i++; }
    if (t[i] < '0' || t[i] > '9') return false;
    n += (t[i] - '0' + 1) * 12; i++;
    flags = F_GATE;
    for (; t[i]; i++) { if (t[i] == 's') flags |= F_SLIDE; else if (t[i] == 'a') flags |= F_ACCENT; else return false; }
    note = (uint8_t)n; return true;
}

// ---- patches: values in ParamId order; TEMPO and SWING are NOT changed by a patch ------------------
//   WAV1 PW OCT1 WAV2 OCT2 PIT2 MIX1 MIX2 | NOIS MGR MGW MPIT MPW MFIL E1P PORT | HPF HPK LPF LPK KEY E1L E1H GATE |
//   E1D E1A E1R E2A E2D E2S E2R VOL | TEMPO SWING
#define N_PATCHES 4
struct Patch { const char* name; uint8_t v[N_PARAMS]; };
static const Patch PATCHES[N_PATCHES] = {
  { "Screamer", {  0,  64,  32,   0,  32,  70, 100,  80,      0,  40,   0,   0,   0,   0,  64,  20,
                  18,  40,  42, 100,  64,  96,  64,  70,      0,   2,  40,   1,  60,  50,  30,   89,
                  60,   0 } },
  { "Zap",      {  0,  64,  64,   0,  64,  64, 127,  90,     10,  40,   0,   0,   0,   0,  26,   0,
                  10,  20,  90,  90,   0,  40,  64,  40,      0,   0,  50,   0,  60,   0,  40,  91,
                  60,   0 } },
  { "Wobble",   {  0,  64,  32,   0,  32,  66,  90,  80,      0,  60,   0,   0,   0,  70,  64,   0,
                  12,  20,  44,  96,  50,  64,  64,  80,      0,   4,  40,   2,  60,  90,  40,   71,
                  60,   0 } },
  { "Ring lead",{ 80,  70,  64, 110,  64,  60, 100, 100,      0,  76,   0,   6,   0,   0,  64,  28,
                  24,  20, 100,  50,  90,  80,  64,  70,      0,   6,  50,   6,  50,  90,  40,   58,
                  60,   0 } },
};

// ---- demo patterns (16 steps each) ------------------------------------------------------------------
#define N_DEMO 4
static const char* const DEMO_STEPS[N_DEMO][N_STEPS] = {
    { "C2","." ,"C2","." ,"." ,"C3a",".","C2", "D#2",".","D#2",".", "F2",".","G2s","G1" },                   // Groove
    { "C2","C2","C3a",".", "C2","D#2s","F2",".", "G1a","C2",".","C3s", "D#3",".","C2a","." },                // Acid
    { "C1",".",".","C1",   ".",".","C1",".",    "G1",".",".","G1",   ".",".","F1","." },                      // Sub pulse
    { "C2","C3","C2","C3a","D#2","D#3","D#2","D#3a","F2","F3","F2","F3a","G1","G2","G1","G2a" },            // Octave bounce
};
static const char* const DEMO_NAMES[N_DEMO] = { "Groove", "Acid", "Sub pulse", "Octaves" };
static const uint8_t DEMO_PATCH[N_DEMO] = { 0, 2, 1, 3 };

#define PAGE_COUNT 4     // OSC, FILT, SEQ, SETUP (lcd.cpp)

// ---- CC -> parameter (the AKAI knobs first) -----------------------------------------------------------------
static inline uint8_t paramForCC(uint8_t cc) {
#if AKAI_REMAP
    switch (cc) {
        case AKAI_K1: return P_LPF;  case AKAI_K2: return P_LPK; case AKAI_K3: return P_HPF; case AKAI_K4: return P_HPK;
        case AKAI_K5: return P_PORT; case AKAI_K6: return P_MGR; case AKAI_K7: return P_VOL; case AKAI_K8: return P_E1L;
        default: break;
    }
#endif
    for (uint8_t i = 0; i < N_PARAMS; i++) if (PARAM_INFO[i].cc == cc) return i;
    return 0xFF;
}
