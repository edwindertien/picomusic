#pragma once
// ============================================================
//  waveguide_manager.h  —  digital-waveguide strings, plucked and bowed: 8 voices (N_POLY), played from a MIDI keyboard
//
//  CORE 0 (loop(): MIDI, USB host, UI, serial)   noteOn / noteOff / setParam / setPatch ...: all libm work (pow, exp, atan2) happens HERE.
//  CORE 1 (loop1(): audio)                       tick(): owns EVERY voice. Core 0 never touches voice state.
//
//  A note-on event carries everything a voice needs, already worked out on core 0 (delay lengths, filter coefficients, excitation).
//  Core 1 only adds, multiplies, divides and reads delay lines: no libm, no allocation.
//
//  THE STRING (both models): two delay lines meet at the excitation point. The BRIDGE line runs from that point to the bridge, the NECK line
//  to the nut (their lengths are set by the position knob: where the string is plucked or bowed). Both ends reflect with a sign change; the
//  bridge end also carries the losses of the string, a one-pole low-pass with a gain (fitted so that the decay is T60(f), see _loss) and a first-order
//  all-pass for the fractional part of the delay (tuning). One trip round the loop is one period.
//
//  PLUCKED: a short zero-mean pulse (the derivative of a smooth bump: harder = narrower = brighter, plus an optional noise "scratch") is added to
//      both lines at the plucking point, so the strings' comb filter (the partials with a node at the plucking point vanish) comes for free.
//      Released keys damp the string (the loop gain drops).
//  BOWED: the friction model of Smith (STK's Bowed): at the bowing point the string's velocity is compared with the bow's, and the
//      difference dv goes through a friction table  dv * |slope dv + 0.75|^-4  (limited to 1): sticking when dv is small, slipping when it is large.
//      Pressure sets the slope (5 - 4 p). The bow speed ramps up in the attack time and down in the release time, with some noise (rosin).
//      Velocity = bow speed. The bow leaves the string at the key release.
//  After the voices: DC blocker -> body (three parallel resonators, set per model: guitar or violin family) -> volume -> effects
//      (shared/stereo_fx.h: wah, tremolo / auto-pan, chorus, reverb) -> limiter.
// ============================================================
#include <Arduino.h>
#include <hardware/sync.h>
#include <string.h>
#include <math.h>
#include "config.h"
#include "waveguide_params.h"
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

// ---- calibration (measured with tests/waveguide/calibrate.cpp: the RMS of a velocity-100 note is about the same on every key) ---------------------
#define K_PLUCK    0.9f
#define K_BOW      1.0f
#define BOW_VMAX   0.25f            // bow speed at velocity 127 (in units of the string's wave velocity)
static const float KEYGAIN_DB[N_MODELS][15] = {                // every 6 semitones from E1 (key 28): the last step is 2 semitones short of C8 (key 108)
    { 7.4,5.8,4.0,1.7,0.1,-0.7,-0.7,-0.8,-1.4,-1.9,-5.2,-6.6,-8.5,-12.6,-12.9 },
    { -7.8,-9.2,-10.2,-11.5,-12.9,-13.3,-11.8,-12.0,-12.7,-15.7,-15.3,-14.6,-11.4,-8.4,-7.4 },
};
static float keyGainOf(int model, int key) {
    float x = ((float)key - (float)KEY_LO) * (1.0f / 6.0f); if (x < 0.0f) x = 0.0f; if (x > 13.0f) x = 13.0f;
    int i = (int)x; if (i > 13) i = 13; const float f = x - (float)i;
    return powf(10.0f, (KEYGAIN_DB[model][i] + (KEYGAIN_DB[model][i + 1] - KEYGAIN_DB[model][i]) * f) * 0.05f);
}

#define BUF 1024           // each of the two lines (a loop of up to 2046 samples: down to 21.6 Hz; the lowest key is E1, 41 Hz = 1070 samples)

