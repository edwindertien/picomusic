#pragma once
// ============================================================
//  choir_manager.h  —  polyphony, parameters, sustain pedal and the audio tick
//
//  CORE 0 (loop(): MIDI, USB host, UI, serial) — everything except tick()
//  CORE 1 (loop1(): audio)                     — tick() only
//
//  Same rules as the string machine: no spinlock; core 0 only initialises voices that core 1 has handed back
//  (live == 0) and publishes them behind a barrier; for live voices it only posts release requests.
//
//  SIGNAL CHAIN (all on core 1)
//    voices --> source bus (saws) , envelope bus
//    source = buzz x saws  +  breath noise x envelope bus
//    source -> brightness low-pass -> 5 parallel formant band-pass filters (x their levels) -> ENSEMBLE (stereo)
//           -> volume -> soft limiter
//
//  THE VOWEL (once per control block, on core 1, without libm)
//    manual vowel position (0..4 = a e i o u) is blended with a random vowel sequence (TALK) and slewed;
//    with the voice-type position (0..3 = bass tenor alto soprano) it picks four rows of the FORMANT_TAB;
//    their frequencies, levels and bandwidths are interpolated bilinearly and the five filters are retuned.
//
//  VOICE ALLOCATION — "the new note always wins": victims are the quietest voice whose KEY IS UP, else the oldest
//  held voice; they fade out in STEAL_RELEASE_MS while the new note starts in a free slot.
//
//  SUSTAIN PEDAL (CC64, serial `sustain`, button B): while down, a key-up does not release the voice.
// ============================================================
#include <Arduino.h>
#include <hardware/sync.h>
#include "config.h"
#include "wavetable.h"
#include "choir_params.h"
#include "choir_voice.h"
#include "choir_dsp.h"

static_assert(CHOIR_POOL <= 32, "tick() keeps one live bit per voice in a uint32_t");
static_assert(CHOIR_POOL > MAX_ACTIVE_VOICES, "the pool needs spare slots for voices that are fading out");

class ChoirManager {
public:
    // ---- state read by the UI (core 0) -------------------------------------
    uint8_t      pv[N_PARAMS];          // knob values 0..127
    EngineParams ep;
    const char*  patchName = "Ah Choir";
    volatile float fHz[N_FORMANTS];     // where the five formants are right now (core 1 writes, anyone reads)

    void init() {
        for (int i = 0; i < 128; i++)
            _noteInc[i] = hzToInc(440.0f * powf(2.0f, ((float)i - 69.0f) / 12.0f));
        for (int v = 0; v < N_VOICE_TYPES; v++)
            for (int w = 0; w < N_VOWELS; w++)
                for (int k = 0; k < N_FORMANTS; k++) {
                    const FormantRow& r = FORMANT_TAB[v][w][k];
                    _hz[v][w][k] = r.hz;
                    _bw[v][w][k] = r.bw;
                    _lin[v][w][k] = powf(10.0f, r.db / 20.0f) * VOWEL_TRIM[v][w];
                }
        for (int i = 0; i < 128; i++) _map[i] = NONE;
        for (int i = 0; i < CHOIR_POOL; i++) {
            _voices[i].live = 0;
            _held[i] = _dying[i] = _sust[i] = false;
            _note[i] = 255; _age[i] = 0;
        }
        _clock = 0; _pedal = false; _gctr = 0; _modRatio = 1.0f;
        for (int k = 0; k < N_FORMANTS; k++) { _f[k].reset(); _w[k] = 0.0f; fHz[k] = 0.0f; }
        _ens.clear(); _src = 0.0f; _vibPhase = 0; _rng = 0x12345678u; _talkPh = 0; _vTarget = 0.0f; _vp = 0.0f; _vpInit = false;
        loadPatch(0);
    }

