#pragma once
// ============================================================
//  omni_voice.h  —  one note of the Omni
//
//  Two kinds of voice (decided when the note starts, by the split key):
//
//   NORMAL  one phase accumulator -> saw 16' (phase), saw 8' (phase << 1), saw 4' (phase << 2): the string-section footage buses.
//           optional detuned second 8' saw (unison). The BRASS section is also made here: two 8' saws (one detuned 7 cents)
//           through THIS voice's own low-pass whose cutoff swells open after the key goes down (BRAT, BREN) and closes on release.
//   BASS    the bass section: saw + square at the played pitch through a low-pass with a decaying filter envelope (BSEN, BSDC),
//           fast attack. Monophonic: core 0 silences the previous bass voice when a new bass note starts.
//
//  The string registrations are filtered, summed and given the ensemble in OmniManager; a voice only adds to the buses.
//
//  THREADING CONTRACT (identical to the string machine and the analog synth)
//    live == 0 : the voice belongs to core 0. It may write ANY field, then publishes with __dmb(); live = 1;
//    live == 1 : the voice belongs to core 1. Core 0 may only increment relReq / fastReq and read level. Core 1 sets live = 0
//                itself (last access) when the envelope has ended.
// ============================================================
#include <stdint.h>
#include <hardware/sync.h>        // __dmb()
#include "config.h"
#include "omni_params.h"
#include "omni_dsp.h"

static inline float hzToInc(float hz) { return hz * (4294967296.0f / (float)SAMPLE_RATE); }
static inline float envRate(float seconds) { return 1.0f / (seconds * (float)SAMPLE_RATE); }

#define STEAL_RATE   (1000.0f / ((float)STEAL_RELEASE_MS * (float)SAMPLE_RATE))
#define BASS_ATK_RATE (1000.0f / (BASS_ATTACK_MS * (float)SAMPLE_RATE))
#define BASS_REL_RATE (1000.0f / (BASS_RELEASE_MS * (float)SAMPLE_RATE))

// Engine values derived from the knobs by core 0 (OmniManager::_derive). Single words; core 1 reads.
struct EngineParams {
    float    wS16 = 0, wCello = 0, wViola = 0, wViolin = 0;       // string registrations: weight after the filters (0 = off)
    bool     use16 = false, use8 = false, use4 = false;
    float    wBrass = 0, wBassSec = 0;                            // brass and bass section levels (0 = off)
    float    atkRate = 0.01f, relRate = 0.001f;
    bool     unison = false;
    float    detuneRatio = 1.0f;
    float    brassRatio = 1.0f;                                   // the brass's second saw
    float    brSwell = 0.01f;                                     // brass filter envelope: rise per control tick
    int      brBase = 100, brDepth = 80;                          // table steps
    int      bsBase = 100, bsDepth = 80;
    float    bsDecay = 0.99f;                                     // bass filter envelope: multiplier per control tick
    int      splitKey = 0;                                        // keys below it play the bass section (0 = no split)
    float    modDepth = 0.0f; uint32_t vibInc = 0; float bend = 0.0f;
    float    toneA = 0.5f;
    float    ensDepth = 1.0f, ensShimmer = 0.5f, ensMix = 1.0f;
    uint32_t ensSlowInc = 0;
    uint32_t phInc = 0; float phDepth = 0.0f, phFb = 0.0f, phMix = 0.0f;
    float    gain = 0.01f;
};

// ---- PolyBLEP saw ----------------------------------------------------------------------
static HOT float polyBlep(float t, float dt) {
    if (t < dt)          { const float x = t / dt;            return x + x - x * x - 1.0f; }
    if (t > 1.0f - dt)   { const float x = (t - 1.0f) / dt;   return x * x + x + x + 1.0f; }
    return 0.0f;
}
static HOT float sawBlep(float t, float dt) { return 2.0f * t - 1.0f - polyBlep(t, dt); }

struct OmniVoice {
    enum : uint8_t { IDLE = 0, ATTACK, HOLD, RELEASE };
    enum : uint8_t { K_NORMAL = 0, K_BASS = 1 };

    // ---- shared between cores ----
    volatile uint8_t live = 0, relReq = 0, fastReq = 0;

    // ---- core 0 while !live, core 1 while live ----
    uint8_t  kind = K_NORMAL;
    uint32_t ph = 0, ph2 = 0, ph3 = 0, inc16 = 0, inc8b = 0, inc8c = 0;
    float    noteInc16 = 0.0f;
    float    dt16 = 0, dt8 = 0, dt4 = 0, dt8b = 0, dt8c = 0;
    bool     ok16 = false, ok8 = false, ok4 = false, ok8b = false, ok8c = false;
    uint8_t  st = IDLE;
    float    level = 0.0f, atk = 0.01f, rel = 0.001f;
    float    amp = 0, ampTgt = 0, ampStep = 0;
    float    fe = 0.0f;                                         // filter envelope (brass: rises 0..1, bass: starts at 1 and decays)
    float    fcur = 0.1f;                                       // current filter coefficient (from the table, per control tick)
    Vcf      vcf;
    uint8_t  relSeen = 0, fastSeen = 0, ctr = 1;

    float levelNow() const { return level; }                    // core 0 may read (stale is fine)

