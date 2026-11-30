#pragma once
// ============================================================
//  sdrums_fx.h  —  the gated reverb (core 1; core 0 only writes the gate time and the return level, one word each)
//
//  The classic 1980s drum sound: a big, dense, bright reverb on the snare that does NOT decay but is cut off abruptly after a set time.
//
//    send (mono sum of the instruments that have a send, before pan) -> high-pass (the kick's boom stays out) -> six damped feedback
//    combs and two all-passes per channel (the right channel's delays are a little longer: a wide image) -> GATE -> return level
//
//  * The reverb itself is long and nearly flat (feedback 0.935: it loses about 0.6 dB per trip of 28 ms), so for the first half
//    second it is a plateau, not a decay. The GATE is what ends it: it opens within GATE_ATTACK_MS of a hit that was sent to the
//    reverb, stays open for the gate time (restarted by every hit), then closes in GATE_RELEASE_MS.
//  * While the gate is closed the feedback drops to REV_FB_CLOSED, which kills the stored tail within ~100 ms: when the next hit opens
//    the gate again, nothing of the previous one comes back.
//  * Core 1 triggers the gate (open()) when it starts a voice with a send. RAM: 2 x 6 combs + 4 all-passes = 64 KB.
// ============================================================
#include <stdint.h>
#include <math.h>
#include "config.h"

#define GR_COMBS 6
struct GatedReverb {
    // ---- written by core 0 ----
    volatile uint32_t gateSamples = 8000;           // hold time
    volatile float    ret = 0.0f;                   // return level (0 = off)

    // ---- core 0 helpers ----
    static uint32_t gateSamplesOf(uint8_t v) { return (uint32_t)((GATE_MIN_MS + (GATE_MAX_MS - GATE_MIN_MS) * (float)v / 127.0f) * 0.001f * (float)SAMPLE_RATE); }
    static float    returnOf(uint8_t v)      { const float f = (float)v / 127.0f; return f * f * REV_RETURN; }

    // ---- core 1 ----
    HOT void open() { left = (int32_t)gateSamples; }
    bool active() const { return left > 0 || g > 1e-4f; }

    HOT void process(float in, float& oL, float& oR) {
        const float r = ret;
        if (r <= 0.0f) { oL = oR = 0.0f; return; }
        // the gate
        const bool open_ = left > 0;
        if (open_) { left--; g += GA; if (g > 1.0f) g = 1.0f; } else { g -= GR; if (g < 0.0f) g = 0.0f; }
        const float fb = open_ ? REV_FEEDBACK : (g > 0.0f ? REV_FEEDBACK : REV_FB_CLOSED);        // keep the sustain through the release, kill the tail after it
        dn = -dn; const float xi = in + dn;                                 // +-1e-15 (-300 dB): keeps every recursive state out of the denormal range
        hp += HP_K * (xi - hp);
        const float x = (xi - hp) * 0.035f;
        float sL = 0.0f, sR = 0.0f;
        for (int i = 0; i < GR_COMBS; i++) {
            float y = cbL[i][cpL[i]]; fL[i] = y * (1.0f - REV_DAMP) + fL[i] * REV_DAMP; cbL[i][cpL[i]] = x + fL[i] * fb; if (++cpL[i] >= CL[i]) cpL[i] = 0; sL += y;
            y = cbR[i][cpR[i]]; fR[i] = y * (1.0f - REV_DAMP) + fR[i] * REV_DAMP; cbR[i][cpR[i]] = x + fR[i] * fb; if (++cpR[i] >= CR[i]) cpR[i] = 0; sR += y;
        }
        sL = allpass(apL0, AL0, qa[0], sL); sL = allpass(apL1, AL1, qa[1], sL);
        sR = allpass(apR0, AR0, qa[2], sR); sR = allpass(apR1, AR1, qa[3], sR);
        const float k = g * g * (3.0f - 2.0f * g) * r;                    // smooth-step gate: no click at either edge
        oL = sL * k; oR = sR * k;
    }

private:
    static constexpr float GA = 1.0f / (GATE_ATTACK_MS * 0.001f * (float)SAMPLE_RATE);
    static constexpr float GR = 1.0f / (GATE_RELEASE_MS * 0.001f * (float)SAMPLE_RATE);
    static constexpr float HP_K = 0.035f;                                  // input high-pass at about 240 Hz
    static constexpr int CL[GR_COMBS] = { 1116, 1188, 1277, 1356, 1422, 1491 }, CR[GR_COMBS] = { 1139, 1211, 1300, 1379, 1445, 1514 };
    static constexpr int AL0 = 556, AL1 = 441, AR0 = 579, AR1 = 464;
    int32_t left = 0; float g = 0.0f, hp = 0.0f, dn = 1e-15f;
    float cbL[GR_COMBS][1491] = {{0}}, cbR[GR_COMBS][1514] = {{0}}, fL[GR_COMBS] = {0}, fR[GR_COMBS] = {0};
    uint16_t cpL[GR_COMBS] = {0}, cpR[GR_COMBS] = {0}, qa[4] = {0};
    float apL0[556] = {0}, apL1[441] = {0}, apR0[579] = {0}, apR1[464] = {0};
    static HOT float allpass(float* buf, int len, uint16_t& p, float x) { const float bo = buf[p]; const float y = bo - x; buf[p] = x + bo * 0.5f; if (++p >= len) p = 0; return y; }
};
