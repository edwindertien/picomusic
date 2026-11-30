#pragma once
// ============================================================
//  physmod_manager.h  —  physical-model piano, Wurlitzer, Rhodes and clavinet: 8 voices (N_POLY), played from a MIDI keyboard
//
//  CORE 0 (loop(): MIDI, USB host, UI, serial)   noteOn / noteOff / setParam / setPatch ...: all libm work (pow, exp, atan2) happens HERE.
//  CORE 1 (loop1(): audio)                       tick(): owns EVERY voice. Core 0 never touches voice state.
//
//  A note-on event carries everything a voice needs, already worked out on core 0 (delay lengths, filter coefficients, resonator
//  coefficients, the excitation pulse). Core 1 only adds, multiplies and reads delay lines: no libm, no allocation.
//
//  THE MODELS
//
//  PIANO and CLAVINET: one to three digital-waveguide strings per note (one below C2, two below C3, three above; the clavinet has one).
//      A string is a delay line (the loop length is one period) with three filters in the loop:
//        - a first-order all-pass for the fractional part of the delay (tuning),
//        - two identical first-order all-passes whose delay falls with frequency: the stiffness of the string, i.e. inharmonicity
//          (partial k sounds at k f0 sqrt(1 + B k^2), the coefficient is solved numerically for the B of the key),
//        - a one-pole low-pass with a gain: frequency-dependent loss, fitted so that the decay time is T60(f) = 1/(b1 + b2 f^2) (the
//          law of Bensa et al.) with the DECAY and TONE knobs; the bass rings for tens of seconds, the treble for a few.
//      The hammer is its Hertzian contact pulse: a smooth pulse of width Tc (Tc falls with velocity as v^-0.2, with hardness and with
//      pitch), injected twice into the loop, d samples apart (a comb: the strike position kills the partials that have a node there).
//      Harder and louder strokes are shorter pulses and so brighter. It is NOT a full nonlinear hammer-string simulation.
//      Several strings per note are detuned against each other (DETU) and beat. The release is the damper: the loop gain drops.
//      The piano's BARK is a soundboard: three resonators (about 95, 210 and 440 Hz) after the sum. The clavinet takes its sound
//      from a pickup comb (POS = pickup position) and a soft saturation (BARK).
//
//  WURLITZER and RHODES: modal models of a struck reed (Wurlitzer: a clamped-free bar, partials at 1 : 6.27 : 17.55 : 34.4)
//      and a tine with its tone bar (Rhodes: the same bar ratios for the tine plus a second, slightly detuned fundamental for the
//      tone bar, the slow beating "bloom"): five damped rotations (a "magic circle" resonator: exact in pitch even at 27 Hz in 32-bit floats) per voice driven by the same contact pulse. The signal then goes
//      through the pickup: out = x / (1 - c x), asymmetric, so a hard stroke (large x) barks (even harmonics) and a soft one stays
//      clean, exactly the thing that makes these instruments sound the way they do.
//
//  After the voices: DC blocker -> piano body -> volume -> effects (shared/stereo_fx.h: wah, tremolo / auto-pan, chorus, reverb) -> limiter.
// ============================================================
#include <Arduino.h>
#include <hardware/sync.h>
#include <string.h>
#include <math.h>
#include "config.h"
#include "physmod_params.h"
#include "stereo_fx.h"

#define LIMIT_KNEE 0.72f
static HOT float softLimit(float x) {                          // exactly linear below the knee, smooth compression above, never reaches full scale
    float ax = x < 0.0f ? -x : x;
    if (ax <= LIMIT_KNEE) return x;
    if (!(ax < 16.0f)) ax = 16.0f;
    const float t = (ax - LIMIT_KNEE) * (1.0f / (1.0f - LIMIT_KNEE));
    const float y = LIMIT_KNEE + (1.0f - LIMIT_KNEE) * t / (1.0f + t);
    return x < 0.0f ? -y : y;
}

// ---- calibration: the level of a note at velocity 127, knobs at their patch values, is about 0.3 of full scale -----------------------------
#define K_STRING   4.0f
#define K_REED     0.30f
#define K_CLAV     1.8f
#define PICKUP_DRIVE 4.0f           // the pickup curve sees the signal times this (and the output is divided by it again)

