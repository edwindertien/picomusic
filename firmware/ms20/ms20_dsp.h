#pragma once
// ============================================================
//  ms20_dsp.h  —  oscillators (PolyBLEP), the two MS-20-style filters, envelopes. Core 1, force-inlined, no libm.
// ============================================================
#include <stdint.h>
#include "config.h"
#include "ms20_tables.h"

static HOT float polyBlep(float t, float dt) {
    if (t < dt)         { t /= dt;          return t + t - t * t - 1.0f; }
    if (t > 1.0f - dt)  { t = (t - 1.0f) / dt; return t * t + t + t + 1.0f; }
    return 0.0f;
}
static HOT float oscSaw(uint32_t ph, float dt) {
    const float t = (float)ph * (1.0f / 4294967296.0f);
    return 2.0f * t - 1.0f - polyBlep(t, dt);
}
// pulse of width pw (0..1); pw = 0.5 is the square wave. Both edges are band-limited.
static HOT float oscPulse(uint32_t ph, float dt, float pw) {
    const float t = (float)ph * (1.0f / 4294967296.0f);
    float t2 = t + (1.0f - pw); if (t2 >= 1.0f) t2 -= 1.0f;
    return (t < pw ? 1.0f : -1.0f) + polyBlep(t, dt) - polyBlep(t2, dt);
}
static HOT float oscTri(uint32_t ph) {
    const float t = (float)ph * (1.0f / 4294967296.0f);
    return 4.0f * (t < 0.5f ? t : 1.0f - t) - 1.0f;
}
static HOT float noiseF(uint32_t& s) { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return (float)(int32_t)s * (1.0f / 2147483648.0f); }

// tanh-like Pade [3/2]; reaches exactly 1.0 at |x| = 3 and is clamped there
static HOT float softSat(float x) {
    if (x >  3.0f) return  1.0f;
    if (x < -3.0f) return -1.0f;
    const float x2 = x * x;
    return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}

// ---- 12 dB/oct state-variable filter, zero-delay feedback (TPT), with a nonlinear damping term ------------------------------------------
//  The MS-20's two filters are 2-pole with a "peak" control that turns them into oscillators and, past that, makes them scream: the
//  feedback path clips. Here the damping is  k + SVF_VDP * s1^2  (a van der Pol oscillator): with PEAK below the threshold nothing
//  changes at small signals; with PEAK at the top, k is slightly negative and the oscillation grows until the extra damping balances
//  it, at a bounded level (about sqrt(-k / SVF_VDP)) and, because only the damping is nonlinear, IN TUNE with the cutoff. Driven hard, a
//  high PEAK compresses and distorts. This is a model of the sound, not a component-level copy of the Korg-35 circuit.
//  k is the damping (2 = no resonance of any kind, sqrt(2) = Butterworth, 0 = undamped, < 0 = self-oscillating).
#define SVF_VDP 0.4f
static HOT float clampS(float x) { return x > 8.0f ? 8.0f : x < -8.0f ? -8.0f : x; }
struct Svf {
    float s1 = 0, s2 = 0, g = 0.05f, gStep = 0.0f, k = 1.4142f;
    HOT void setTarget(float gT) { gStep = (gT - g) * (1.0f / (float)CONTROL_DIV); }
    void reset(float g0) { s1 = s2 = 0.0f; g = g0; gStep = 0.0f; }
    HOT bool sane() const { return s1 > -24.0f && s1 < 24.0f && s2 > -24.0f && s2 < 24.0f; }
    HOT void step(float x, float& hp, float& lp) {
        g += gStep;
        const float kk = k + SVF_VDP * s1 * s1;
        hp = (x - (kk + g) * s1 - s2) / (1.0f + g * (kk + g));
        const float bp = g * hp + s1;
        lp = g * bp + s2;
        s1 = clampS(bp + g * hp);                                                   // the integrators run into their rails (+-8), as in the analog circuit
        s2 = clampS(lp + g * bp);
    }
};

// ---- ADSR: linear attack, exponential decay / release (like an analog RC), advanced once per control tick ----
enum : uint8_t { E_IDLE, E_ATTACK, E_DECAY, E_SUSTAIN, E_RELEASE };
struct Env {
    float level = 0.0f; uint8_t stage = E_IDLE;
    HOT void trigger()  { stage = E_ATTACK; }
    HOT void release()  { if (stage != E_IDLE) stage = E_RELEASE; }
    HOT void kill()     { stage = E_IDLE; level = 0.0f; }
    HOT void step(float aRate, float dC, float sus, float rC) {
        switch (stage) {
            case E_ATTACK:  level += aRate; if (level >= 1.0f) { level = 1.0f; stage = E_DECAY; } break;
            case E_DECAY:   level = sus + (level - sus) * dC; if (level - sus < 1e-4f && level - sus > -1e-4f) { level = sus; stage = E_SUSTAIN; } break;
            case E_SUSTAIN: level = sus; break;
            case E_RELEASE: level *= rC; if (level < 1e-4f) { level = 0.0f; stage = E_IDLE; } break;
            default: break;
        }
    }
};

// ---- EG1 of the MS-20: delay - attack - (hold while the key is down) - release.  Drives pitch and the two filters. -----------------------
enum : uint8_t { G1_IDLE, G1_DELAY, G1_ATTACK, G1_HOLD, G1_RELEASE };
struct Eg1 {
    float level = 0.0f; uint8_t stage = G1_IDLE; int32_t wait = 0;
    HOT void trigger(int32_t delayTicks) { level = 0.0f; wait = delayTicks; stage = delayTicks > 0 ? G1_DELAY : G1_ATTACK; }
    HOT void release()  { if (stage != G1_IDLE) stage = G1_RELEASE; }
    HOT void kill()     { stage = G1_IDLE; level = 0.0f; }
    HOT void step(float aRate, float rC) {
        switch (stage) {
            case G1_DELAY:   if (--wait <= 0) stage = G1_ATTACK; break;
            case G1_ATTACK:  level += aRate; if (level >= 1.0f) { level = 1.0f; stage = G1_HOLD; } break;
            case G1_RELEASE: level *= rC; if (level < 1e-4f) { level = 0.0f; stage = G1_IDLE; } break;
            default: break;
        }
    }
};
