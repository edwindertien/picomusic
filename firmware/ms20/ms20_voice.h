#pragma once
// ============================================================
//  ms20_voice.h  —  the one voice of the MS-20 style synth: VCO1 + VCO2 (+ ring modulator) + noise -> HPF -> LPF -> VCA.   Mono.
//
//  Modelled on the Korg MS-20 (1978): two oscillators, a modulation generator (MG), two envelope generators (EG1: delay - attack - release for
//  pitch and filter modulation; EG2: ADSR for the amplifier), and the famous pair of 12 dB/oct filters, high-pass first, then low-pass, each
//  with its own PEAK. Values and ranges are from memory and from the manual's general description, not measured on a real MS-20.
//
//  THREADING: `p` is written by core 0 (derive(), one aligned word per field, a mix of old and new values for one control tick is harmless);
//  everything else belongs to core 1.
//
//  Per control tick (16 samples): MG, envelopes, portamento, oscillator increments and pulse width, both filter cutoffs, amplitude.
//  Cutoffs are computed in OCTAVES:  knob + key * (pitch - KEY_ROOT)/12 + EG1 depth * EG1 + MG depth * MG, so tracking and modulation depth
//  are exact octaves and the control path needs no libm.
// ============================================================
#include <stdint.h>
#include "config.h"
#include "ms20_tables.h"
#include "ms20_dsp.h"
#include "ms20_params.h"

#define INC_C   (440.0f * 4294967296.0f / (float)SAMPLE_RATE)      // phase increment of 440 Hz

struct MParams {
    float volGain = 0.25f;
    float m1 = 0, m2 = 0, mN = 0;
    float semi1 = 0, semi2 = 0, pw = 0.5f;
    uint8_t w1 = 0, w2 = 0, mgw = 0;
    float mgInc = 0.0f, mgPit = 0, mgPw = 0, mgHp = 0, mgLp = 0;                       // MG phase increment per control tick (0..1), depths
    float hpOct = 0, lpOct = 4.0f, kH = 1.4142f, kL = 1.4142f, keyAmt = 0.0f, e1l = 0, e1h = 0, e1p = 0;
    int32_t e1Delay = 0;
    float e1Att = 1.0f, e1Rel = 0.9f, e2Att = 1.0f, e2Dec = 0.9f, e2Sus = 1.0f, e2Rel = 0.9f;
    float glideK = 1.0f, chk = 0.5f;
};

struct Ms20Voice {
    MParams p;
    // ---- state (core 1) ----
    bool     gate = false, panicking = false;
    float    pitch = 36.0f, tgt = 36.0f;
    uint32_t ph1 = 0, ph2 = 0, inc1 = 0, inc2 = 0, rng = 1, mgPh = 0, rng2 = 12345;
    float    dt1 = 0, dt2 = 0, pwNow = 0.5f, mgSh = 0.0f;
    Eg1      eg1;
    Env      eg2;
    Svf      hp, lp;
    float    amp = 0.0f, ampStep = 0.0f;
    bool     seeded = false;

    // =====================================================================
    //  core 0: knob values -> coefficients
    // =====================================================================
    void derive(const uint8_t* v) {
        p.w1 = (uint8_t)wav1Of(v[P_WAV1]); p.w2 = (uint8_t)wav2Of(v[P_WAV2]); p.mgw = (uint8_t)mgWavOf(v[P_MGW]);
        p.semi1 = octOf(v[P_OCT1]) * 12.0f;
        p.semi2 = octOf(v[P_OCT2]) * 12.0f + pit2Of(v[P_PIT2]);
        p.pw = pwOf(v[P_PW]);
        p.m1 = mixOf(v[P_MIX1]); p.m2 = mixOf(v[P_MIX2]); p.mN = mixOf(v[P_NOISE]);
        const float vf = v[P_VOL] / 127.0f;
        p.volGain = vf * vf * OUT_GAIN;
        p.mgInc = mgHzOf(v[P_MGR]) * (float)CONTROL_DIV / (float)SAMPLE_RATE;
        p.mgPit = mPitOf(v[P_MPIT]); p.mgPw = mPwOf(v[P_MPW]); p.mgHp = p.mgLp = mFiltOf(v[P_MFIL]);
        p.hpOct = cutOctOf(v[P_HPF]); p.lpOct = cutOctOf(v[P_LPF]);
        p.kH = dampOf(v[P_HPK]); p.kL = dampOf(v[P_LPK]);
        p.keyAmt = v[P_KEY] / 127.0f;
        p.e1l = bipOctsOf(v[P_E1L]); p.e1h = bipOctsOf(v[P_E1H]); p.e1p = bipSemiOf(v[P_E1P]);
        p.e1Delay = (int32_t)(delaySecOf(v[P_E1D]) * (float)SAMPLE_RATE / (float)CONTROL_DIV);
        p.e1Att = rate(attackSecOf(v[P_E1A])); p.e1Rel = decayCoef(timeSecOf(v[P_E1R]));
        p.e2Att = rate(attackSecOf(v[P_E2A])); p.e2Dec = decayCoef(timeSecOf(v[P_E2D])); p.e2Rel = decayCoef(timeSecOf(v[P_E2R]));
        p.e2Sus = v[P_E2S] / 127.0f;
        p.glideK = v[P_PORT] < 1 ? 1.0f : 1.0f - decayCoef(glideSecOf(v[P_PORT]));        // fraction of the remaining distance per tick
        p.chk = decayCoef(0.012f);
    }
    // phase increment for a pitch in semitones; capped at ~17 kHz (above that the uint32 would overflow and the pitch is past Nyquist anyway)
    static HOT uint32_t incFor(float semis) {
        float x = (semis - 69.0f) * (1.0f / 12.0f);
        if (x > 5.3f) x = 5.3f;
        return (uint32_t)(INC_C * exp2fast(x));
    }
    static float rate(float seconds) { const float r = (float)CONTROL_DIV / ((float)SAMPLE_RATE * seconds); return r > 1.0f ? 1.0f : r; }