// Level correction per key, in dB, every 6 semitones from A0 (key 21) up to C8 (key 108 = 21 + 87: the last step is 3 semitones). Measured on the real
// engine with `tests/physmod/calibrate.cpp` so that the RMS of the first 0.3 s of a velocity-100 note is the same on every key (see README).
static const float KEYGAIN_DB[N_MODELS][15] = {
    { 14.3,12.6,10.6,7.3,5.8,3.9,3.3,3.3,3.0,2.9,4.0,2.8,0.5,-0.9,0.2 },
    { -6.9,-6.8,-6.7,-6.4,-6.2,-5.8,-5.4,-4.9,-4.3,-3.6,-2.6,-1.3,0.6,2.0,2.6 },
    { -7.5,-7.5,-7.4,-7.3,-7.2,-6.9,-6.6,-6.2,-5.6,-4.8,-3.4,-1.6,0.4,1.8,2.4 },
    { 8.5,7.5,6.4,5.3,4.3,3.3,2.4,1.6,0.9,0.3,0.2,-0.6,-2.1,-0.7,-4.2 },        // the clavinet is a spiky pluck: 9 dB below the others in RMS so that its peaks are alike
};
static float keyGainOf(int model, int key) {
    float x = ((float)key - 21.0f) * (1.0f / 6.0f); if (x < 0.0f) x = 0.0f; if (x > 14.0f) x = 14.0f;
    int i = (int)x; if (i > 13) i = 13; const float f = x - (float)i;
    return powf(10.0f, (KEYGAIN_DB[model][i] + (KEYGAIN_DB[model][i + 1] - KEYGAIN_DB[model][i]) * f) * 0.05f);
}

#define BUF0 2048          // string 0: down to A0 (27.5 Hz needs 1604 samples)
#define BUF1 1024          // strings 1 and 2: only used from C2 (65 Hz needs 676)
#define N_MODES 5

struct StrNote { int16_t n; float at; };                      // delay-line length and the tuning all-pass coefficient of one string
struct NoteData {
    uint8_t model, nStr, nMode, pad;
    float   outGain;                                          // after the pickup
    float   pulseInc, pulseGain, tapInc;                      // contact pulse: phase step per sample, gain, and the delay of the second (negative) pulse in phase units
    // strings
    StrNote s[3];
    float   d, lpB, lpA, lpG, lpGRel;                         // stiffness all-pass, low-pass (1-a, a, loop gain sounding, loop gain damped)
    int16_t pickN; float pickMix;                             // clavinet pickup comb
    // pickup nonlinearity (the reeds, the clavinet) and modes
    float   satC;
    float   mb[N_MODES], me[N_MODES], mr[N_MODES], mrR[N_MODES];    // modes: input gain, rotation step 2 sin(theta/2), decay per sample (sounding, damped)
    uint16_t mLife[N_MODES];                                   // control ticks after which a mode has decayed by 180 dB and is switched off (its state would turn denormal)
};
enum : uint8_t { EV_ON = 1, EV_OFF = 2, EV_PEDAL = 3 };      // panic and all-notes-off are COUNTERS, not events: they must never be dropped by a full ring
struct Evt { uint8_t type, key, vel, pad; NoteData nd; };

struct Voice {                                                // plain data: reset() clears it with memset (it is 16 KB: never build one on the stack)
    bool     active, gate, sustained, fast, fresh;
    uint8_t  key, quiet, age;
    uint16_t ticks;                                           // control ticks since the note began
    uint32_t born, w;
    NoteData nd;
    float    pu, pend;                                        // pulse phase and the phase at which the excitation is over
    float    gain, gstep, lvl;
    float    ax[3], ay[3], da1[3], da2[3], db1[3], db2[3], lp[3];
    float    my1[N_MODES], my2[N_MODES];                         // the two state variables of each mode (magic-circle rotation)
    float    d0[BUF0], d1[BUF1], d2[BUF1];
    void reset() { memset((void*)this, 0, sizeof *this); }
};

// ---- phase delays (samples) of the filters in the string loop: core 0 only. Every transcendental function is evaluated once per frequency ----------------
struct PmTrig { float w, s, c, t; };                          // w = angular frequency (radians per sample), sin w, cos w, tan(w/2)
static PmTrig pmTrig(float w) { PmTrig g; g.w = w; g.s = sinf(w); g.c = cosf(w); g.t = tanf(0.5f * w); return g; }
// first-order all-pass (a + z^-1) / (1 + a z^-1): phase delay = (2/w) atan( (1-a)/(1+a) tan(w/2) ); the inverse (the a for a wanted delay) is closed-form too
static float pmAllpassDelay(float a, const PmTrig& g) { return 2.0f * atanf(((1.0f - a) / (1.0f + a)) * g.t) / g.w; }
static float pmTuningCoef(float frac, const PmTrig& g) { const float q = tanf(0.5f * frac * g.w) / g.t; return (1.0f - q) / (1.0f + q); }       // frac (samples) at g.w; needs frac * w < pi
// one-pole low-pass y = (1-a) x + a y1
static float pmLowpassDelay(float a, const PmTrig& g) { return atan2f(a * g.s, 1.0f - a * g.c) / g.w; }
static float pmLowpassMag(float a, const PmTrig& g)   { return (1.0f - a) / sqrtf(1.0f - 2.0f * a * g.c + a * a); }

