#pragma once
// ============================================================
//  omni_dsp.h  —  shared (all-voices) signal processing
//
//    Svf       2-pole TPT state-variable filter: the registration filters of the string section
//    Ensemble  3-tap modulated delay, taps 120 degrees apart, slow + fast LFO
//    Phaser    six first-order all-passes, swept by a sine LFO, with feedback (one per channel, 90 degrees apart)
//    VcfTab    cutoff tables: Chamberlin coefficient per step (brass, bass section) and all-pass coefficient per step (phaser)
//    softSat   tanh-like output limiter
//
//  Everything here runs on core 1 inside tick(): force-inlined, no libm. The tables are built once on core 0 (init), with libm.
// ============================================================
#include <stdint.h>
#include <math.h>
#include "config.h"
#include "wavetable.h"

static HOT float softSat(float x) {
    if (x >  3.0f) return  1.0f;          // the curve reaches exactly 1.0 at |x| = 3 and would keep rising (1.006 at 4):
    if (x < -3.0f) return -1.0f;          // clamping at 3 guarantees |result| <= 1, so the int16 conversion can never wrap
    const float x2 = x * x;
    return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}

// ---- Registration filter -----------------------------------------------------------
struct Svf {
    float a1 = 0, a2 = 0, a3 = 0, k = 1.0f, ic1 = 0, ic2 = 0;

    // core 0, at init only (calls tanf). Coefficients never change afterwards.
    void design(float hz, float q) {
        const float g = tanf(3.14159265f * hz / (float)SAMPLE_RATE);
        k = 1.0f / q;
        a1 = 1.0f / (1.0f + g * (g + k));
        a2 = g * a1;
        a3 = g * a2;
        ic1 = ic2 = 0.0f;
    }
    void reset() { ic1 = ic2 = 0.0f; }
    HOT bool sane() const { return ic1 > -1e6f && ic1 < 1e6f && ic2 > -1e6f && ic2 < 1e6f; }

    // lp = low-pass, bp = band-pass with UNITY peak gain, hp = high-pass
    HOT void tick(float v0, float& lp, float& bp, float& hp) {
        const float v3 = v0 - ic2;
        const float v1 = a1 * ic1 + a2 * v3;
        const float v2 = ic2 + a2 * ic1 + a3 * v3;
        ic1 = 2.0f * v1 - ic1;
        ic2 = 2.0f * v2 - ic2;
        lp = v2;
        bp = k * v1;
        hp = v0 - k * v1 - v2;
    }
};

// ---- Ensemble ------------------------------------------------------------------------
//  mono in -> 3 delay taps whose delay times are swept by a slow and a fast sine LFO
//  (phases 0 / 120 / 240 degrees) -> stereo out: tap0 left, tap1 centre, tap2 right.
#define ENS_MASK       (ENS_BUF - 1)
#define ENS_D0         (ENS_D0_MS * 0.001f * (float)SAMPLE_RATE)
#define ENS_AS         (ENS_SLOW_DEPTH_MS * 0.001f * (float)SAMPLE_RATE)
#define ENS_AF         (ENS_FAST_DEPTH_MS * 0.001f * (float)SAMPLE_RATE)
#define ENS_FAST_INC   ((uint32_t)(ENS_FAST_HZ * 4294967296.0f / (float)SAMPLE_RATE))
static_assert(ENS_BUF > 4 * (int)(ENS_D0_MS * 0.001f * SAMPLE_RATE), "ensemble buffer too small");

struct Ensemble {
    float    buf[ENS_BUF];
    uint32_t w = 0, phS = 0, phF = 0;

    void clear() { for (int i = 0; i < ENS_BUF; i++) buf[i] = 0.0f; w = 0; }

    HOT void process(float x, float depth, float shimmer, float mix, uint32_t slowInc, float& L, float& R) {
        buf[w & ENS_MASK] = x;
        phS += slowInc;
        phF += ENS_FAST_INC;
        const float K = 1.0f / 32767.0f;
        float t[3];
        for (int i = 0; i < 3; i++) {
            const uint32_t o  = (uint32_t)i * 0x55555555u;                       // 120 degrees
            const float    ss = (float)Wavetable::sine((phS + o) >> PHASE_SHIFT) * K;
            const float    sf = (float)Wavetable::sine((phF + o) >> PHASE_SHIFT) * K;
            const float    d  = ENS_D0 + depth * (ENS_AS * ss + ENS_AF * shimmer * sf);   // delay, samples (> 0)
            const uint32_t n  = (uint32_t)d;
            const float    fr = d - (float)n;
            const float    a  = buf[(w - n) & ENS_MASK];
            const float    b  = buf[(w - n - 1) & ENS_MASK];
            t[i] = a + (b - a) * fr;                                             // linear interpolation
        }
        w++;
        const float dry = 1.0f - 0.45f * mix;                                    // keeps the level about constant
        const float wet = 0.62f * mix;
        L = x * dry + wet * (t[0] + 0.6f * t[1]);
        R = x * dry + wet * (t[2] + 0.6f * t[1]);
    }
};

// ---- Tables: built once on core 0 ---------------------------------------------------------
struct OmniTab {
    float vcf[256];     // Chamberlin f = 2 sin(pi fc / fs), fc log-spaced VCF_LO_HZ .. VCF_HI_HZ
    float pha[256];     // all-pass coefficient a = (t - 1) / (t + 1), t = tan(pi fc / fs), fc log-spaced PH_LO_HZ .. PH_HI_HZ
    void init() {
        for (int i = 0; i < 256; i++) {
            const float x = (float)i * (1.0f / 255.0f);
            const float fc = VCF_LO_HZ * powf(VCF_HI_HZ / VCF_LO_HZ, x);
            vcf[i] = 2.0f * sinf(3.14159265f * fc / (float)SAMPLE_RATE);
            const float fp = PH_LO_HZ * powf(PH_HI_HZ / PH_LO_HZ, x);
            const float t = tanf(3.14159265f * fp / (float)SAMPLE_RATE);
            pha[i] = (t - 1.0f) / (t + 1.0f);
        }
    }
};

// ---- Per-voice filter: Chamberlin state-variable, low-pass out --------------------------------
struct Vcf {
    float lp = 0, bp = 0;
    void reset() { lp = bp = 0; }
    // f from OmniTab::vcf, q = damping (1/Q). Stable for f <= ~0.8 with q >= 0.3.
    HOT float lowpass(float x, float f, float q) {
        lp += f * bp;
        const float hp = x - lp - q * bp;
        bp += f * hp;
        if (!(lp > -50.0f && lp < 50.0f)) { lp = 0; bp = 0; }                 // runaway guard (cannot happen in range; costs one compare)
        return lp;
    }
};

// ---- Phaser ----------------------------------------------------------------------------------
struct Phaser {
    float z[PH_STAGES];
    float fbState = 0.0f;
    void clear() { for (int i = 0; i < PH_STAGES; i++) z[i] = 0.0f; fbState = 0.0f; }
    // a: all-pass coefficient from the table, fb: feedback (-0.9 .. 0.9), mix: 0 dry .. 1 (wet = equal amounts: the notches)
    HOT float process(float x, float a, float fb, float mix) {
        float y = x + fb * fbState;
        for (int i = 0; i < PH_STAGES; i++) {
            const float o = a * y + z[i];
            z[i] = y - a * o;
            y = o;
        }
        if (!(y > -100.0f && y < 100.0f)) { clear(); y = 0.0f; }
        fbState = y;
        return x + (y - x) * (0.5f * mix);                                  // mix = 1: the equal sum of dry and all-passed signal (deep notches)
    }
};