    // =======================================================================
    //  Parameters (core 0)
    // =======================================================================
    void setParam(uint8_t id, uint8_t val) {
        if (id >= N_PARAMS) return;
        if (val > 127) val = 127;
        pv[id] = val;
        patchName = "Custom";
        _derive(id);
    }
    void loadPatch(uint8_t idx) {
        idx %= N_PATCHES;
        for (uint8_t i = 0; i < N_PARAMS; i++) { pv[i] = PATCHES[idx][i]; _derive(i); }
        patchName = PATCH_NAMES[idx];
        _patchIdx = idx;
        _vpInit = false;                                      // the next control block jumps to the patch's vowel instead of gliding from the old one
    }
    uint8_t patchIndex() const { return _patchIdx; }

    bool handleCC(uint8_t cc, uint8_t val) {
        if (val > 127) val = 127;
        switch (cc) {
            case CC_SUSTAIN_PEDAL: setPedal(val >= 64); return true;
            case CC_ALL_NOTES_OFF: allNotesOff();       return true;
            case CC_ALL_SOUND_OFF: panic();             return true;
            default: break;
        }
        const uint8_t id = paramForCC(cc);
        if (id == 0xFF) return false;
        setParam(id, val);
        return true;
    }

    void pitchBend(int16_t bend) { ep.bend = (float)bend * (2.0f / 8192.0f); }   // +-2 semitones

    // =======================================================================
    //  Sustain pedal (core 0)
    // =======================================================================
    void setPedal(bool down) {
        const bool was = _pedal;
        _pedal = down;
        if (was && !down) {                                   // pedal up: release everything it was holding
            for (int i = 0; i < CHOIR_POOL; i++)
                if (_sust[i]) { _sust[i] = false; if (_voices[i].live) _voices[i].relReq = (uint8_t)(_voices[i].relReq + 1); }
        }
    }
    bool sustainActive() const { return _pedal; }

    // =======================================================================
    //  Notes (core 0)
    // =======================================================================
    void noteOn(uint8_t note, uint8_t velocity) {
        if (note > 127) return;
        if (_map[note] != NONE) _retire(_map[note]);          // same key again without a note-off

        while (_countCounted() >= MAX_ACTIVE_VOICES) {        // polyphony cap: the new note wins
            const int v = _pickVictim();
            if (v < 0) break;
            _retire(v);
        }
        int slot = _findFree();
        if (slot < 0) slot = _waitFree();
        if (slot < 0) return;
        _start(slot, note, velocity);
    }

    void noteOff(uint8_t note) {
        if (note > 127) return;
        const uint8_t v = _map[note];
        if (v == NONE) return;                                // stolen, or never started
        _map[note] = NONE;
        if (_held[v]) {
            _held[v] = false;
            if (_pedal) _sust[v] = true;                      // pedal down: keep sounding
            else        _voices[v].relReq = (uint8_t)(_voices[v].relReq + 1);
        }
    }

    void allNotesOff() {                                      // normal release of everything held or pedal-sustained
        for (int i = 0; i < CHOIR_POOL; i++) {
            if (_voices[i].live && (_held[i] || _sust[i])) {
                _held[i] = false; _sust[i] = false;
                _voices[i].relReq = (uint8_t)(_voices[i].relReq + 1);
            }
        }
        for (int i = 0; i < 128; i++) _map[i] = NONE;
    }

    void panic() {                                            // everything fades within STEAL_RELEASE_MS
        for (int i = 0; i < CHOIR_POOL; i++) if (_voices[i].live) _retire(i);
        for (int i = 0; i < 128; i++) _map[i] = NONE;
    }