class PhysModManager {
public:
    // ---- state read by the UI (core 0) ------------------------------------
    uint8_t  pv[N_PARAMS];
    bool     pedalDown = false;
    volatile uint8_t voicesNow = 0;        // sounding voices (core 1 publishes)
    uint8_t  patchNo = 0, nBank = N_PRESETS, model = M_PIANO;
    // what the last note looked like (written by core 0 when it builds the note; for the display and the tests)
    uint8_t  infoKey = 0, infoStr = 0; uint16_t infoT60 = 0;           // T60 in tenths of a second

    // =======================================================================
    void init() {
        _t = 0; _pedal = false; _bodyIn = 0;
        for (int i = 0; i < N_VOICES; i++) _v[i].reset();
        memcpy(pv, PARAM_DEFAULT, sizeof pv);
        _dcX = _dcY = 0.0f;
        // the soundboard: three resonators, each normalised to unit gain at its own frequency (the BW weights set the balance)
        static const float BF[3] = { 95.0f, 210.0f, 440.0f }, BT[3] = { 0.40f, 0.28f, 0.20f }, BW[3] = { 1.0f, 0.8f, 0.6f };
        for (int k = 0; k < 3; k++) {
            const float th = 6.28318530718f * BF[k] / (float)SAMPLE_RATE, r = expf(-6.9078f / (BT[k] * (float)SAMPLE_RATE));
            _bc[k] = 2.0f * r * cosf(th); _br2[k] = r * r;
            const float re = 1.0f - _bc[k] * cosf(th) + _br2[k] * cosf(2.0f * th), im = _bc[k] * sinf(th) - _br2[k] * sinf(2.0f * th);
            _bb[k] = sqrtf(re * re + im * im) * BW[k]; _by1[k] = _by2[k] = 0.0f;
        }
        setPatch(0);
        for (int k = P_WAH; k < N_PARAMS; k++) setParam((uint8_t)k, pv[k]);
        for (int k = 0; k < P_WAH; k++) setParam((uint8_t)k, pv[k]);
    }

    // ---- patches ----------------------------------------------------------
    void setPatch(uint8_t n) {
        if (n >= N_PRESETS) n = (uint8_t)(n % N_PRESETS);
        patchNo = n; model = PRESETS[n].model;
        for (int i = 0; i < 7; i++) pv[i] = PRESETS[n].v[i];
        _pushGlobals();
    }
    const char* patchName() const { return PRESETS[patchNo].name; }
    const char* modelName() const { return MODEL_NAME[model]; }

    // ---- performance --------------------------------------------------------
    void noteOn(uint8_t key, uint8_t vel) {
        if (key < KEY_LO || key > KEY_HI) return;
        if (vel == 0) { noteOff(key); return; }
        Evt e; memset(&e, 0, sizeof e); e.type = EV_ON; e.key = key; e.vel = vel; _build(key, vel, e.nd); _push(e);
    }
    void noteOff(uint8_t key) { if (key >= KEY_LO && key <= KEY_HI) { Evt e; memset(&e, 0, sizeof e); e.type = EV_OFF; e.key = key; _push(e); } }
    void setPedal(bool down) { pedalDown = down; Evt e; memset(&e, 0, sizeof e); e.type = EV_PEDAL; e.key = down; _push(e); }
    void pitchBend(int16_t) {}                                  // a piano cannot bend
    void panic()       { pedalDown = false; panicSeq = (uint8_t)(panicSeq + 1); }
    void allNotesOff() { offSeq = (uint8_t)(offSeq + 1); }

    void setParam(uint8_t id, uint8_t v) {
        if (id >= N_PARAMS) return;
        if (v > 127) v = 127;
        pv[id] = v;
        if (id >= P_WAH) _fx.setKnobs(pv[P_WAH], pv[P_WPOS], pv[P_WLFO], pv[P_TREM], pv[P_TRATE], pv[P_CHOR], pv[P_REV], pv[P_RSIZE]);
        else _pushGlobals();                                    // volume and body; the rest is read when a note starts
    }
    bool handleCC(uint8_t cc, uint8_t v) {
        if (cc == 64) { setPedal(v >= 64); return true; }
        if (cc == 120) { panic(); return true; }
        if (cc == 123) { allNotesOff(); return true; }
        const uint8_t id = paramForCC(cc);
        if (id == 0xFF) return false;
        setParam(id, v); return true;
    }
    bool voiceSounding() const { return voicesNow != 0; }

