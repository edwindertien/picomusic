#pragma once
// ============================================================
//  furby_voice.h  —  one playing sound: a ROM unit run through a 12-pole LPC lattice filter
//
//    frame (every 10 ms, interpolated every CONTROL_DIV samples):  gain, pitch, voicing, k1..k12
//    excitation  = voiced pulse train (soft 3-tap pulses, random period jitter) + noise,  mixed by the voicing
//    lattice     = all-pole reflection-coefficient filter, one step per 4 audio samples at FORM = 0 (11025 Hz)
//    output      = de-emphasis + DC block, linearly interpolated to the audio rate
//
//  THE THREE "NOT SO OBVIOUS" CONTROLS
//    pitch   the excitation frequency is the stored pitch contour + PITCH + vibrato/bend, optionally flattened towards MONO
//    formant FORM runs the lattice faster or slower (steps per audio sample = 0.25 * ratio): every resonance moves by the
//            same ratio while the pitch stays where it is. The pulse period is counted in lattice steps, so it follows.
//    speed   SPEED only changes how fast the frame position runs; neither pitch nor formants change.
//
//  THREADING CONTRACT (identical to the choir, the string machine and the analog synth)
//    live == 0 : the voice belongs to core 0. It may write ANY field, then publishes with __dmb(); live = 1;
//    live == 1 : the voice belongs to core 1. Core 0 may only increment relReq / fastReq and read level.
//                Core 1 sets live = 0 itself (last access) when the envelope ended.
// ============================================================
#include <stdint.h>
#include <hardware/sync.h>        // __dmb()
#include "config.h"
#include "furby_params.h"

static inline float hzToInc(float hz) { return hz * (4294967296.0f / (float)SAMPLE_RATE); }
static inline float envRate(float seconds) { return 1.0f / (seconds * (float)SAMPLE_RATE); }
#define STEAL_RATE  (1000.0f / ((float)STEAL_RELEASE_MS * (float)SAMPLE_RATE))
#define END_RATE    (1000.0f / (END_FADE_MS * (float)SAMPLE_RATE))
#define FURBY_PRE   0.95f                                   // the analysis pre-emphasis the synthesis undoes
#define PULSE_NORM  1.4822f                                 // 1 / sqrt(0.18^2 + 0.64^2 + 0.18^2): unit power after the 3-tap pulse
#define FRAMES_PER_CONTROL ((float)FURBY_LAT_HZ / (float)FURBY_HOP * (float)CONTROL_DIV / (float)SAMPLE_RATE)   // at speed 1

// ---- decode tables (filled once by furby_tables_init(), read-only afterwards) ---------------------------------
static float F_KTAB[256];       // reflection coefficient for the int8 code (index = code + 128)
static float F_GTAB[256];       // gain for the 8-bit code
static float F_F0TAB[257];      // log2(f0 / 50 Hz) for the pitch code (257th entry = last, for interpolation)
static void furby_tables_init() {
    for (int i = 0; i < 256; i++) {
        F_KTAB[i] = sinf(((float)(i - 128)) * (1.5707963f / 127.0f));
        F_GTAB[i] = (i == 0) ? 0.0f : powf(10.0f, -(255.0f - (float)i) * 0.35f / 20.0f);
        F_F0TAB[i] = (float)i * (1.0f / 48.0f);
    }
    F_F0TAB[256] = 256.0f / 48.0f;
}

// 2^x without libm: integer part by exponent bits, fraction by a 5th-order polynomial (error < 2e-6)
static HOT float fastExp2(float x) {
    if (x < -20.0f) x = -20.0f;
    if (x > 20.0f)  x = 20.0f;
    const int   i = (int)x - (x < 0.0f && x != (float)(int)x ? 1 : 0);
    const float f = x - (float)i;
    const float p = 1.0f + f * (0.69314718f + f * (0.24022651f + f * (0.05550411f + f * (0.00961813f + f * 0.00133336f))));
    union { uint32_t u; float f; } s; s.u = (uint32_t)(i + 127) << 23;
    return p * s.f;
}
static HOT float fastSqrt(float x) {                        // x > 0, 3 Newton steps from a bit-trick estimate, error < 1e-6
    union { uint32_t u; float f; } c; c.f = x; c.u = (c.u >> 1) + 0x1FBD1DF5u;
    float y = c.f;
    y = 0.5f * (y + x / y); y = 0.5f * (y + x / y); y = 0.5f * (y + x / y);
    return y;
}