    // =======================================================================
    //  Audio (core 1) — lock-free, no libm, no flash-resident callees
    // =======================================================================
    HOT void tick(int16_t& outL, int16_t& outR) {
        if (_gctr == 0) _globalControl();
        if (++_gctr >= CONTROL_DIV) _gctr = 0;

        uint32_t live = 0;                                    // which voices has core 0 published?
        for (int i = 0; i < CHOIR_POOL; i++) live |= (uint32_t)(_voices[i].live != 0) << i;
        __dmb();                                              // acquire, after the flag reads

        float saws = 0.0f, envSum = 0.0f;
        while (live) {
            const int i = __builtin_ctz(live);
            live &= live - 1;
            _voices[i].render(ep, _modRatio, saws, envSum);
        }

        _rng ^= _rng << 13; _rng ^= _rng >> 17; _rng ^= _rng << 5;            // xorshift32
        const float noise = (float)(int32_t)_rng * (1.0f / 2147483648.0f);     // -1 .. +1, white
        const float src = ep.buzz * saws + ep.noiseW * noise * envSum;

        _src += ep.tiltA * (src - _src);                      // brightness: the source low-pass (glottal spectral tilt)

        float lp, bp, hp, mono = 0.0f;
        for (int k = 0; k < N_FORMANTS; k++) {
            _f[k].tick(_src, lp, bp, hp);
            mono += _w[k] * bp;
        }

        float L, R;
        _ens.process(mono, ep.ensDepth, ep.ensShimmer, ep.ensMix, ep.ensSlowInc, L, R);

        outL = (int16_t)(softSat(L * ep.gain) * 32767.0f);
        outR = (int16_t)(softSat(R * ep.gain) * 32767.0f);
    }

    // =======================================================================
    //  Diagnostics (core 0)
    // =======================================================================
    uint8_t activeCount()  const { uint8_t n = 0; for (int i = 0; i < CHOIR_POOL; i++) if (_voices[i].live) n++; return n; }
    uint8_t countedVoices() const { return (uint8_t)_countCounted(); }
    bool        voiceLive(int i)  const { return _voices[i].live; }
    bool        voiceHeld(int i)  const { return _held[i]; }
    bool        voiceSust(int i)  const { return _sust[i]; }
    bool        voiceDying(int i) const { return _dying[i]; }
    uint8_t     voiceNote(int i)  const { return _note[i]; }
    float       voiceLevel(int i) const { return _voices[i].levelNow(); }
    const char* voiceState(int i) const { static const char* n[] = { "IDLE", "ATK ", "HOLD", "REL " }; return n[_voices[i].st & 3]; }
    float       modRatio()        const { return _modRatio; }
    float       vowelNow()        const { return _vp; }

private:
    static constexpr uint8_t NONE = 0xFF;

    ChoirVoice  _voices[CHOIR_POOL];
    bool        _held[CHOIR_POOL];     // key is down
    bool        _sust[CHOIR_POOL];     // key is up but the pedal holds the voice
    bool        _dying[CHOIR_POOL];    // fast release requested
    uint8_t     _note[CHOIR_POOL];
    uint32_t    _age[CHOIR_POOL];
    uint8_t     _map[128];             // note -> slot of the voice whose key is down
    float       _noteInc[128];
    uint32_t    _clock = 0;
    uint8_t     _patchIdx = 0;
    bool        _pedal = false;

    // vowel table in engine form (core 0 fills it in init(); read-only afterwards)
    float       _hz[N_VOICE_TYPES][N_VOWELS][N_FORMANTS];
    float       _bw[N_VOICE_TYPES][N_VOWELS][N_FORMANTS];
    float       _lin[N_VOICE_TYPES][N_VOWELS][N_FORMANTS];

    // core-1 state
    uint8_t     _gctr = 0;
    float       _modRatio = 1.0f;
    uint32_t    _vibPhase = 0;
    uint32_t    _rng = 1, _talkPh = 0;
    float       _vTarget = 0.0f, _vp = 0.0f;
    bool        _vpInit = false;
    Svf         _f[N_FORMANTS];
    float       _w[N_FORMANTS];
    Ensemble    _ens;
    float       _src = 0.0f;