    // =======================================================================
    //  CORE 1
    // =======================================================================
    HOT void tick(int16_t& outL, int16_t& outR) {
        if ((_t & (CONTROL_DIV - 1)) == 0) _control();
        _t++;
        float s = 0.0f;
        for (int i = 0; i < N_VOICES; i++) if (_v[i].active) s += _voice(_v[i]);
        const float y = s - _dcX + 0.9990f * _dcY; _dcX = s; _dcY = y; s = y;          // the pickup is asymmetric: take the DC out
        const float bg = _bodyGain;
        if (bg > 0.0f) {                                         // piano soundboard
            float body = 0.0f;
            for (int k = 0; k < 3; k++) { const float o = _bb[k] * s + _bc[k] * _by1[k] - _br2[k] * _by2[k]; _by2[k] = _by1[k]; _by1[k] = o; body += o; }
            s += bg * body;
        }
        s *= _gain;
        float l = s, r = s;
        _fx.process(l, r);
        l = softLimit(l); r = softLimit(r);
        outL = (int16_t)(l * 32767.0f); outR = (int16_t)(r * 32767.0f);
    }

    // ---- test hooks ------------------------------------------------------------
    int activeVoices() const { int n = 0; for (int i = 0; i < N_VOICES; i++) n += _v[i].active; return n; }

private:
    Voice      _v[N_VOICES];
    StereoFx   _fx;
    Evt        _ring[EVT_RING];
    volatile uint8_t _rw = 0, _rr = 0, panicSeq = 0, offSeq = 0;
    uint8_t    _panicSeen = 0, _offSeen = 0;
    bool       _pedal = false;
    uint32_t   _t = 0;
    float      _dcX = 0, _dcY = 0, _bodyIn = 0;
    float      _bc[3] = {0}, _br2[3] = {0}, _bb[3] = {0}, _by1[3] = {0}, _by2[3] = {0};
    // core 0 -> core 1 single words, each valid by itself
    volatile float _gain = 0.0f, _bodyGain = 0.0f;

    // ---- core 0 ----------------------------------------------------------------
    void _push(const Evt& e) {
        const uint8_t w = _rw, nw = (uint8_t)((w + 1) & (EVT_RING - 1));
        if (nw == _rr) return;                                    // full: drop (64 events deep: only a USB flood could do this)
        _ring[w] = e; __dmb(); _rw = nw;
    }
    void _pushGlobals() {
        _gain = volGainOf(pv[P_VOL]);
        _bodyGain = (model == M_PIANO) ? 0.5f * (float)pv[P_BARK] / 127.0f : 0.0f;
    }

    // the physical stiffness (inharmonicity B) of the string of this key: low in the bass and mid range, rising quickly in the treble
    static float stiffness(int key) { return 4.0e-5f * (1.0f + 1.5f * exp2f(((float)key - 40.0f) / 9.0f)); }

    void _build(int key, int vel, NoteData& nd) {
        memset(&nd, 0, sizeof nd);
        nd.model = model;
        if (model == M_PIANO || model == M_CLAV) _buildString(key, vel, nd); else _buildReed(key, vel, nd);
        infoKey = (uint8_t)key; infoStr = nd.nStr;
    }

