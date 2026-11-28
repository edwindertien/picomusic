#pragma once
// ============================================================
//  choir_voice.h  —  one sung note
//
//    glottal source = PolyBLEP saw  (+ optional 2nd saw, detuned = unison)  (+ optional saw one octave down)
//    x note envelope (linear attack / hold / linear release, applied squared) x velocity
//
//  The voice does NOT filter: it adds its source to ONE shared bus and its envelope to a second bus (which scales
//  the breath noise). The five formant filters, the breath noise and the ensemble live in ChoirManager. A voice
//  costs 1-3 PolyBLEP saws per sample, independent of the vowel.
//
//  THREADING CONTRACT (identical to the string machine and the analog synth)
//    live == 0 : the voice belongs to core 0. It may write ANY field, then publishes with
//                __dmb(); live = 1;
//    live == 1 : the voice belongs to core 1. Core 0 may only increment relReq / fastReq and
//                read level. Core 1 sets live = 0 itself (last access) when the envelope ended.
// ============================================================
#include <stdint.h>
#include <hardware/sync.h>        // __dmb()
#include "config.h"
#include "choir_params.h"

static inline float hzToInc(float hz) { return hz * (4294967296.0f / (float)SAMPLE_RATE); }
static inline float envRate(float seconds) { return 1.0f / (seconds * (float)SAMPLE_RATE); }

#define STEAL_RATE  (1000.0f / ((float)STEAL_RELEASE_MS * (float)SAMPLE_RATE))

// Engine values derived from the knobs by core 0 (ChoirManager::_derive). Single words; core 1 reads.
struct EngineParams {
    // source
    float    buzz = 1.0f;                   // voiced level
    float    noiseW = 0.0f;                 // breath noise level (relative to the summed voice envelopes)
    float    subW = 0.0f;                   // sub-octave saw level
    bool     unison = false;
    float    detuneRatio = 1.0f;
    float    tiltA = 0.5f;                  // source low-pass coefficient (brightness)
    // note envelope
    float    atkRate = 0.01f, relRate = 0.001f;
    // modulation
    float    modDepth = 0.0f;               // vibrato depth, semitones
    uint32_t vibInc = 0;
    float    bend = 0.0f;                   // pitch bend, semitones
    // vowel
    float    vowelPos = 0.0f;               // 0..4 (a e i o u), the knob
    float    voicePos = 2.0f;               // 0..3 (bass tenor alto soprano)
    float    sizeScale = 1.0f;              // formant frequency factor
    float    bwScale = 1.0f;                // formant bandwidth factor
    float    talkDepth = 0.0f;              // 0..1: how far the vowel follows the random sequence
    uint32_t talkInc = 0;                   // random-vowel phase increment per control tick
    float    glideCoef = 0.5f;              // vowel slew per control tick
    // shared sections
    float    ensDepth = 1.0f, ensShimmer = 0.5f, ensMix = 1.0f;
    uint32_t ensSlowInc = 0;
    float    gain = 0.01f;                  // output gain (full scale = 1.0)
};

// ---- PolyBLEP saw ----------------------------------------------------------------------
static HOT float polyBlep(float t, float dt) {
    if (t < dt)          { const float x = t / dt;            return x + x - x * x - 1.0f; }
    if (t > 1.0f - dt)   { const float x = (t - 1.0f) / dt;   return x * x + x + x + 1.0f; }
    return 0.0f;
}
static HOT float sawBlep(float t, float dt) { return 2.0f * t - 1.0f - polyBlep(t, dt); }

struct ChoirVoice {
    enum : uint8_t { IDLE = 0, ATTACK, HOLD, RELEASE };

    // ---- shared between cores ----
    volatile uint8_t live = 0, relReq = 0, fastReq = 0;

