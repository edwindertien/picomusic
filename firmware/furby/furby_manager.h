#pragma once
// ============================================================
//  furby_manager.h  —  key -> ROM unit, polyphony, parameters, sustain pedal and the audio tick
//
//  CORE 0 (loop(): MIDI, USB host, UI, serial) — everything except tick()
//  CORE 1 (loop1(): audio)                     — tick() only
//
//  Same rules as the choir and the string machine: no spinlock; core 0 only initialises voices that core 1 has handed
//  back (live == 0) and publishes them behind a barrier; for live voices it only posts release requests.
//
//  SIGNAL CHAIN (all on core 1)
//    voices (LPC lattice, one per playing sound) --> bus --> brightness shelf --> ENSEMBLE (stereo) --> volume --> soft limiter
//
//  KEY MODES (MODE knob)
//    sounds     note FIRST_NOTE + n plays unit (bank * BANK_KEYS + n) of the ROM (a whole sound). Notes outside the bank are ignored.
//    syllables  the same keys play the SYLLABLES the tool cut the sounds into (FURBY_SEGS): ah - dee - day ...
//    choir      every key plays the SAME chosen sound (bank page + the MONO knob, shown as QUOT), pitched to the key: polyphonic.
//        The unit always plays to its end (GATE knob < 64), or stops when the key is released (GATE >= 64, and the
//        sustain pedal holds it).
//
//  VOICE ALLOCATION — "the new note always wins": victims are the quietest voice whose KEY IS UP, else the oldest held
//  voice; they fade out in STEAL_RELEASE_MS while the new note starts in a free slot.
// ============================================================
#include <Arduino.h>
#include <hardware/sync.h>
#include "config.h"
#include "wavetable.h"
#include "furby_params.h"
#include "furby_voice.h"
#include "furby_dsp.h"

static_assert(FURBY_POOL <= 32, "tick() keeps one live bit per voice in a uint32_t");
static_assert(FURBY_POOL > MAX_ACTIVE_VOICES, "the pool needs spare slots for voices that are fading out");

class FurbyManager {
public:
    // ---- state read by the UI (core 0) -------------------------------------
    uint8_t      pv[N_PARAMS];          // knob values 0..127
    EngineParams ep;
    const char*  patchName = "Furby";
    volatile int16_t lastUnit = -1;     // unit of the key pressed last (-1 = none) for the display
    volatile int16_t lastSeg  = -1;     // syllable number inside that unit (syllable mode), else -1

    // what the furby screen needs to know about each voice slot (written by core 0 at note start; read by the UI on core 0)
    uint16_t slotSerial[FURBY_POOL] = {};   // changes with every new voice in the slot
    int16_t  slotUnit[FURBY_POOL]   = {};
    int8_t   slotSeg[FURBY_POOL]    = {};   // syllable number (-1 = the sound has one piece or is played whole)
    uint8_t  slotLook[FURBY_POOL]   = {};   // hash of the sound: picks the furby's colours and pattern
    float    slotMean[FURBY_POOL]   = {};   // mean pitch of the piece, log2(Hz/50): low sounds make big furbies
    bool  slotLive(int i)  const { return _voices[i].live != 0; }
    float slotLevel(int i) const { return _voices[i].levelNow(); }   // the voice's frame gain 0..1: the mouth