    // ---- piano and clavinet: waveguide strings -------------------------------------------
    void _buildString(int key, int vel, NoteData& nd) {
        const bool clav = model == M_CLAV;
        const float fs = (float)SAMPLE_RATE, f0 = 440.0f * exp2f(((float)key - 69.0f) * (1.0f / 12.0f)), T = fs / f0;
        const PmTrig g0 = pmTrig(6.28318530718f * f0 / fs);
        const float A = powf((float)vel * (1.0f / 127.0f), 1.4f), hard = pv[P_HARD] / 127.0f;
        // the contact pulse
        float Tc = (clav ? 1.6e-3f : 3.6e-3f) * powf(0.12f, hard) * powf(261.6f / f0, 0.35f) * powf(64.0f / (float)vel, 0.2f);
        float Tcs = Tc * fs; const float cap = 0.8f * T; if (Tcs > cap) Tcs = cap; if (Tcs < 3.0f) Tcs = 3.0f;
        const int nStr = clav ? 1 : (key < 36 ? 1 : key < 48 ? 2 : 3);
        nd.pulseInc = 1.0f / Tcs; nd.pulseGain = A * (clav ? K_CLAV : K_STRING) * keyGainOf(model, key) / (0.5333f * Tcs * powf((float)nStr, 0.75f));
        const float beta = clav ? 0.08f : 0.04f * powf(12.5f, pv[P_POS] / 127.0f);                 // strike position as a fraction of the string
        int M = (int)(beta * T + 0.5f); if (M < 1) M = 1;
        nd.tapInc = (float)M * nd.pulseInc;
        // loss: T60(f) = 1 / (b1 + b2 f^2)
        float Tb = clav ? 0.45f * exp2f(((float)pv[P_DECAY] - 64.0f) * (1.0f / 28.0f)) : 7.0f * exp2f(((float)pv[P_DECAY] - 64.0f) * (1.0f / 24.0f));
        float T60 = Tb * powf(f0 / 261.6f, clav ? -0.4f : -0.55f); if (T60 < 0.05f) T60 = 0.05f; if (T60 > 60.0f) T60 = 60.0f;
        const float tf = 0.012f * powf(10.0f, pv[P_TONE] / 127.0f * 1.3f);                          // T60 at 4 kHz as a fraction of T60 at low frequency
        float fr = f0 * 3.0f; if (fr < 4000.0f) fr = 4000.0f; if (fr > 0.45f * fs) fr = 0.45f * fs;
        float Tr = T60 * tf; if (Tr < 0.001f) Tr = 0.001f; if (Tr > T60) Tr = T60;
        // per pass (one trip round the loop = 1/f0 seconds) a partial of frequency f must lose 60 dB x (1/f0) / T60(f): fit the one-pole low-pass so that
        // the fundamental loses what T60 says and the partial at fr loses what Tr says, and put the rest of the loss into the loop gain
        const float M0 = powf(10.0f, -3.0f / (f0 * T60)), Mr = powf(10.0f, -3.0f / (f0 * Tr)), rho = Mr / M0;
        const PmTrig gr = pmTrig(6.28318530718f * fr / fs);
        float a = 0.0f;
        if (rho < 1.0f) { float lo = 0.0f, hi = 0.995f; for (int i = 0; i < 24; i++) { const float m = 0.5f * (lo + hi); if (pmLowpassMag(m, gr) / pmLowpassMag(m, g0) > rho) lo = m; else hi = m; } a = 0.5f * (lo + hi); }
        float L0 = pmLowpassMag(a, g0);
        if (M0 / L0 > 0.99999f) {                         // a high note that must ring long: the low-pass cannot take more loss at f0 than T60 allows and the loop gain must stay < 1, so the tone is limited
            const float want = M0 / 0.99999f; float lo = 0.0f, hi = a;
            for (int i = 0; i < 24; i++) { const float m = 0.5f * (lo + hi); if (pmLowpassMag(m, g0) > want) lo = m; else hi = m; }
            a = lo; L0 = pmLowpassMag(a, g0);
        }
        float G = M0 / L0; if (G > 0.99999f) G = 0.99999f;
        nd.lpA = a; nd.lpB = 1.0f - a; nd.lpG = G;
        float trel = 0.35f * powf(261.6f / f0, 0.5f); if (trel < 0.07f) trel = 0.07f; if (trel > 1.8f) trel = 1.8f;       // the damper
        nd.lpGRel = powf(10.0f, -3.0f / (f0 * trel)) / L0; if (nd.lpGRel > G) nd.lpGRel = G;
        // stiffness: the coefficient d of the two dispersion all-passes. The partial kt must sound at ft = kt f0 sqrt(1 + B kt^2): bisect d on the sign of
        // (loop cycles at ft) - kt. More cycles than kt means the string resonates below ft, so it needs more dispersion (a more negative d).
        const float B = stiffness(key) * inharmScaleOf(pv[P_INHA]) * (clav ? 0.1f : 1.0f);
        const int kt = (int)(0.4f * fs / f0) < 6 ? (int)(0.4f * fs / f0) : 6;
        const float lpd0 = pmLowpassDelay(a, g0);
        float d = 0.0f;
        if (kt >= 2 && B > 1.0e-6f) {
            const float ft = (float)kt * f0 * sqrtf(1.0f + B * (float)kt * (float)kt);
            const PmTrig gt = pmTrig(6.28318530718f * ft / fs); const float lpdt = pmLowpassDelay(a, gt);
            float lo = -0.97f, hi = 0.0f;
            for (int it = 0; it < 20; it++) {
                const float m = 0.5f * (lo + hi);
                const float R = T - lpd0 - 2.0f * pmAllpassDelay(m, g0);
                const int N = (int)(R - 0.5f); const float at = pmTuningCoef(R - (float)N, g0);
                const float cyc = ((float)N + pmAllpassDelay(at, gt) + lpdt + 2.0f * pmAllpassDelay(m, gt)) * ft / fs;
                if (cyc > (float)kt) hi = m; else lo = m;
            }
            d = 0.5f * (lo + hi);
        }
        nd.d = d;
        // strings
        const float det = clav ? 0.0f : detuneCentsOf(pv[P_DETU]);
        nd.nStr = (uint8_t)nStr;
        static const float C3[3] = { -1.0f, 0.0f, 0.8f }, C2[2] = { -0.5f, 0.5f };
        for (int i = 0; i < nd.nStr; i++) {
            const float cents = nd.nStr == 1 ? 0.0f : nd.nStr == 2 ? C2[i] * det : C3[i] * det;
            const float fi = f0 * exp2f(cents * (1.0f / 1200.0f)); const PmTrig gi = cents == 0.0f ? g0 : pmTrig(6.28318530718f * fi / fs);
            float R = fs / fi - pmLowpassDelay(a, gi) - 2.0f * pmAllpassDelay(d, gi);
            if (R < 1.5f) R = 1.5f;
            int N = (int)(R - 0.5f); const int nmax = i == 0 ? BUF0 - 2 : BUF1 - 2; if (N > nmax) N = nmax;
            nd.s[i].n = (int16_t)N; nd.s[i].at = pmTuningCoef(R - (float)N, gi);
        }
        if (clav) {                                                                // pickup comb and saturation
            const float gam = 0.06f + 0.34f * pv[P_POS] / 127.0f;
            int P = (int)(gam * T + 0.5f); if (P < 1) P = 1; nd.pickN = (int16_t)P; nd.pickMix = 0.9f;
            nd.satC = 0.9f * pv[P_BARK] / 127.0f;
        }
        nd.outGain = 1.0f;
        infoT60 = (uint16_t)(T60 * 10.0f + 0.5f);
    }

