#pragma once
// ============================================================
//  ms20_tables.h  —  tables built ONCE at boot (core 0, libm allowed), read-only afterwards (core 1)
//
//  1. MT_G: g = tan(pi f / fs) for the two zero-delay-feedback (TPT) state-variable filters. Entry i belongs to
//     f = FILTER_MIN_HZ * 2^(i / FILTER_STEPS_PER_OCTAVE). The TPT form is stable for every g, so the cutoff can reach
//     the top of the audio band; a lookup in OCTAVES keeps keyboard tracking and envelope depth exact and the control
//     path free of libm.
//  2. 2^(i/256) for the fast exp2 used by the oscillator pitch.
// ============================================================
#include <stdint.h>
#include "config.h"

#define MT_NF   ((int)(FILTER_OCTAVES * FILTER_STEPS_PER_OCTAVE) + 2)
extern float MT_G[MT_NF + 1];
extern float MT_E2[258];
void ms20_tables_init();

// 2^x for |x| < 100, error < 1e-6 relative (0.002 cent)
static HOT float exp2fast(float x) {
    if (x < -100.0f) x = -100.0f;
    if (x >  100.0f) x =  100.0f;
    int n = (int)x; if ((float)n > x) n--;
    const float fi = (x - (float)n) * 256.0f;
    const int   i  = (int)fi;
    const float m  = MT_E2[i] + (MT_E2[i + 1] - MT_E2[i]) * (fi - (float)i);
    union { uint32_t u; float f; } b; b.u = (uint32_t)(n + 127) << 23;
    return m * b.f;
}

// g for a cutoff given in OCTAVES above FILTER_MIN_HZ (linear interpolation in the table)
static HOT float tanLookup(float oct) {
    float x = oct * (float)FILTER_STEPS_PER_OCTAVE;
    if (x < 0.0f) x = 0.0f;
    if (x > (float)(MT_NF - 1)) x = (float)(MT_NF - 1);
    const int i = (int)x; const float fr = x - (float)i;
    return MT_G[i] + (MT_G[i + 1] - MT_G[i]) * fr;
}