struct NoteData {
    uint8_t model, pad0;
    int16_t Db, Dn;                                           // bridge-side and neck-side delay-line lengths
    float   at;                                               // tuning all-pass coefficient
    float   lpA, lpB, lpG, lpGRel;                            // loss: one-pole low-pass (a, 1-a) and loop gain sounding / damped
    float   outGain;
    // plucked
    float   pulseInc, pulseGain, scratch;
    // bowed
    float   bowVmax, atkInc, relDec;                          // bow speed at full, and the speed change per control tick up / down
};
enum : uint8_t { EV_ON = 1, EV_OFF = 2, EV_PEDAL = 3 };      // panic and all-notes-off are COUNTERS, not events: they must never be dropped by a full ring
struct Evt { uint8_t type, key, vel, pad; NoteData nd; };

struct Voice {                                                // plain data: reset() clears it with memset (it is 8 KB: never build one on the stack)
    bool     active, gate, sustained, fast, bowing;
    uint8_t  key, quiet, age;
    uint16_t ticks;
    uint32_t born, w, rng;
    NoteData nd;
    float    pu, bowEnv, bowTarget, ax, ay, lp, nz;
    float    gain, gstep, lvl;
    float    b0[BUF], b1[BUF];
    void reset() { memset((void*)this, 0, sizeof *this); }
};

// ---- phase delays (samples) of the filters in the string loop: core 0 only -------------------------------------------------------------
struct PmTrig { float w, s, c, t; };                          // w = angular frequency (radians per sample), sin w, cos w, tan(w/2)
static PmTrig pmTrig(float w) { PmTrig g; g.w = w; g.s = sinf(w); g.c = cosf(w); g.t = tanf(0.5f * w); return g; }
static float pmTuningCoef(float frac, const PmTrig& g) { const float q = tanf(0.5f * frac * g.w) / g.t; return (1.0f - q) / (1.0f + q); }       // all-pass for a fractional delay `frac` at g.w; needs frac * w < pi
static float pmLowpassDelay(float a, const PmTrig& g) { return atan2f(a * g.s, 1.0f - a * g.c) / g.w; }                                           // one-pole y = (1-a) x + a y1
static float pmLowpassMag(float a, const PmTrig& g)   { return (1.0f - a) / sqrtf(1.0f - 2.0f * a * g.c + a * a); }

class WaveguideManager {
public:
    // ---- state read by the UI (core 0) ------------------------------------
    uint8_t  pv[N_PARAMS];
    bool     pedalDown = false;
    volatile uint8_t voicesNow = 0;        // sounding voices (core 1 publishes)
    uint8_t  patchNo = 0, nBank = N_PRESETS, model = M_PLUCK;
    uint8_t  infoKey = 0, infoStr = 0; uint16_t infoT60 = 0;           // what the last note looked like (for the display and the tests); infoStr = position in %, infoT60 in tenths of a second