    // ---- Wurlitzer and Rhodes: five resonators ---------------------------------------------
    void _buildReed(int key, int vel, NoteData& nd) {
        const bool rh = model == M_RHODES;
        const float fs = (float)SAMPLE_RATE, f0 = 440.0f * exp2f(((float)key - 69.0f) * (1.0f / 12.0f));
        const float A = powf((float)vel * (1.0f / 127.0f), 1.4f), hard = pv[P_HARD] / 127.0f;
        float Tc = 2.2e-3f * powf(0.10f, hard) * powf(261.6f / f0, 0.3f) * powf(64.0f / (float)vel, 0.2f);
        float Tcs = Tc * fs; const float cap = 0.8f * fs / f0; if (Tcs > cap) Tcs = cap; if (Tcs < 3.0f) Tcs = 3.0f;
        nd.pulseInc = 1.0f / Tcs; nd.tapInc = 0.0f;
        nd.pulseGain = A * K_REED * keyGainOf(model, key) / (0.5333f * Tcs);
        float Tb = (rh ? 6.0f : 3.0f) * exp2f(((float)pv[P_DECAY] - 64.0f) * (1.0f / 24.0f));
        float T60 = Tb * powf(f0 / 261.6f, -0.45f); if (T60 < 0.1f) T60 = 0.1f; if (T60 > 40.0f) T60 = 40.0f;
        const float tone = exp2f(((float)pv[P_TONE] - 64.0f) * (1.0f / 24.0f));            // the upper modes: +-16 dB at the ends
        const float bell = exp2f(((float)pv[P_POS] - 64.0f) * (1.0f / 20.0f));
        const float dv = pv[P_DETU] / 127.0f;
        float ratio[N_MODES] = { 1.0f, 1.0f, 6.27f, 17.55f, rh ? 32.0f : 34.4f };
        const float stretch = exp2f(((float)pv[P_INHA] - 64.0f) * (1.0f / 80.0f));          // the bar's partial ratios, a little off or on
        ratio[2] *= stretch; ratio[3] *= stretch; ratio[4] *= stretch;
        const float cents = rh ? 0.4f + 7.0f * dv : 12.0f * dv;
        ratio[1] = exp2f(cents * (1.0f / 1200.0f));                                          // the twin of the fundamental: tone bar (Rhodes), second reed mode (Wurlitzer)
        float w[N_MODES] = { 1.0f, rh ? 0.7f : 0.8f * dv, (rh ? 0.45f : 0.30f) * bell * tone, 0.10f * tone * tone, 0.04f * tone * tone * tone };
        static const float T60M[N_MODES] = { 1.0f, 0.85f, 0.18f, 0.06f, 0.03f };
        float trel = 0.25f * powf(261.6f / f0, 0.4f); if (trel < 0.06f) trel = 0.06f; if (trel > 0.8f) trel = 0.8f;
        nd.nMode = N_MODES;
        const float wn = 1.0f / (1.0f + w[1]);                                                 // the twin adds to the fundamental: keep the level of the patches alike
        for (int k = 0; k < N_MODES; k++) {
            w[k] *= wn;
            float f = f0 * ratio[k];
            if (f > 0.45f * fs) { f = 0.45f * fs; w[k] = 0.0f; }
            const float th = 6.28318530718f * f / fs, t60 = T60 * T60M[k], t60r = t60 < trel ? t60 : trel;
            nd.mr[k] = expf(-6.9078f / (t60 * fs)); nd.mrR[k] = expf(-6.9078f / (t60r * fs));
            nd.me[k] = 2.0f * sinf(0.5f * th);                                     // the rotation step; exact for every f, and accurate in float down to 27 Hz (a direct-form two-pole is 1.5 cents off there)
            { const float life = 3.0f * t60 * fs * (1.0f / (float)CONTROL_DIV); nd.mLife[k] = (uint16_t)(life > 65000.0f ? 65000.0f : life + 1.0f); }
            nd.mb[k] = w[k] * cosf(0.5f * th);                                     // makes the peak of y equal to w x (the orbit is an ellipse: its y axis is 1 / cos(theta/2) longer)
        }
        nd.satC = 1.3f * pv[P_BARK] / 127.0f;
        nd.outGain = 1.0f;
        infoT60 = (uint16_t)(T60 * 10.0f + 0.5f);
    }