    // ---- core 1: once per control block -----------------------------------
    HOT void _globalControl() {
        _vibPhase += ep.vibInc * (uint32_t)CONTROL_DIV;
        const float lfo  = (float)Wavetable::sine(_vibPhase >> PHASE_SHIFT) * (1.0f / 32767.0f);
        const float semi = ep.modDepth * lfo + ep.bend;
        const float a    = semi * (0.693147181f / 12.0f);     // 2^(semi/12) by a 5th-order series (|semi| <= 4)
        _modRatio = 1.0f + a * (1.0f + a * (0.5f + a * (1.0f / 6.0f + a * (1.0f / 24.0f + a * (1.0f / 120.0f)))));

        // ---- the vowel: random sequence (TALK), blend, slew
        const uint32_t prev = _talkPh;
        _talkPh += ep.talkInc;
        if (_talkPh < prev) {                                 // wrapped: pick the next random vowel (a e i o u), never the same twice
            _rng ^= _rng << 13; _rng ^= _rng >> 17; _rng ^= _rng << 5;
            float t = (float)((_rng >> 8) % 5u);
            if (t == _vTarget) t = (t >= 4.0f) ? 0.0f : t + 1.0f;
            _vTarget = t;
        }
        const float want = ep.vowelPos + ep.talkDepth * (_vTarget - ep.vowelPos);
        if (!_vpInit) { _vp = want; _vpInit = true; }
        else          _vp += ep.glideCoef * (want - _vp);
        _retuneFormants(_vp, ep.voicePos);

        for (int k = 0; k < N_FORMANTS; k++) if (!_f[k].sane()) _f[k].reset();
        if (!(_src > -1e6f && _src < 1e6f)) _src = 0.0f;
    }

    HOT void _retuneFormants(float vp, float tp) {
        if (vp < 0.0f) vp = 0.0f;
        if (vp > 4.0f) vp = 4.0f;
        if (tp < 0.0f) tp = 0.0f;
        if (tp > 3.0f) tp = 3.0f;
        int i = (int)vp;   if (i > 3) i = 3;
        int j = (int)tp;   if (j > 2) j = 2;
        const float fv = vp - (float)i, ft = tp - (float)j;
        for (int k = 0; k < N_FORMANTS; k++) {
            const float h0 = _hz[j][i][k]  + fv * (_hz[j][i + 1][k]  - _hz[j][i][k]);
            const float h1 = _hz[j + 1][i][k] + fv * (_hz[j + 1][i + 1][k] - _hz[j + 1][i][k]);
            const float b0 = _bw[j][i][k]  + fv * (_bw[j][i + 1][k]  - _bw[j][i][k]);
            const float b1 = _bw[j + 1][i][k] + fv * (_bw[j + 1][i + 1][k] - _bw[j + 1][i][k]);
            const float l0 = _lin[j][i][k] + fv * (_lin[j][i + 1][k] - _lin[j][i][k]);
            const float l1 = _lin[j + 1][i][k] + fv * (_lin[j + 1][i + 1][k] - _lin[j + 1][i][k]);
            const float hz = (h0 + ft * (h1 - h0)) * ep.sizeScale;
            const float bw = (b0 + ft * (b1 - b0)) * ep.bwScale;
            _f[k].retune(hz, bw);
            _w[k] = l0 + ft * (l1 - l0);
            fHz[k] = hz;
        }
    }

