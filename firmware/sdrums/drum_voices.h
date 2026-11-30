#pragma once
// ============================================================
//  drum_voices.h  —  the 16 sample voices of the sampled drum machine
//
//  One voice per instrument (like the original machines): a hit restarts the sample. The sample is read from flash with linear
//  interpolation at a resampling ratio set by TUNE (+-1 octave), shaped by an exponential DECAY (knob at 127 = the sample as recorded)
//  and a one-pole TONE low-pass (knob at the top = open), and scaled by the velocity.
//
//  THREADING: each voice has a trigger mailbox (core 0: write trigVel, barrier, ++trigSeq; core 1 compares with trigSeen). Everything
//  else is written by core 1 only; the DParams words are written by core 0 when a knob changes, one aligned word each. The kit (which
//  sample an instrument plays) is NOT touched by core 0: core 0 only requests a kit (DrumManager::kitReq); core 1 switches it between
//  two samples (see DrumManager::_control), so a voice can never read a sample that is being replaced.
//
//  Envelopes are advanced once per control tick (16 samples) and linearly interpolated.
// ============================================================
#include <stdint.h>
#include <math.h>
#include "config.h"
#include "drum_dsp.h"
#include "drum_params.h"
#include "sdrums_rom.h"

// Derived, per-instrument sound parameters (core 0 writes; core 1 reads)
struct DParams {
    float gL = 0.5f, gR = 0.5f;                 // level x pan
    float ratio = 1.0f;                         // samples advanced per output sample (TUNE)
    float dec = 1.0f;                           // decay coefficient per control tick (1 = none)
    float chk = 0.5f;                           // choke coefficient per control tick
    float tone = 1.0f;                          // one-pole coefficient (1 = bypass)
    bool  toneOn = false;
    float send = 0.0f;                          // gated reverb send (0..1), set from the kit by core 1 at a kit change / by core 0 from the knobs
};

struct DrumVoice {
    // ---- trigger mailbox ----
    volatile uint8_t trigSeq = 0, trigVel = 0;
    // ---- sound parameters ----
    DParams p;
    // ---- state (core 1) ----
    bool     live = false, choked = false;
    uint8_t  trigSeen = 0;
    const int16_t* d = nullptr;                 // the sample being played (snapshot at trigger)
    uint32_t n = 0;
    float    pos = 0.0f, vel = 0.0f, env = 1.0f, envA = 1.0f, envD = 0.0f, z = 0.0f;
    int      ct = 0;

    // =====================================================================
    //  core 0: knob values -> sound parameters
    // =====================================================================
    void derive(int inst, const uint8_t* v) {
        const float lvl = v[0] / 127.0f;
        const float pan = v[4] / 127.0f * 1.57079633f;
        p.gL = lvl * lvl * VOICE_GAIN * cosf(pan);
        p.gR = lvl * lvl * VOICE_GAIN * sinf(pan);
        p.ratio = powf(2.0f, ((float)v[1] - 64.0f) * (1.0f / 64.0f));              // 0.5 .. 2 (+- 1 octave)
        p.dec = v[2] >= 120 ? 1.0f : expDecayCoef(DECAY_MIN_S * powf(DECAY_RANGE, (float)v[2] / 120.0f));
        p.chk = expDecayCoef(CHOKE_MS * 0.001f);
        p.toneOn = v[3] < 124;
        p.tone = p.toneOn ? onePoleCoef(TONE_MIN_HZ * powf(TONE_MAX_HZ / TONE_MIN_HZ, (float)v[3] / 124.0f)) : 1.0f;
        (void)inst;
    }

    // =====================================================================
    //  core 1
    // =====================================================================
    void trigger(const Sample& s, float v01) {
        d = s.d; n = s.n; pos = 0.0f; vel = v01 * v01 * 0.5f + v01 * 0.5f;        // a touch of curve: soft hits are softer than linear
        live = (d != nullptr && n > 1); choked = false; ct = 0; env = 1.0f; envA = 1.0f; envD = 0.0f; z = 0.0f;
    }

    // once per control tick
    HOT void control() {
        ct++;
        const float c = choked ? p.chk : p.dec;
        envA = env; env *= c;
        envD = (env - envA) * (1.0f / (float)CONTROL_DIV);
        if (env < 1e-3f) live = false;
    }

    // once per sample, only while live
    HOT float render() {
        const uint32_t i = (uint32_t)pos;
        if (i + 1 >= n) { live = false; return 0.0f; }
        const float fr = pos - (float)i;
        const float a = (float)d[i], b = (float)d[i + 1];
        float s = (a + (b - a) * fr) * (1.0f / 32768.0f);
        if (p.toneOn) { z += p.tone * (s - z); s = z; }
        s *= vel * envA;
        envA += envD;
        pos += p.ratio;
        return s;
    }
};
