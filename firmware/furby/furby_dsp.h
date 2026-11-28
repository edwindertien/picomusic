#pragma once
// ============================================================
//  furby_dsp.h  —  shared (all-voices) signal processing
//
//    Shelf     high-shelf biquad ("bright")
//    Ensemble  3-tap modulated delay, taps 120 degrees apart, slow + fast LFO: thickens the sound
//    softSat   tanh-like output limiter (gentle: linear for small signals)
//
//  Everything here runs on core 1 inside tick(): force-inlined, no libm.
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

// ---- Brightness: one high-shelf biquad on the summed voices ------------------------------------------------
//  The LPC resynthesis comes out slightly dull above 3 kHz and a little heavy below 300 Hz compared with the cleaned
//  originals (measured on the 178 Furby sounds); +3 dB of shelf puts that right, the BRIT knob moves it from -3 to +9 dB.
//  Coefficients are computed by core 0 (calls libm), core 1 only runs the filter.
struct Shelf {
    volatile float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;   // plain floats written by core 0 as a set; a torn update
    float z1 = 0, z2 = 0;                                     // is harmless (one block of slightly wrong gain)
    void design(float hz, float gainDb) {                     // RBJ high shelf, slope S = 1
        const float A = powf(10.0f, gainDb / 40.0f), w = 2.0f * 3.14159265f * hz / (float)SAMPLE_RATE;
        const float cw = cosf(w), sw = sinf(w), al = sw * 0.5f * sqrtf(2.0f);
        const float sqA = sqrtf(A) * 2.0f * al;
        const float n0 = (A + 1) - (A - 1) * cw + sqA;
        b0 = (A * ((A + 1) + (A - 1) * cw + sqA)) / n0;
        b1 = (-2 * A * ((A - 1) + (A + 1) * cw)) / n0;
        b2 = (A * ((A + 1) + (A - 1) * cw - sqA)) / n0;
        a1 = (2 * ((A - 1) - (A + 1) * cw)) / n0;
        a2 = ((A + 1) - (A - 1) * cw - sqA) / n0;
    }
    HOT float tick(float x) {                                 // transposed direct form II
        const float y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
    HOT bool sane() const { return z1 > -1e6f && z1 < 1e6f && z2 > -1e6f && z2 < 1e6f; }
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