    // ---- core 0: allocation ------------------------------------------------
    int _countCounted() const {
        int n = 0;
        for (int i = 0; i < CHOIR_POOL; i++) if (_voices[i].live && !_dying[i]) n++;
        return n;
    }
    int _findFree() const {
        for (int i = 0; i < CHOIR_POOL; i++) if (!_voices[i].live) return i;
        return -1;
    }
    // Quietest voice whose key is up (tail or pedal-sustained); else the oldest held voice.
    int _pickVictim() const {
        int best = -1; float lvl = 2.0f;
        for (int i = 0; i < CHOIR_POOL; i++) {
            if (_voices[i].live && !_dying[i] && !_held[i]) {
                const float l = _voices[i].levelNow();
                if (l < lvl) { lvl = l; best = i; }
            }
        }
        if (best >= 0) return best;
        uint32_t oldest = 0xFFFFFFFFu;
        for (int i = 0; i < CHOIR_POOL; i++)
            if (_voices[i].live && !_dying[i] && _age[i] < oldest) { oldest = _age[i]; best = i; }
        return best;
    }
    void _retire(int v) {                                     // fast release + forget the key
        if (_held[v] && _note[v] < 128 && _map[_note[v]] == v) _map[_note[v]] = NONE;
        _held[v] = false; _sust[v] = false; _dying[v] = true;
        _voices[v].fastReq = (uint8_t)(_voices[v].fastReq + 1);
    }
    int _waitFree() {                                         // pool exhausted (burst of steals): bounded wait
        const uint32_t t0 = micros();
        while ((uint32_t)(micros() - t0) < (uint32_t)(STEAL_RELEASE_MS * 1000 + 4000)) {
            const int s = _findFree();
            if (s >= 0) return s;
            delayMicroseconds(50);
        }
        return -1;
    }
    void _start(int slot, uint8_t note, uint8_t velocity) {
        __dmb();                                              // acquire: core 1's last accesses to this slot are done
        _note[slot] = note; _age[slot] = ++_clock;
        _held[slot] = true; _sust[slot] = false; _dying[slot] = false;
        _map[note] = (uint8_t)slot;
        _voices[slot].start(_noteInc[note], velocity, ep, _modRatio, _clock);
        __dmb();                                              // everything above visible before...
        _voices[slot].live = 1;                               // ...core 1 starts rendering it
    }

    // ---- core 0: knob value -> engine value -------------------------------------
    void _derive(uint8_t id) {
        const float f = pv[id] / 127.0f;
        switch (id) {
            case P_VOWEL:   ep.vowelPos = vowelPos(pv[id]); break;
            case P_VOICE:   ep.voicePos = voicePos(pv[id]); break;
            case P_SIZE:    ep.sizeScale = powf(2.0f, sizeSemitones(pv[id]) / 12.0f); break;
            case P_BW:      ep.bwScale = powf(2.0f, ((float)pv[id] - 64.0f) / 64.0f); break;          // 0.5x .. 2x
            case P_BUZZ:    ep.buzz = f; break;
            case P_BREATH:  ep.noiseW = NOISE_GAIN * f * f; break;
            case P_TILT:    ep.tiltA = 1.0f - expf(-6.2831853f * tiltHz(pv[id]) / (float)SAMPLE_RATE); break;
            case P_SUB:     ep.subW = 0.8f * f * f; break;
            case P_DETUNE:  ep.detuneRatio = powf(2.0f, detuneCents(pv[id]) / 1200.0f); ep.unison = pv[id] > 2; break;
            case P_TALK:      ep.talkDepth = f; break;
            case P_TALK_RATE: ep.talkInc = (uint32_t)(talkHz(pv[id]) * (4294967296.0f / ((float)SAMPLE_RATE / (float)CONTROL_DIV))); break;
            case P_TALK_GLIDE: ep.glideCoef = 1.0f - expf(-(float)CONTROL_DIV / ((float)SAMPLE_RATE * glideSeconds(pv[id]))); break;
            case P_ATTACK:  ep.atkRate = envRate(attackSeconds(pv[id]));  break;
            case P_RELEASE: ep.relRate = envRate(releaseSeconds(pv[id])); break;
            case P_VIB_DEPTH: ep.modDepth = f * VIB_MAX_SEMITONES; break;
            case P_VIB_RATE:  ep.vibInc = (uint32_t)hzToInc(vibHz(pv[id])); break;
            case P_ENS_DEPTH:   ep.ensDepth = f; break;
            case P_ENS_RATE:    ep.ensSlowInc = (uint32_t)hzToInc(ensHz(pv[id])); break;
            case P_ENS_MIX:     ep.ensMix = f; break;
            case P_ENS_SHIMMER: ep.ensShimmer = f; break;
            case P_VOL:         ep.gain = OUT_GAIN * f * f; break;
            default: break;
        }
    }
};