    // =====================================================================
    //  core 1
    // =====================================================================
    HOT bool active() const { return eg2.stage != E_IDLE; }

    void noteOn(float note, float vel01, bool legato, bool acc) {
        tgt = note; panicking = false; (void)vel01; (void)acc;        // the MS-20 has neither velocity nor accent
        const bool wasGate = gate;
        const bool glide = p.glideK < 1.0f && (gate || active());                          // portamento glides from the last pitch, whenever a note is still sounding
        if (!glide) pitch = note;
        if (!active()) { hp.reset(hp.g); lp.reset(lp.g); ph1 = ph2 = 0; seeded = false; }  // clean start from silence
        gate = true;
        if (!(legato && wasGate)) { eg1.trigger(p.e1Delay); eg2.trigger(); }              // the MS-20 retriggers on every key; overlapping (legato / slide) notes do not
    }
    void gateOff() { gate = false; eg1.release(); eg2.release(); }
    void panic()   { gate = false; panicking = true; eg1.release(); eg2.release(); }

    HOT float mgValue() {
        const float t = (float)mgPh * (1.0f / 4294967296.0f);
        switch (p.mgw) {
            case 0:  return 4.0f * (t < 0.5f ? t : 1.0f - t) - 1.0f;                       // triangle
            case 1:  return 1.0f - 2.0f * t;                                                // falling saw
            case 2:  return t < 0.5f ? 1.0f : -1.0f;                                        // square
            default: return mgSh;                                                           // sample & hold
        }
    }

    HOT void control(float bend) {
        const uint32_t prev = mgPh;
        mgPh += (uint32_t)(p.mgInc * 4294967296.0f);
        if (mgPh < prev) mgSh = noiseF(rng2);                                              // S&H: a new random value at every MG cycle
        const float mg = mgValue();
        eg1.step(p.e1Att, p.e1Rel);
        eg2.step(p.e2Att, p.e2Dec, p.e2Sus, panicking ? p.chk : p.e2Rel);
        pitch += (tgt - pitch) * p.glideK;
        if (!active()) return;
        const float pk = pitch + bend;                                                      // pitch the keyboard sends (key tracking uses this)
        const float pp = pk + p.mgPit * mg + p.e1p * eg1.level;
        inc1 = incFor(pp + p.semi1);
        inc2 = incFor(pp + p.semi2);
        dt1 = (float)inc1 * (1.0f / 4294967296.0f); dt2 = (float)inc2 * (1.0f / 4294967296.0f);
        float w = p.pw + p.mgPw * mg; if (w < 0.05f) w = 0.05f; if (w > 0.95f) w = 0.95f;
        pwNow = w;

        const float tr = p.keyAmt * (pk - (float)KEY_ROOT) * (1.0f / 12.0f);
        float xh = p.hpOct + tr + p.e1h * eg1.level + p.mgHp * mg;
        float xl = p.lpOct + tr + p.e1l * eg1.level + p.mgLp * mg;
        xh = xh < 0.0f ? 0.0f : xh > FILTER_OCTAVES ? FILTER_OCTAVES : xh;
        xl = xl < 0.0f ? 0.0f : xl > FILTER_OCTAVES ? FILTER_OCTAVES : xl;
        hp.k = p.kH; lp.k = p.kL;
        hp.setTarget(tanLookup(xh)); lp.setTarget(tanLookup(xl));
        if (!hp.sane()) hp.reset(hp.g);                                                     // numerical blow-up: reset instead of screaming
        if (!lp.sane()) lp.reset(lp.g);

        const float ampTgt = eg2.level * p.volGain;
        ampStep = (ampTgt - amp) * (1.0f / (float)CONTROL_DIV);
    }

    HOT float render() {
        ph1 += inc1; ph2 += inc2;
        float x = 0.0f;
        if (p.m1 > 0.0f) x += p.m1 * wave1();
        if (p.m2 > 0.0f) x += p.m2 * wave2();
        if (p.mN > 0.0f) x += p.mN * noiseF(rng);
        x = x * INPUT_SCALE * 2.0f + 1e-5f * noiseF(rng);                                // the dither starts a self-oscillation from silence
        float h, l, d;
        hp.step(x, h, d);
        lp.step(h, d, l);
        amp += ampStep;
        return l * amp;
    }
    HOT float wave1() const {
        switch (p.w1) { case 0: return oscSaw(ph1, dt1); case 1: return oscTri(ph1); case 2: return oscPulse(ph1, dt1, 0.5f); default: return oscPulse(ph1, dt1, pwNow); }
    }
    HOT float wave2() const {
        switch (p.w2) { case 0: return oscSaw(ph2, dt2); case 1: return oscPulse(ph2, dt2, 0.5f); case 2: return oscTri(ph2);
                        default: return oscPulse(ph1, dt1, 0.5f) * oscPulse(ph2, dt2, 0.5f); }   // ring modulator: VCO1 x VCO2
    }
};