    // ---- core 0 while !live, core 1 while live ----
    uint32_t ph = 0, ph2 = 0, ph3 = 0, inc = 0, inc2 = 0, inc3 = 0;
    float    noteInc = 0.0f, vel = 1.0f;
    float    dt = 0, dt2 = 0, dt3 = 0;
    bool     ok = false, ok2 = false, ok3 = false;       // below ~0.45 fs?
    uint8_t  st = IDLE;
    float    level = 0.0f, atk = 0.01f, rel = 0.001f;
    float    amp = 0, ampTgt = 0, ampStep = 0;
    uint8_t  relSeen = 0, fastSeen = 0, ctr = 1;

    float levelNow() const { return level; }     // core 0 may read (stale is fine)

    // ---- core 0, only while live == 0 ----
    void start(float noteInc_, uint8_t velocity, const EngineParams& p, float modRatio, uint32_t seed) {
        noteInc = noteInc_;
        vel = 0.45f + 0.55f * ((float)velocity * (1.0f / 127.0f));       // soft singing is quieter, never silent
        ph  = seed * 2654435761u;                // random start phases: no coherent doubling when a key is retriggered
        ph2 = (seed ^ 0x9E3779B9u) * 2246822519u;
        ph3 = (seed ^ 0x85EBCA6Bu) * 3266489917u;
        st = ATTACK; level = 0.0f; atk = p.atkRate; rel = p.relRate;
        amp = ampTgt = ampStep = 0.0f;
        relSeen = relReq; fastSeen = fastReq;
        control(p, modRatio);                    // prime the first block
        ctr = CONTROL_DIV;
    }

    // ---- core 1: once per CONTROL_DIV samples ----
    HOT void control(const EngineParams& p, float modRatio) {
        if (st == IDLE) {                        // finished during the previous block: amp has ramped to zero
            __dmb();
            live = 0;                            // LAST access to this voice
            return;
        }
        const uint8_t fr = fastReq, rr = relReq;
        if (fr != fastSeen)      { fastSeen = fr; relSeen = rr; rel = STEAL_RATE; st = RELEASE; }
        else if (rr != relSeen)  { relSeen = rr;  rel = p.relRate; st = RELEASE; }   // release time read at key-up

        if (st == ATTACK)        { level += atk * (float)CONTROL_DIV; if (level >= 1.0f) { level = 1.0f; st = HOLD; } }
        else if (st == RELEASE)  { level -= rel * (float)CONTROL_DIV; if (level <= 0.0f) { level = 0.0f; st = IDLE; } }

        amp = ampTgt;                            // amplitude: level squared (closer to an exponential release)
        ampTgt = level * level * vel;
        ampStep = (ampTgt - amp) * (1.0f / (float)CONTROL_DIV);

        const float base = noteInc * modRatio;
        inc = (uint32_t)base;
        dt  = base * (1.0f / 4294967296.0f);
        ok  = dt < 0.45f;
        inc2 = (uint32_t)(base * p.detuneRatio);
        dt2  = dt * p.detuneRatio;
        ok2  = dt2 < 0.45f;
        inc3 = (uint32_t)(base * 0.5f);
        dt3  = dt * 0.5f;
        ok3  = true;
    }

    // ---- core 1: once per sample; adds this voice to the source bus ----
    HOT void render(const EngineParams& p, float modRatio, float& src, float& envSum) {
        if (--ctr == 0) {
            ctr = CONTROL_DIV;
            control(p, modRatio);
            if (!live) return;
        }
        const float K = 1.0f / 4294967296.0f;
        ph += inc;
        float s = 0.0f;
        if (ok) {
            s = sawBlep((float)ph * K, dt);
            if (p.unison) { ph2 += inc2; if (ok2) s = 0.5f * (s + sawBlep((float)ph2 * K, dt2)); }
        }
        if (p.subW > 0.0f) { ph3 += inc3; s += p.subW * sawBlep((float)ph3 * K, dt3); }
        src    += s * amp;
        envSum += amp;
        amp += ampStep;
    }
};