    void init() {
        furby_tables_init();
        for (int i = 0; i < 128; i++) _map[i] = NONE;
        for (int i = 0; i < FURBY_POOL; i++) {
            _voices[i].live = 0;
            _held[i] = _dying[i] = _sust[i] = false;
            _note[i] = 255; _age[i] = 0;
        }
        _clock = 0; _pedal = false; _gctr = 0; lastUnit = -1; lastSeg = -1; _mode = M_SOUNDS; _wheel = 0.0f;
        _ens.clear(); _vibPhase = 0; _shelf.z1 = _shelf.z2 = 0.0f;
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

    // The wheel normally bends +-2 semitones. The BNDR knob (circuit bender) widens that to +-24 semitones and makes the voices
    // glitch in proportion to how far the wheel is bent (see FurbyVoice::_bend).
    void pitchBend(int16_t bend) { _wheel = (float)bend * (1.0f / 8192.0f); _applyBend(); }
    float wheel() const { return _wheel; }

    // =======================================================================
    //  Sustain pedal (core 0)
    // =======================================================================
    void setPedal(bool down) {
        service();
        const bool was = _pedal;
        _pedal = down;
        if (was && !down) {                                   // pedal up: release everything it was holding
            for (int i = 0; i < FURBY_POOL; i++)
                if (_sust[i]) { _sust[i] = false; if (_voices[i].live) _voices[i].relReq = (uint8_t)(_voices[i].relReq + 1); }
        }
    }
    bool sustainActive() const { return _pedal; }

    // =======================================================================
    //  Notes (core 0)
    // =======================================================================
    // which ROM unit does this key play with the current bank? -1 = none
    uint8_t mode() const { return _mode; }
    // number of pages the BANK knob selects between in the current mode
    static constexpr int CHOIR_PAGES = 16;   // choir mode: CC1 (BANK) picks one of 16 groups of quotes, the QUOT knob a quote inside the group
    int choirPageSize() const { return (FURBY_N_UNITS + CHOIR_PAGES - 1) / CHOIR_PAGES; }
    int pageCount() const { return _mode == M_SYLLABLES ? FURBY_SEG_BANKS : _mode == M_CHOIR ? CHOIR_PAGES : FURBY_BANKS; }
    int pageNow()   const { return bankIndexN(pv[P_BANK], pageCount()); }
    // the unit a choir-mode key plays: bank page + the QUOT knob
    int quoteUnit() const { int u = bankIndexN(pv[P_BANK], CHOIR_PAGES) * choirPageSize() + (int)pv[P_MONO] * choirPageSize() / 128; return u < FURBY_N_UNITS ? u : FURBY_N_UNITS - 1; }
    // syllable index (into FURBY_SEGS) that this key plays in syllable mode, -1 = none
    int segForNote(uint8_t note) const {
        if (_mode != M_SYLLABLES || (int)note < FIRST_NOTE || (int)note >= FIRST_NOTE + BANK_KEYS) return -1;
        const int s = bankIndexN(pv[P_BANK], FURBY_SEG_BANKS) * BANK_KEYS + (note - FIRST_NOTE);
        return s < FURBY_N_SEGS ? s : -1;
    }
    // which ROM unit does this key play? -1 = none  (syllable mode: the unit the syllable belongs to; choir: the chosen quote)
    int unitForNote(uint8_t note) const {
        if (_mode == M_CHOIR) return quoteUnit();
        if (_mode == M_SYLLABLES) { const int s = segForNote(note); return s < 0 ? -1 : (int)FURBY_SEGS[s].unit; }
        if ((int)note < FIRST_NOTE || (int)note >= FIRST_NOTE + BANK_KEYS) return -1;
        const int u = bankIndex(pv[P_BANK]) * BANK_KEYS + (note - FIRST_NOTE);
        return u < FURBY_N_UNITS ? u : -1;
    }
    // name of what a key plays, for the display: "AH", or "DAH_MAI_DEE.2" for a syllable
    void soundLabel(char* out, size_t n) const {
        const int u = lastUnit;
        if (u < 0) { snprintf(out, n, "-"); return; }
        if (lastSeg >= 0) snprintf(out, n, "%.6s.%d", FURBY_UNITS[u].name, (int)(lastSeg + 1) % 100);   // the status block is 9 characters wide
        else              snprintf(out, n, "%.9s", FURBY_UNITS[u].name);
    }
    const char* unitName(int u) const { return (u >= 0 && u < FURBY_N_UNITS) ? FURBY_UNITS[u].name : ""; }

    void noteOn(uint8_t note, uint8_t velocity) {
        if (note > 127) return;
        service();
        const int unit = unitForNote(note);
        if (unit < 0) return;                                 // key without a sound
        if (_map[note] != NONE) _retire(_map[note]);          // same key again without a note-off

        while (_countCounted() >= MAX_ACTIVE_VOICES) {        // polyphony cap: the new note wins
            const int v = _pickVictim();
            if (v < 0) break;
            _retire(v);
        }
        int slot = _findFree();
        if (slot < 0) slot = _waitFree();
        if (slot < 0) return;
        _start(slot, note, unit, _mode == M_SYLLABLES ? segForNote(note) : -1, velocity);
    }

    void noteOff(uint8_t note) {
        if (note > 127) return;
        service();
        const uint8_t v = _map[note];
        if (v == NONE) return;                                // stolen, or never started
        _map[note] = NONE;
        if (_held[v]) {
            _held[v] = false;
            if (!ep.gate) return;                             // one-shot: the sound plays to its end whatever the key does
            if (_pedal) _sust[v] = true;                      // pedal down: keep sounding
            else        _voices[v].relReq = (uint8_t)(_voices[v].relReq + 1);
        }
    }

    // Core 0, call every loop(): forget voices that ended by themselves (a one-shot sound that ran out while its key is
    // still down). Core 1 hands such a voice back by clearing live; the bookkeeping here must follow.
    void service() {
        for (int i = 0; i < FURBY_POOL; i++) {
            if (_voices[i].live || !(_held[i] || _sust[i] || _dying[i])) continue;
            if (_note[i] < 128 && _map[_note[i]] == i) _map[_note[i]] = NONE;
            _held[i] = _sust[i] = _dying[i] = false;
        }
    }

    void allNotesOff() {                                      // normal release of everything held or pedal-sustained
        for (int i = 0; i < FURBY_POOL; i++) {
            if (_voices[i].live && (_held[i] || _sust[i])) {
                _held[i] = false; _sust[i] = false;
                _voices[i].relReq = (uint8_t)(_voices[i].relReq + 1);
            }
        }
        for (int i = 0; i < 128; i++) _map[i] = NONE;
    }

    void panic() {                                            // everything fades within STEAL_RELEASE_MS
        for (int i = 0; i < FURBY_POOL; i++) if (_voices[i].live) _retire(i);
        for (int i = 0; i < 128; i++) _map[i] = NONE;
    }

    // =======================================================================
    //  Audio (core 1) — lock-free, no libm, no flash-resident callees
    // =======================================================================
    HOT void tick(int16_t& outL, int16_t& outR) {
        if (_gctr == 0) _globalControl();
        if (++_gctr >= CONTROL_DIV) _gctr = 0;

        uint32_t live = 0;                                    // which voices has core 0 published?
        for (int i = 0; i < FURBY_POOL; i++) live |= (uint32_t)(_voices[i].live != 0) << i;
        __dmb();                                              // acquire, after the flag reads

        float bus = 0.0f;
        while (live) {
            const int i = __builtin_ctz(live);
            live &= live - 1;
            _voices[i].render(ep, bus);
        }

        const float mono = _shelf.tick(bus);

        float L, R;
        _ens.process(mono, ep.ensDepth, ep.ensShimmer, ep.ensMix, ep.ensSlowInc, L, R);

        outL = (int16_t)(softSat(L * ep.gain) * 32767.0f);
        outR = (int16_t)(softSat(R * ep.gain) * 32767.0f);
    }

    // =======================================================================
    //  Diagnostics (core 0)
    // =======================================================================
    uint8_t activeCount()  const { uint8_t n = 0; for (int i = 0; i < FURBY_POOL; i++) if (_voices[i].live) n++; return n; }
    uint8_t countedVoices() const { return (uint8_t)_countCounted(); }
    bool        voiceLive(int i)  const { return _voices[i].live; }
    bool        voiceHeld(int i)  const { return _held[i]; }
    bool        voiceSust(int i)  const { return _sust[i]; }
    bool        voiceDying(int i) const { return _dying[i]; }
    uint8_t     voiceNote(int i)  const { return _note[i]; }
    float       voiceLevel(int i) const { return _voices[i].levelNow(); }
    const char* voiceState(int i) const { static const char* n[] = { "IDLE", "ATK ", "HOLD", "REL " }; return n[_voices[i].st & 3]; }
    float       modSemis()        const { return ep.modSemis; }

private:
    static constexpr uint8_t NONE = 0xFF;

    FurbyVoice  _voices[FURBY_POOL];
    bool        _held[FURBY_POOL];     // key is down
    bool        _sust[FURBY_POOL];     // key is up but the pedal holds the voice
    bool        _dying[FURBY_POOL];    // fast release requested
    uint8_t     _note[FURBY_POOL];
    uint32_t    _age[FURBY_POOL];
    uint8_t     _map[128];             // note -> slot of the voice whose key is down
    uint32_t    _clock = 0;
    uint8_t     _patchIdx = 0;
    uint8_t     _mode = M_SOUNDS;
    float       _wheel = 0.0f;         // pitch wheel -1 .. 1
    void _applyBend() {
        const float a = pv[P_BEND] * (1.0f / 127.0f);
        ep.bend = _wheel * (2.0f + 22.0f * a);
        ep.glitch = a * fabsf(_wheel);
    }
    bool        _pedal = false;

    // core-1 state
    uint8_t     _gctr = 0;
    uint32_t    _vibPhase = 0;
    Shelf       _shelf;
    Ensemble    _ens;

    // ---- core 1: once per control block -----------------------------------
    HOT void _globalControl() {
        _vibPhase += ep.vibInc * (uint32_t)CONTROL_DIV;
        const float lfo = (float)Wavetable::sine(_vibPhase >> PHASE_SHIFT) * (1.0f / 32767.0f);
        ep.modSemis = ep.vibDepth * lfo + ep.bend;
        if (!_shelf.sane()) { _shelf.z1 = _shelf.z2 = 0.0f; }
    }

    // ---- core 0: allocation ------------------------------------------------
    int _countCounted() const {
        int n = 0;
        for (int i = 0; i < FURBY_POOL; i++) if (_voices[i].live && !_dying[i]) n++;
        return n;
    }
    int _findFree() const {
        for (int i = 0; i < FURBY_POOL; i++) if (!_voices[i].live) return i;
        return -1;
    }
    // Quietest voice whose key is up (tail or pedal-sustained); else the oldest held voice.
    int _pickVictim() const {
        int best = -1; float lvl = 2.0f;
        for (int i = 0; i < FURBY_POOL; i++) {
            if (_voices[i].live && !_dying[i] && !_held[i]) {
                const float l = _voices[i].levelNow();
                if (l < lvl) { lvl = l; best = i; }
            }
        }
        if (best >= 0) return best;
        uint32_t oldest = 0xFFFFFFFFu;
        for (int i = 0; i < FURBY_POOL; i++)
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
    void _start(int slot, uint8_t note, int unit, int seg, uint8_t velocity) {
        const uint8_t* fr = FURBY_FRAMES + FURBY_UNITS[unit].first;
        uint16_t n = FURBY_UNITS[unit].frames;
        if (seg >= 0) { fr += (uint32_t)FURBY_SEGS[seg].start * FURBY_FRAME_BYTES; n = FURBY_SEGS[seg].frames; }
        float keyOct = 0.0f;
        if (_mode == M_CHOIR) keyOct = log2f(440.0f * powf(2.0f, ((float)note - 69.0f) * (1.0f / 12.0f)) * (1.0f / 50.0f));
        __dmb();                                              // acquire: core 1's last accesses to this slot are done
        _note[slot] = note; _age[slot] = ++_clock;
        _held[slot] = true; _sust[slot] = false; _dying[slot] = false;
        _map[note] = (uint8_t)slot;
        slotSerial[slot] = (uint16_t)(slotSerial[slot] + 1 + (_clock & 7)); slotUnit[slot] = (int16_t)unit;
        slotSeg[slot] = (int8_t)(seg >= 0 && FURBY_SEGS[seg].of > 1 ? FURBY_SEGS[seg].idx : -1);
        slotLook[slot] = (uint8_t)(((unsigned)unit * 37u + (unsigned)(seg < 0 ? 0 : FURBY_SEGS[seg].idx) * 101u + 11u) & 0xFF);
        slotMean[slot] = FurbyVoice::meanPitchOct(fr, n);
        lastUnit = (int16_t)unit; lastSeg = (int16_t)(seg >= 0 && FURBY_SEGS[seg].of > 1 ? FURBY_SEGS[seg].idx : -1);   // numbered only when the sound has several
        _voices[slot].start(fr, n, velocity, _mode == M_CHOIR, keyOct, ep, _clock);
        __dmb();                                              // everything above visible before...
        _voices[slot].live = 1;                               // ...core 1 starts rendering it
    }

    // ---- core 0: knob value -> engine value -------------------------------------
    void _derive(uint8_t id) {
        const float f = pv[id] / 127.0f;
        switch (id) {
            case P_BANK:    break;                            // read by unitForNote()
            case P_MODE:    _mode = modeOf(pv[id]); break;
            case P_BEND:    _applyBend(); break;
            case P_PITCH:   ep.pitchOct = pitchSemitones(pv[id]) / 12.0f; break;
            case P_FLAT:    ep.flat = f; break;
            case P_MONO:    ep.monoOct = log2f(monoHz(pv[id]) / 50.0f); break;
            case P_FORM: {
                const float r = powf(2.0f, formSemitones(pv[id]) / 12.0f);        // formant ratio
                ep.stepPerSample = 0.25f * r * ((float)FURBY_LAT_HZ * 4.0f / (float)SAMPLE_RATE);
                ep.latRate = (float)FURBY_LAT_HZ * r;
                ep.invLatRate = 1.0f / ep.latRate;
                ep.invBlockSteps = 1.0f / ((float)CONTROL_DIV * ep.stepPerSample);
                break;
            }
            case P_SPEED:   ep.speed = speedFactor(pv[id]); break;
            case P_BRIGHT:  _shelf.design(3000.0f, brightDb(pv[id])); break;
            case P_JITTER:  ep.jitter = jitterFrac(pv[id]); break;
            case P_GATE:    ep.gate = gated(pv[id]); break;
            case P_ATTACK:  ep.atkRate = envRate(attackSeconds(pv[id]));  break;
            case P_RELEASE: ep.relRate = envRate(releaseSeconds(pv[id])); break;
            case P_BUZZ:    ep.buzz = f; break;
            case P_BREATH:  ep.breath = f; break;
            case P_VIB_DEPTH: ep.vibDepth = f * VIB_MAX_SEMITONES; break;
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