    // ---- core 0, only while live == 0 ----
    void start(uint8_t kind_, float inc16_, const EngineParams& p, const OmniTab& tab, float modRatio, uint32_t seed) {
        kind = kind_;
        noteInc16 = inc16_;
        ph  = seed * 2654435761u;                                // random start phases: no coherent doubling when a key is retriggered
        ph2 = (seed ^ 0x9E3779B9u) * 2246822519u;
        ph3 = (seed ^ 0x85EBCA6Bu) * 3266489917u;
        st = ATTACK; level = 0.0f;
        atk = kind == K_BASS ? BASS_ATK_RATE : p.atkRate;
        rel = kind == K_BASS ? BASS_REL_RATE : p.relRate;
        amp = ampTgt = ampStep = 0.0f;
        fe = kind == K_BASS ? 1.0f : 0.0f;
        vcf.reset();
        relSeen = relReq; fastSeen = fastReq;
        control(p, tab, modRatio);                               // prime the first block
        ctr = CONTROL_DIV;
    }

    // ---- core 1: once per CONTROL_DIV samples ----
    HOT void control(const EngineParams& p, const OmniTab& tab, float modRatio) {
        if (st == IDLE) {                                        // finished during the previous block: amp has ramped to zero
            __dmb();
            live = 0;                                            // LAST access to this voice
            return;
        }
        const uint8_t fr = fastReq, rr = relReq;
        if (fr != fastSeen)      { fastSeen = fr; relSeen = rr; rel = STEAL_RATE; st = RELEASE; }
        else if (rr != relSeen)  { relSeen = rr;  rel = kind == K_BASS ? BASS_REL_RATE : p.relRate; st = RELEASE; }

        if (st == ATTACK)        { level += atk * (float)CONTROL_DIV; if (level >= 1.0f) { level = 1.0f; st = HOLD; } }
        else if (st == RELEASE)  { level -= rel * (float)CONTROL_DIV; if (level <= 0.0f) { level = 0.0f; st = IDLE; } }

        amp = ampTgt;                                            // main amplitude: level squared (closer to an exponential release)
        ampTgt = level * level;
        ampStep = (ampTgt - amp) * (1.0f / (float)CONTROL_DIV);

        int idx;
        if (kind == K_BASS) {
            fe *= p.bsDecay;
            idx = p.bsBase + (int)(fe * (float)p.bsDepth);
        } else {
            if (st == RELEASE) { fe -= rel * (float)CONTROL_DIV; if (fe < 0.0f) fe = 0.0f; }
            else               { fe += p.brSwell; if (fe > 1.0f) fe = 1.0f; }
            idx = p.brBase + (int)(fe * (float)p.brDepth);
        }
        idx = idx < 0 ? 0 : idx > 255 ? 255 : idx;
        fcur = tab.vcf[idx];

        const float base = noteInc16 * modRatio;                 // 16' phase increment
        inc16 = (uint32_t)base;
        dt16 = base * (1.0f / 4294967296.0f);
        dt8  = dt16 * 2.0f;
        dt4  = dt16 * 4.0f;
        ok16 = dt16 < 0.45f; ok8 = dt8 < 0.45f; ok4 = dt4 < 0.45f;
        inc8b = (uint32_t)(base * 2.0f * p.detuneRatio);
        dt8b  = dt8 * p.detuneRatio;
        ok8b  = dt8b < 0.45f;
        inc8c = (uint32_t)(base * 2.0f * p.brassRatio);
        dt8c  = dt8 * p.brassRatio;
        ok8c  = dt8c < 0.45f;
    }

    // ---- core 1: once per sample; adds this voice to the buses ----
    HOT void render(const EngineParams& p, const OmniTab& tab, float modRatio, float& b16, float& b8, float& b4, float& bBr, float& bBs) {
        if (--ctr == 0) {
            ctr = CONTROL_DIV;
            control(p, tab, modRatio);
            if (!live) return;
        }
        const float K = 1.0f / 4294967296.0f;
        if (kind == K_BASS) {                                    // bass section: saw + square at the played pitch (8' = twice the 16' phase)
            ph += inc16;
            if (ok8 && p.wBassSec > 0.0f) {
                const float t = (float)(ph << 1) * K, t2 = (float)((ph << 1) + 0x80000000u) * K;
                const float sa = sawBlep(t, dt8);
                const float sq = sa - sawBlep(t2, dt8);          // square = saw - saw shifted by half a period
                bBs += vcf.lowpass(0.5f * (sa + 0.5f * sq), fcur, BASS_Q) * amp;
            }
            amp += ampStep;
            return;
        }
        ph += inc16;
        float s8 = 0.0f;
        if (p.use16 && ok16) b16 += sawBlep((float)ph * K, dt16) * amp;
        if (p.use8 && ok8) {
            s8 = sawBlep((float)(ph << 1) * K, dt8);
            if (p.unison) { ph2 += inc8b; if (ok8b) s8 = 0.5f * (s8 + sawBlep((float)ph2 * K, dt8b)); }
            b8 += s8 * amp;
        }
        if (p.use4 && ok4) b4 += sawBlep((float)(ph << 2) * K, dt4) * amp;
        if (p.wBrass > 0.0f && ok8 && ok8c) {                    // brass: two 8' saws, own low-pass with the swelling cutoff
            ph3 += inc8c;
            const float a = sawBlep((float)(ph << 1) * K, dt8), b = sawBlep((float)ph3 * K, dt8c);
            bBr += vcf.lowpass(0.5f * (a + b), fcur, BRASS_Q) * amp;
        }
        amp += ampStep;
    }
};