    // ---- core 1 ----------------------------------------------------------------
    HOT void _release(Voice& v, bool fastFade) {
        v.gate = false; v.sustained = false;
        if (fastFade) v.fast = true;
    }
    HOT void _start(const Evt& e) {
        for (int i = 0; i < N_VOICES; i++) { Voice& v = _v[i]; if (v.active && v.key == e.key && !v.fast) _release(v, true); }   // a re-struck key: the old note fades
        int live = 0, victim = -1;
        for (int i = 0; i < N_VOICES; i++) if (_v[i].active && !_v[i].fast) live++;
        if (live >= N_POLY) {                                             // steal: the oldest released voice, else the oldest
            uint32_t oldest = 0xFFFFFFFFu, oldestRel = 0xFFFFFFFFu; int ir = -1, io = -1;
            for (int i = 0; i < N_VOICES; i++) { const Voice& v = _v[i]; if (!v.active || v.fast) continue;
                if (v.born < oldest) { oldest = v.born; io = i; }
                if (!v.gate && !v.sustained && v.born < oldestRel) { oldestRel = v.born; ir = i; } }
            victim = ir >= 0 ? ir : io;
            if (victim >= 0) _release(_v[victim], true);
        }
        int slot = -1;
        for (int i = 0; i < N_VOICES; i++) if (!_v[i].active) { slot = i; break; }
        if (slot < 0) { uint32_t oldest = 0xFFFFFFFFu; for (int i = 0; i < N_VOICES; i++) if (_v[i].born < oldest) { oldest = _v[i].born; slot = i; } }   // pool exhausted: take the oldest
        Voice& v = _v[slot];
        v.reset();
        v.active = true; v.gate = true; v.key = e.key; v.born = _t; v.nd = e.nd; v.fresh = true;
        v.gain = 1.0f; v.gstep = 0.0f; v.pu = 0.0f; v.pend = 1.0f + e.nd.tapInc;
    }

    HOT void _control() {
        while (_rr != _rw) {                                      // events from core 0
            __dmb(); const Evt& e = _ring[_rr];
            switch (e.type) {
                case EV_ON: _start(e); break;
                case EV_OFF:
                    for (int i = 0; i < N_VOICES; i++) { Voice& v = _v[i]; if (v.active && v.key == e.key && v.gate) { if (_pedal) { v.gate = false; v.sustained = true; } else v.gate = false; } }
                    break;
                case EV_PEDAL:
                    _pedal = e.key != 0;
                    if (!_pedal) for (int i = 0; i < N_VOICES; i++) { Voice& v = _v[i]; if (v.active && v.sustained) _release(v, false); }
                    break;
                default: break;
            }
            _rr = (uint8_t)((_rr + 1) & (EVT_RING - 1));
        }
        if (panicSeq != _panicSeen) { _panicSeen = panicSeq; _pedal = false; for (int i = 0; i < N_VOICES; i++) if (_v[i].active) _release(_v[i], true); }
        if (offSeq != _offSeen)     { _offSeen = offSeq; for (int i = 0; i < N_VOICES; i++) if (_v[i].active && (_v[i].gate || _v[i].sustained)) _release(_v[i], false); }

        uint8_t cnt = 0;
        for (int i = 0; i < N_VOICES; i++) {
            Voice& v = _v[i];
            if (!v.active) continue;
            const float lv = v.lvl; v.lvl = 0.0f;
            if (v.age < 255) v.age++;
            if (v.ticks < 65535) v.ticks++;
            if (v.age > 6) { if (lv < 1.0e-5f) { if (v.quiet < 255) v.quiet++; } else v.quiet = 0; }
            const bool damped = !v.gate && !v.sustained;
            float target = 1.0f;
            if (v.fast) { target = v.gain - (1.0f / 14.0f); if (target <= 0.0f) { v.active = false; continue; } }
            v.gstep = (target - v.gain) * (1.0f / (float)CONTROL_DIV);
            if ((damped && v.quiet > 4) || v.quiet > 200) { v.active = false; continue; }
            cnt++;
        }
        voicesNow = cnt;
    }