// Engine values derived from the knobs by core 0 (FurbyManager::_derive). Single words; core 1 reads.
struct EngineParams {
    // playback
    float    speed = 1.0f;                  // frame position advance relative to real time
    float    stepPerSample = 0.25f;         // lattice steps per audio sample (= 0.25 * formant ratio)
    float    invLatRate = 1.0f / 11025.0f;  // 1 / lattice steps per second
    float    latRate = 11025.0f;            // lattice steps per second
    float    invBlockSteps = 0.25f;         // 1 / (lattice steps per control block)
    // pitch (all in log2 domain, relative to 50 Hz)
    float    pitchOct = 0.0f;               // PITCH knob
    float    flat = 0.0f;                   // 0 = stored contour, 1 = monotone
    float    monoOct = 0.0f;                // log2(MONO / 50 Hz)
    float    jitter = 0.0f;
    // excitation
    float    buzz = 1.0f, breath = 0.0f;
    // note envelope
    float    atkRate = 0.01f, relRate = 0.001f;
    bool     gate = false;                  // true: key-up releases the voice; false: the unit always plays to its end
    // modulation
    float    modSemis = 0.0f;               // vibrato + bend, semitones (computed once per control block by core 1)
    float    vibDepth = 0.0f;
    uint32_t vibInc = 0;
    float    bend = 0.0f;                   // pitch bend, semitones (the wheel, scaled by the BNDR knob)
    float    glitch = 0.0f;                 // circuit bender: 0..1 = BNDR knob x how far the wheel is bent
    // shared sections
    float    ensDepth = 1.0f, ensShimmer = 0.5f, ensMix = 1.0f;
    uint32_t ensSlowInc = 0;
    float    gain = 0.01f;                  // output gain (full scale = 1.0)
};

struct FurbyVoice {
    enum : uint8_t { IDLE = 0, ATTACK, HOLD, RELEASE };

    // ---- shared between cores ----
    volatile uint8_t live = 0, relReq = 0, fastReq = 0;

    // ---- core 0 while !live, core 1 while live ----
    const uint8_t* frames = nullptr;        // first frame of the unit (in flash)
    uint16_t nFrames = 0;
    float    pos = 0.0f;                    // frame position
    float    vel = 1.0f;
    uint8_t  st = IDLE;
    bool     keyed = false;                 // choir mode: the pitch comes from the key (noteOct), the stored contour only shapes the melody
    float    noteOct = 0.0f, meanOct = 0.0f;
    float    level = 0.0f, atk = 0.01f, rel = 0.001f;
    float    amp = 0, ampTgt = 0, ampStep = 0;
    uint8_t  relSeen = 0, fastSeen = 0, ctr = 1;
    bool     ending = false;                // the unit ran out: fading with END_RATE
    uint32_t rng = 1;

    // circuit bender: one random "fault" at a time while the wheel is bent (see _bend())
    uint16_t gLeft = 0;                     // control blocks left in the current fault (0 = none)
    uint8_t  gType = 0;
    float    gDir = 1.0f;                   // frame direction (reverse fault = -1, freeze = 0)
    float    gLoopA = 0.0f, gLoopLen = 0.0f;
    float    fmul = 1.0f;                   // extra formant ratio of the current fault
    float    pitOct = 0.0f;                 // extra pitch of the current fault, octaves
    uint8_t  crushN = 1, crushC = 0;        // sample-and-hold factor (bit/rate crusher) and its counter
    bool     muted = false;
    float    held = 0.0f;

    // excitation / lattice state
    float    ph = 0.0f, phInc = 0.0f, pulseAmp = 1.0f;               // phase in lattice steps
    float    e1 = 0.0f, e2 = 0.0f;                                   // pulse smoothing delay
    float    g = 0.0f, gStep = 0.0f, vc = 0.0f, vcStep = 0.0f;       // gain and voicing, ramped across the control block
    float    k[FURBY_ORDER];
    float    b[FURBY_ORDER + 1];
    float    yd = 0.0f, hpx = 0.0f, hpy = 0.0f;                      // de-emphasis, DC blocker
    float    yPrev = 0.0f, yCur = 0.0f, acc = 0.0f;                  // output interpolation
    float    jit = 0.0f;                                             // current random period factor

    float levelNow() const { return level; }     // core 0 may read (stale is fine)

    // ---- core 0, only while live == 0 ----
    // mean pitch (log2 domain, relative to 50 Hz) of the voiced frames of a piece of ROM: the "centre" the key pitch replaces
    static float meanPitchOct(const uint8_t* fr, uint16_t n) {
        float s = 0.0f, sa = 0.0f; int c = 0, ca = 0;
        for (uint16_t i = 0; i < n; i++) {
            const uint8_t* f = fr + (uint32_t)i * FURBY_FRAME_BYTES;
            sa += (float)f[1]; ca++;
            if (f[2] >= 128) { s += (float)f[1]; c++; }
        }
        return (c ? s / (float)c : (ca ? sa / (float)ca : 0.0f)) * (1.0f / 48.0f);
    }