    // =======================================================================
    void init() {
        _t = 0; _pedal = false;
        for (int i = 0; i < N_VOICES; i++) _v[i].reset();
        memcpy(pv, PARAM_DEFAULT, sizeof pv);
        _dcX = _dcY = 0.0f;
        for (int k = 0; k < 3; k++) _by1[k] = _by2[k] = 0.0f;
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
    void pitchBend(int16_t) {}                                  // not implemented: the delay lengths are fixed at note-on
    void panic()       { pedalDown = false; panicSeq = (uint8_t)(panicSeq + 1); }
    void allNotesOff() { offSeq = (uint8_t)(offSeq + 1); }

    void setParam(uint8_t id, uint8_t v) {
        if (id >= N_PARAMS) return;
        if (v > 127) v = 127;
        pv[id] = v;
        if (id >= P_WAH) _fx.setKnobs(pv[P_WAH], pv[P_WPOS], pv[P_WLFO], pv[P_TREM], pv[P_TRATE], pv[P_CHOR], pv[P_REV], pv[P_RSIZE]);
        else _pushGlobals();                                    // volume, body, and the live bow pressure and noise; the rest is read when a note starts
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
        const float y = s - _dcX + 0.9990f * _dcY; _dcX = s; _dcY = y; s = y;
        const float bg = _bodyGain;
        if (bg > 0.0f) {                                         // body: three parallel resonators (unit gain at their own frequency)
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
    float      _dcX = 0, _dcY = 0;
    float      _by1[3] = {0}, _by2[3] = {0};
    // core 0 -> core 1 single words, each valid by itself
    volatile float _gain = 0.0f, _bodyGain = 0.0f, _slope = 3.0f, _bowNoise = 0.0f;
    volatile float _bc[3] = {0}, _br2[3] = {0}, _bb[3] = {0};

    // ---- core 0 ----------------------------------------------------------------
    void _push(const Evt& e) {
        const uint8_t w = _rw, nw = (uint8_t)((w + 1) & (EVT_RING - 1));
        if (nw == _rr) return;                                    // full: drop (64 events deep: only a USB flood could do this)
        _ring[w] = e; __dmb(); _rw = nw;
    }
    void _pushGlobals() {
        _gain = volGainOf(pv[P_VOL]);
        _slope = 5.0f - 4.0f * (float)pv[P_HARD] / 127.0f;                           // bow pressure, live (the mod wheel)
        const float n = (float)pv[P_NOISE] / 127.0f; _bowNoise = 1.2f * n * n;
        // the body: guitar-like (air resonance and top plate) or violin-like (A0 and T1 and a bright formant), each normalised to unit gain at its own frequency
        static const float F[N_MODELS][3] = { { 100.0f, 205.0f, 410.0f }, { 280.0f, 460.0f, 1300.0f } };
        static const float T[N_MODELS][3] = { { 0.30f, 0.22f, 0.12f }, { 0.12f, 0.10f, 0.05f } };
        static const float W[3] = { 1.0f, 0.8f, 0.5f };
        _bodyGain = 0.9f * (float)pv[P_BODY] / 127.0f;
        for (int k = 0; k < 3; k++) {
            const float th = 6.28318530718f * F[model][k] / (float)SAMPLE_RATE, r = expf(-6.9078f / (T[model][k] * (float)SAMPLE_RATE));
            const float c = 2.0f * r * cosf(th), r2 = r * r;
            const float re = 1.0f - c * cosf(th) + r2 * cosf(2.0f * th), im = c * sinf(th) - r2 * sinf(2.0f * th);
            _bc[k] = c; _br2[k] = r2; _bb[k] = sqrtf(re * re + im * im) * W[k];
        }
    }

    // loss of the string: T60 at the fundamental and TONE (T60 at 4 kHz as a fraction of it) -> the low-pass a, the loop gain G and the gain of the filter at f0 (L0)
    static void _loss(float f0, float T60, float toneKnob, float& a, float& G, float& L0, const PmTrig& g0) {
        const float fs = (float)SAMPLE_RATE;
        const float tf = 0.012f * powf(10.0f, toneKnob / 127.0f * 1.3f);                            // T60 at 4 kHz as a fraction of T60 at low frequency
        float fr = f0 * 3.0f; if (fr < 4000.0f) fr = 4000.0f; if (fr > 0.45f * fs) fr = 0.45f * fs;
        float Tr = T60 * tf; if (Tr < 0.001f) Tr = 0.001f; if (Tr > T60) Tr = T60;
        const float M0 = powf(10.0f, -3.0f / (f0 * T60)), Mr = powf(10.0f, -3.0f / (f0 * Tr)), rho = Mr / M0;   // per trip round the loop (1 / f0 s) a partial must lose 60 dB x (1/f0) / T60(f)
        const PmTrig gr = pmTrig(6.28318530718f * fr / fs);
        a = 0.0f;
        if (rho < 1.0f) { float lo = 0.0f, hi = 0.995f; for (int i = 0; i < 24; i++) { const float m = 0.5f * (lo + hi); if (pmLowpassMag(m, gr) / pmLowpassMag(m, g0) > rho) lo = m; else hi = m; } a = 0.5f * (lo + hi); }
        L0 = pmLowpassMag(a, g0);
        if (M0 / L0 > 0.99999f) {                         // a long note on a high pitch: the loop gain must stay below 1, so the tone is limited
            const float want = M0 / 0.99999f; float lo = 0.0f, hi = a;
            for (int i = 0; i < 24; i++) { const float m = 0.5f * (lo + hi); if (pmLowpassMag(m, g0) > want) lo = m; else hi = m; }
            a = lo; L0 = pmLowpassMag(a, g0);
        }
        G = M0 / L0; if (G > 0.99999f) G = 0.99999f;
    }

    void _build(int key, int vel, NoteData& nd) {
        memset(&nd, 0, sizeof nd);
        nd.model = model;
        const bool bow = model == M_BOW;
        const float fs = (float)SAMPLE_RATE, f0 = 440.0f * exp2f(((float)key - 69.0f) * (1.0f / 12.0f)), T = fs / f0;
        const PmTrig g0 = pmTrig(6.28318530718f * f0 / fs);
        const float v01 = (float)vel * (1.0f / 127.0f), A = powf(v01, 1.4f), hard = pv[P_HARD] / 127.0f, pos = pv[P_POS] / 127.0f;
        // the string
        float T60;
        if (bow) T60 = 4.0f * powf(f0 / 261.6f, -0.4f);                                            // a bowed string rings freely for seconds; the bow decides the rest
        else     T60 = 3.5f * exp2f(((float)pv[P_DECAY] - 64.0f) * (1.0f / 22.0f)) * powf(f0 / 261.6f, -0.5f);
        if (T60 < 0.05f) T60 = 0.05f;
        if (T60 > 40.0f) T60 = 40.0f;
        float a, G, L0; _loss(f0, T60, (float)pv[P_TONE], a, G, L0, g0);
        nd.lpA = a; nd.lpB = 1.0f - a; nd.lpG = G;
        float trel = bow ? 0.05f * powf(30.0f, (float)pv[P_DECAY] / 127.0f) : 0.35f * powf(261.6f / f0, 0.5f);
        if (trel < 0.05f) trel = 0.05f;
        if (trel > 3.0f) trel = 3.0f;                                                              // the finger on the string / the bow leaving it
        nd.lpGRel = powf(10.0f, -3.0f / (f0 * trel)) / L0; if (nd.lpGRel > G) nd.lpGRel = G;
        // the delay: R samples through the two lines plus the all-pass
        float R = T - pmLowpassDelay(a, g0); if (R < 4.5f) R = 4.5f;
        int N = (int)(R - 0.5f); if (N > 2 * BUF - 6) N = 2 * BUF - 6;
        nd.at = pmTuningCoef(R - (float)N, g0);
        // the excitation point, as a fraction of the string measured from the bridge
        const float beta = bow ? 0.05f * powf(6.0f, pos) : 0.06f * powf(8.0f, pos);                    // bow: 5 .. 30 %, pick: 6 .. 48 %
        int Db = (int)(beta * (float)N + 0.5f); if (Db < 2) Db = 2; if (Db > N - 2) Db = N - 2; if (Db > BUF - 2) Db = BUF - 2;
        int Dn = N - Db; if (Dn > BUF - 2) { Dn = BUF - 2; Db = N - Dn; }
        nd.Db = (int16_t)Db; nd.Dn = (int16_t)Dn;
        if (!bow) {
            float Tc = 2.6e-3f * powf(0.10f, hard) * powf(261.6f / f0, 0.3f) * powf(64.0f / (float)(vel < 8 ? 8 : vel), 0.2f);       // harder and louder = a shorter pulse = brighter
            float Tcs = Tc * fs; const float cap = 0.8f * T; if (Tcs > cap) Tcs = cap; if (Tcs < 2.5f) Tcs = 2.5f;
            nd.pulseInc = 1.0f / Tcs; nd.pulseGain = A * K_PLUCK * keyGainOf(M_PLUCK, key) * 0.5f / (0.2f * Tcs * 0.5f + 0.5f);
            const float sc = (float)pv[P_ATTACK] / 127.0f; nd.scratch = sc * sc * 0.5f;
        } else {
            nd.bowVmax = BOW_VMAX * (0.15f + 0.85f * v01);
            float ta = 0.03f * powf(40.0f, (float)pv[P_ATTACK] / 127.0f); if (ta < 0.01f) ta = 0.01f;
            const float tick = (float)CONTROL_DIV / fs;
            nd.atkInc = nd.bowVmax * tick / ta; nd.relDec = BOW_VMAX * tick / trel;
        }
        nd.outGain = bow ? K_BOW * keyGainOf(M_BOW, key) : 1.0f;
        infoKey = (uint8_t)key; infoStr = (uint8_t)(beta * 100.0f + 0.5f); infoT60 = (uint16_t)((bow ? trel : T60) * 10.0f + 0.5f);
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
        v.active = true; v.gate = true; v.key = e.key; v.born = _t; v.nd = e.nd;
        v.gain = 1.0f; v.gstep = 0.0f; v.pu = 0.0f; v.rng = 0x9E3779B9u ^ (_t * 2654435761u) ^ e.key;
        v.bowing = e.nd.model == M_BOW; v.bowTarget = e.nd.bowVmax;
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
            if (v.bowing) {                                       // the bow: speed up in the attack time, down in the release time; once it has left the string the junction is linear
                if (!damped) { v.bowEnv += v.nd.atkInc; if (v.bowEnv > v.bowTarget) v.bowEnv = v.bowTarget; }
                else { v.bowEnv -= v.nd.relDec; if (v.bowEnv <= 0.0f) { v.bowEnv = 0.0f; v.bowing = false; } }
            }
            float target = 1.0f;
            if (v.fast) { target = v.gain - (1.0f / 14.0f); if (target <= 0.0f) { v.active = false; continue; } }
            v.gstep = (target - v.gain) * (1.0f / (float)CONTROL_DIV);
            if ((damped && v.quiet > 4) || v.quiet > 200) { v.active = false; continue; }
            cnt++;
        }
        voicesNow = cnt;
    }

    static HOT float _bump(float u) { if (u <= 0.0f || u >= 1.0f) return 0.0f; const float q = u * (1.0f - u); return 32.0f * q * (1.0f - 2.0f * u); }     // derivative of a smooth bump: zero mean, peak about 3

    HOT float _voice(Voice& v) {
        const NoteData& nd = v.nd;
        const bool rel = !v.gate && !v.sustained;
        const uint32_t w = v.w, m = BUF - 1;
        const float yb = v.b0[(w - (uint32_t)nd.Db) & m], yn = v.b1[(w - (uint32_t)nd.Dn) & m];
        // the bridge end: tuning all-pass, losses, inversion
        const float at = nd.at;
        float t = at * yb + v.ax - at * v.ay; v.ax = yb; v.ay = t;
        v.lp = nd.lpB * t + nd.lpA * v.lp;
        const float bridgeRefl = -(rel ? nd.lpGRel : nd.lpG) * v.lp, nutRefl = -yn;
        float add = 0.0f;
        if (v.bowing) {                                                         // the bow
            v.rng = v.rng * 1664525u + 1013904223u;
            const float r = (float)(int32_t)v.rng * 4.656612873e-10f;
            const float bv = v.bowEnv * (1.0f + _bowNoise * r);
            const float dv = bv - (bridgeRefl + nutRefl);
            float l = dv * _slope; if (l < 0.0f) l = -l; l += 0.75f; l *= l; float tb = 1.0f / (l * l); if (tb > 1.0f) tb = 1.0f;
            add = dv * tb;
        } else if (v.pu < 1.0f) {                                               // the pluck
            v.rng = v.rng * 1664525u + 1013904223u;
            const float r = (float)(int32_t)v.rng * 4.656612873e-10f;
            v.nz += 0.4f * (r - v.nz);                                          // a little low-passed noise: the scratch of the pick
            const float u = v.pu; v.pu += nd.pulseInc;
            add = nd.pulseGain * (_bump(u) + nd.scratch * 6.0f * v.nz * (u * (1.0f - u) * 4.0f));
        }
        v.b1[w & m] = bridgeRefl + add; v.b0[w & m] = nutRefl + add;
        v.w = w + 1;
        v.gain += v.gstep;
        const float out = yb * v.gain * nd.outGain;
        const float ao = out < 0.0f ? -out : out; if (ao > v.lvl) v.lvl = ao;
        return out;
    }
};