    static HOT float _pulse(float u) { if (u <= 0.0f || u >= 1.0f) return 0.0f; const float q = u * (1.0f - u); return 16.0f * q * q; }

    HOT float _voice(Voice& v) {
        const NoteData& nd = v.nd;
        const bool rel = !v.gate && !v.sustained;
        float sum;
        if (nd.model == M_PIANO || nd.model == M_CLAV) {
            float e = 0.0f;
            if (v.pu < v.pend) { e = nd.pulseGain * (_pulse(v.pu) - _pulse(v.pu - nd.tapInc)); v.pu += nd.pulseInc; }
            const float G = rel ? nd.lpGRel : nd.lpG, d = nd.d, la = nd.lpA, lb = nd.lpB;
            sum = 0.0f;
            const uint32_t w = v.w;
            float pick = 0.0f;
            for (int i = 0; i < nd.nStr; i++) {
                float* buf = i == 0 ? v.d0 : i == 1 ? v.d1 : v.d2; const uint32_t mask = i == 0 ? (BUF0 - 1) : (BUF1 - 1);
                float y = buf[(w - (uint32_t)nd.s[i].n) & mask];
                const float at = nd.s[i].at;                                   // fractional delay
                float t = at * y + v.ax[i] - at * v.ay[i]; v.ax[i] = y; v.ay[i] = t; y = t;
                if (d != 0.0f) {                                               // stiffness
                    t = d * y + v.da1[i] - d * v.da2[i]; v.da1[i] = y; v.da2[i] = t; y = t;
                    t = d * y + v.db1[i] - d * v.db2[i]; v.db1[i] = y; v.db2[i] = t; y = t;
                }
                v.lp[i] = lb * y + la * v.lp[i];                               // loss
                const float z = G * v.lp[i] + e;
                buf[w & mask] = z; sum += z;
                if (i == 0 && nd.pickN) pick = buf[(w - (uint32_t)nd.pickN) & mask];
            }
            v.w = w + 1;
            if (nd.pickN) sum -= nd.pickMix * pick * (float)nd.nStr;           // pickup comb
        } else {
            float x = 0.0f;
            if (v.pu < 1.0f) { x = nd.pulseGain * _pulse(v.pu); v.pu += nd.pulseInc; }
            const float* rr = rel ? nd.mrR : nd.mr;
            sum = 0.0f;
            for (int k = 0; k < N_MODES; k++) {
                if (v.ticks >= nd.mLife[k]) { v.my1[k] = 0.0f; v.my2[k] = 0.0f; continue; }          // decayed by 180 dB: off (and no denormals)
                float xk = v.my1[k], yk = v.my2[k]; const float e = nd.me[k], r = rr[k];
                xk -= e * yk; yk += e * xk; xk *= r; yk *= r; yk += nd.mb[k] * x;
                v.my1[k] = xk; v.my2[k] = yk; sum += yk;
            }
        }
        if (nd.satC > 0.0f) {                                                  // the pickup: u / (1 - c u), asymmetric; u = 4 x so that a loud note reaches the bend of the curve
            float u = sum * PICKUP_DRIVE; const float lim = 0.7f / nd.satC; if (u > lim) u = lim; else if (u < -lim) u = -lim;
            sum = (u / (1.0f - nd.satC * u)) * (1.0f / PICKUP_DRIVE);
        }
        v.gain += v.gstep;
        const float out = sum * v.gain * nd.outGain;
        const float ao = out < 0.0f ? -out : out; if (ao > v.lvl) v.lvl = ao;
        return out;
    }
};