    // frames/n = the piece of ROM to play (a whole unit, or a syllable of one); keyed: choir mode, noteOct = log2(key Hz / 50)
    void start(const uint8_t* fr, uint16_t n, uint8_t velocity, bool keyedPitch, float keyOct, const EngineParams& p, uint32_t seed) {
        frames = fr; nFrames = n; pos = 0.0f;
        keyed = keyedPitch; noteOct = keyOct; meanOct = keyedPitch ? meanPitchOct(fr, n) : 0.0f;
        vel = 0.45f + 0.55f * ((float)velocity * (1.0f / 127.0f));
        rng = seed * 2654435761u | 1u;
        st = ATTACK; level = 0.0f; atk = p.atkRate; rel = p.relRate; ending = false;
        amp = ampTgt = ampStep = 0.0f;
        relSeen = relReq; fastSeen = fastReq;
        gLeft = 0; gType = 0; gDir = 1.0f; fmul = 1.0f; pitOct = 0.0f; crushN = 1; crushC = 0; muted = false; held = 0.0f;
        ph = 0.0f; e1 = e2 = 0.0f; yd = hpx = hpy = 0.0f; yPrev = yCur = 0.0f; acc = 0.0f; jit = 1.0f;
        for (int i = 0; i <= FURBY_ORDER; i++) b[i] = 0.0f;
        _loadFrame(p, true);
        ctr = CONTROL_DIV;
    }

    // ---- core 1: once per CONTROL_DIV samples ----
    HOT void control(const EngineParams& p) {
        if (st == IDLE) {                        // finished during the previous block: amp has ramped to zero
            __dmb();
            live = 0;                            // LAST access to this voice
            return;
        }
        const uint8_t fr = fastReq, rr = relReq;
        if (fr != fastSeen)      { fastSeen = fr; relSeen = rr; rel = STEAL_RATE; st = RELEASE; }
        else if (rr != relSeen)  { relSeen = rr;  rel = p.relRate; st = RELEASE; }

        if (p.glitch > 0.001f || gLeft) _bend(p);
        pos += FRAMES_PER_CONTROL * p.speed * gDir;
        if (gType == 2 && gLeft && pos >= gLoopA + gLoopLen) pos = gLoopA;          // stutter: repeat a few frames
        if (pos < 0.0f) pos = 0.0f;
        if (!ending && pos >= (float)(nFrames - 1)) {              // ran out of frames: fade out quickly, then free the slot
            pos = (float)(nFrames - 1); ending = true;
            if (st != RELEASE || rel < END_RATE) { rel = END_RATE; st = RELEASE; }
        }

        if (st == ATTACK)        { level += atk * (float)CONTROL_DIV; if (level >= 1.0f) { level = 1.0f; st = HOLD; } }
        else if (st == RELEASE)  { level -= rel * (float)CONTROL_DIV; if (level <= 0.0f) { level = 0.0f; st = IDLE; } }

        amp = ampTgt;
        ampTgt = muted ? 0.0f : level * level * vel;
        ampStep = (ampTgt - amp) * (1.0f / (float)CONTROL_DIV);
        _loadFrame(p, false);
    }

    // ---- core 1: once per sample; adds this voice to the bus ----
    HOT void render(const EngineParams& p, float& bus) {
        if (--ctr == 0) {
            ctr = CONTROL_DIV;
            control(p);
            if (!live) return;
        }
        acc += p.stepPerSample * fmul;
        if (acc >= 1.0f) { acc -= 1.0f; _step(p); }
        float y = yPrev + (yCur - yPrev) * acc;
        if (crushN > 1) { if (++crushC >= crushN) { crushC = 0; held = y; } y = held; }      // sample-and-hold: aliasing, "broken" DAC
        bus += y * amp;
        amp += ampStep;
    }

private:
    HOT uint32_t _rand() { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }

    // interpolate the two surrounding ROM frames: gain, voicing, pitch and the 12 coefficients
    HOT void _loadFrame(const EngineParams& p, bool first) {
        int i = (int)pos; if (i > (int)nFrames - 2) i = nFrames > 1 ? (int)nFrames - 2 : 0;
        const float w = pos - (float)i;
        const uint8_t* f0 = frames + (uint32_t)i * FURBY_FRAME_BYTES;
        const uint8_t* f1 = (nFrames > 1) ? f0 + FURBY_FRAME_BYTES : f0;

        const float gNew = F_GTAB[f0[0]] + w * (F_GTAB[f1[0]] - F_GTAB[f0[0]]);
        const float vNew = (float)(f0[2] + w * ((float)f1[2] - (float)f0[2])) * (1.0f / 255.0f);
        if (first) { g = gNew; vc = vNew; }
        gStep  = (gNew - g)  * p.invBlockSteps / fmul;             // ramp over the lattice steps of one control block
        vcStep = (vNew - vc) * p.invBlockSteps / fmul;

        for (int j = 0; j < FURBY_ORDER; j++) {
            const float a = F_KTAB[(int8_t)f0[3 + j] + 128], c = F_KTAB[(int8_t)f1[3 + j] + 128];
            k[j] = a + w * (c - a);
        }

        // pitch in the log2 domain: stored contour, flattened towards MONO, plus PITCH, vibrato and bend
        const float q   = (float)f0[1] + w * ((float)f1[1] - (float)f0[1]);
        float lq = q * (1.0f / 48.0f);
        if (keyed) lq = (lq - meanOct) * (1.0f - p.flat) + noteOct;   // choir: the key sets the centre, FLAT removes the speech melody
        else       lq += p.flat * (p.monoOct - lq);
        lq += p.pitchOct + pitOct + p.modSemis * (1.0f / 12.0f);
        float fo = 50.0f * fastExp2(lq);
        if (fo < 40.0f) fo = 40.0f;
        if (fo > 3000.0f) fo = 3000.0f;
        phInc = fo * p.invLatRate / fmul;                         // phase advance per lattice step
        pulseAmp = fastSqrt(p.latRate * fmul / fo) * PULSE_NORM;  // unit power for a pulse train of this period
    }

    // CIRCUIT BENDER. p.glitch (0..1) is the BNDR knob times how far the pitch wheel is bent. Each control block (0.36 ms) a fault
    // may start with a probability that grows with glitch^2 (about one per 30 ms at full bend); it lasts 15..270 ms:
    //   0 freeze the frame (a held, vowel-like drone)   1 jump to another place in the sound   2 stutter: repeat a few frames
    //   3 play backwards   4 pitch dive or squeal   5 formants jump (a bigger or smaller throat)   6 crush (sample-and-hold)
    //   7 dropout (contact lost: the voice mutes, then comes back)
    HOT void _bend(const EngineParams& p) {
        if (gLeft) {
            if (--gLeft == 0) { gType = 0; gDir = 1.0f; fmul = 1.0f; pitOct = 0.0f; crushN = 1; muted = false; }
            return;
        }
        const float gl = p.glitch;
        if ((_rand() & 0xFFFF) >= (uint32_t)(gl * gl * 800.0f)) return;       // 800/65536 per block = 1 per 30 ms at glitch = 1
        const uint32_t r = _rand();
        gType = (uint8_t)((r >> 8) % 8);
        gLeft = (uint16_t)(2.76f * (15.0f + (float)((r >> 16) & 0xFF)));       // blocks per millisecond = 44.1 / 16
        const float u = (float)(int32_t)_rand() * (1.0f / 2147483648.0f);       // -1 .. 1
        switch (gType) {
            case 0: gDir = 0.0f; break;
            case 1: pos += u * 30.0f * gl; if (pos < 0.0f) pos = 0.0f; gLeft = 1; gType = 0; break;
            case 2: gLoopA = pos; gLoopLen = 2.0f + 8.0f * (u * 0.5f + 0.5f); break;
            case 3: gDir = -1.0f; break;
            case 4: pitOct = u * 1.5f * gl; break;
            case 5: fmul = fastExp2(u * 1.0f * gl); break;
            case 6: crushN = (uint8_t)(2 + (int)((u * 0.5f + 0.5f) * 14.0f * gl)); crushC = 0; break;
            default: muted = true; break;
        }
    }

    // one lattice step (the speech-chip inner loop)
    HOT void _step(const EngineParams& p) {
        const float n = (float)(int32_t)_rand() * (1.0f / 2147483648.0f);          // -1 .. 1 (not unit power; scaled below)
        float pulse = 0.0f;
        ph += phInc * jit;
        if (ph >= 1.0f) { ph -= 1.0f; pulse = pulseAmp; jit = 1.0f + p.jitter * ((float)(int32_t)_rand() * (1.0f / 2147483648.0f)); }
        const float ps = 0.18f * pulse + 0.64f * e1 + 0.18f * e2;                  // soft pulse (a pulse that is a few lattice steps wide)
        e2 = e1; e1 = pulse;
        const float nz = n * 1.7320508f;                                           // uniform -1..1 -> unit power
        float f = (vc * (0.97f * p.buzz * ps + (0.12f + p.breath) * nz) + (1.0f - vc) * nz) * g;
        // all-pole lattice
        for (int i = FURBY_ORDER; i > 0; i--) {
            f -= k[i - 1] * b[i - 1];
            b[i] = b[i - 1] + k[i - 1] * f;
        }
        b[0] = f;
        yd = f + FURBY_PRE * yd;                                                  // undo the pre-emphasis
        const float hp = yd - hpx + 0.995f * hpy; hpx = yd; hpy = hp;              // DC block
        yPrev = yCur; yCur = hp;
        g += gStep; vc += vcStep;
    }
};
