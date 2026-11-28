// Engine tests for the choir (REAL source files, mocked hardware headers).
#include <Arduino.h>
#include <vector>
#include <set>
#include <random>
#include <thread>
#include <atomic>
#define private public            // test-only: inspect core-0 bookkeeping
#include "choir_manager.h"
#undef private

static ChoirManager sm;
static int fails = 0;
#define CHECK(cond, ...) do { if (!(cond)) { fails++; printf("  FAIL (line %d): %s   ", __LINE__, #cond); printf(__VA_ARGS__); printf("\n"); } } while (0)
#define SECTION(name) printf("\n== %s ==\n", name)

struct Stats { double peak = 0, sumsq = 0; long n = 0; double rms() const { return n ? sqrt(sumsq / n) : 0; } };
static Stats run(int n) {
    Stats st;
    for (int i = 0; i < n; i++) {
        int16_t l, r; sm.tick(l, r);
        const double a = fmax(fabs((double)l), fabs((double)r)); if (a > st.peak) st.peak = a;
        st.sumsq += (double)l * l; st.n++;
    }
    return st;
}
static inline int secs(double s) { return (int)(s * SAMPLE_RATE); }
static void delayHook(uint32_t us) { for (int i = 0; i < (int)(us * 44100ull / 1000000ull) + 1; i++) { int16_t l, r; sm.tick(l, r); } }
static void fresh() { sm.init(); sm.setPedal(false); }

static bool invariants(const char* when) {
    bool ok = true; int counted = 0, live = 0;
    for (int i = 0; i < CHOIR_POOL; i++) {
        if (sm._voices[i].live) { live++; if (!sm._dying[i]) counted++; }
        if (sm._voices[i].live && sm._held[i]) {
            if (sm._dying[i] || sm._sust[i])                       { printf("  [%s] V%d held and dying/sustained\n", when, i); ok = false; }
            if (sm._note[i] >= 128 || sm._map[sm._note[i]] != i)   { printf("  [%s] V%d held note %u not mapped to it\n", when, i, sm._note[i]); ok = false; }
        }
        if (sm._sust[i] && (!sm._voices[i].live || sm._held[i] || sm._dying[i])) { printf("  [%s] V%d sustained but not live / held / dying\n", when, i); ok = false; }
    }
    for (int n = 0; n < 128; n++) {
        const uint8_t v = sm._map[n]; if (v == ChoirManager::NONE) continue;
        if (v >= CHOIR_POOL || !sm._voices[v].live || !sm._held[v] || sm._note[v] != n) { printf("  [%s] map[%d]=%u invalid\n", when, n, v); ok = false; }
    }
    if (counted > MAX_ACTIVE_VOICES) { printf("  [%s] counted %d > cap\n", when, counted); ok = false; }
    if (live > CHOIR_POOL)         { printf("  [%s] live %d > pool\n", when, live); ok = false; }
    return ok;
}
static int heldCount() { int n = 0; for (int i = 0; i < CHOIR_POOL; i++) n += (sm._voices[i].live && sm._held[i]); return n; }
static int sustCount() { int n = 0; for (int i = 0; i < CHOIR_POOL; i++) n += (sm._voices[i].live && sm._sust[i]); return n; }

static void test_params() {
    SECTION("parameter table");
    for (int p = 0; p < N_PATCHES; p++) {
        CHECK(PATCHES[p][P_VOL] >= 60 && PATCHES[p][P_VOL] <= 120, "patch %d: VOL misaligned (%d)", p, PATCHES[p][P_VOL]);
        for (int i = 0; i < N_PARAMS; i++) CHECK(PATCHES[p][i] <= 127, "patch %d param %d > 127", p, i);
    }
    for (int i = 0; i < N_PARAMS; i++) for (int j = i + 1; j < N_PARAMS; j++)
        CHECK(PARAM_INFO[i].cc != PARAM_INFO[j].cc, "params %s and %s share CC %d", PARAM_INFO[i].cmd, PARAM_INFO[j].cmd, PARAM_INFO[i].cc);
    for (int i = 0; i < N_PARAMS; i++) for (int j = i + 1; j < N_PARAMS; j++)
        CHECK(strcmp(PARAM_INFO[i].cmd, PARAM_INFO[j].cmd) != 0, "duplicate serial name %s", PARAM_INFO[i].cmd);
    std::set<int> cells;
    for (int i = 0; i < N_KNOBS; i++) {
        CHECK(PARAM_INFO[i].col < 8 && PARAM_INFO[i].row < 3, "knob %s has no cell", PARAM_INFO[i].cmd);
        CHECK(cells.insert(PARAM_INFO[i].row * 8 + PARAM_INFO[i].col).second, "knob %s shares a grid cell", PARAM_INFO[i].cmd);
        CHECK(!(PARAM_INFO[i].row == 2 && PARAM_INFO[i].col >= 5), "knob %s sits where the status block is", PARAM_INFO[i].cmd);
        CHECK(strlen(PARAM_INFO[i].label) <= 4, "label %s too long for a cell", PARAM_INFO[i].label);
        CHECK(PARAM_INFO[i].group <= G_OUT, "knob %s has an unknown group", PARAM_INFO[i].cmd);
    }
    CHECK(paramForCC(1) == P_VOWEL && paramForCC(2) == P_VOICE && paramForCC(3) == P_BREATH && paramForCC(4) == P_TALK, "AKAI K1-K4");
    CHECK(paramForCC(5) == P_ATTACK && paramForCC(6) == P_RELEASE && paramForCC(7) == P_VOL && paramForCC(8) == P_ENS_MIX, "AKAI K5-K8");
    for (int i = 0; i < N_PARAMS; i++) CHECK(paramForCC(PARAM_INFO[i].cc) == i, "CC %d does not map back to %s", PARAM_INFO[i].cc, PARAM_INFO[i].cmd);
    for (int v = 0; v < N_VOICE_TYPES; v++) for (int w = 0; w < N_VOWELS; w++) {
        CHECK(VOWEL_TRIM[v][w] > 0.3f && VOWEL_TRIM[v][w] < 3.0f, "vowel trim [%d][%d] out of range", v, w);
        for (int k = 0; k < N_FORMANTS; k++) {
            const FormantRow& r = FORMANT_TAB[v][w][k];
            CHECK(r.hz > 100 && r.hz < 5500 && r.bw > 20 && r.bw < 300 && r.db <= 0 && r.db > -80, "formant row [%d][%d][%d] implausible", v, w, k);
            if (k) CHECK(r.hz > FORMANT_TAB[v][w][k - 1].hz, "formants of voice %d vowel %d not ascending", v, w);
        }
    }
    fresh();
    CHECK(sm.handleCC(11, 50) && sm.pv[P_VOL] == 50,            "CC11 expression -> volume");
    CHECK(sm.handleCC(93, 77) && sm.pv[P_ENS_MIX] == 77,         "CC93 chorus send -> ensemble mix");
    CHECK(sm.handleCC(94, 66) && sm.pv[P_ENS_DEPTH] == 66,       "CC94 celeste depth -> ensemble depth");
    CHECK(sm.handleCC(64, 127) && sm.sustainActive(),            "CC64 down -> sustain");
    CHECK(sm.handleCC(64, 0)   && !sm.sustainActive(),           "CC64 up");
    CHECK(!sm.handleCC(100, 5),                                  "unused CC reported unused");
    sm.loadPatch(1); CHECK(!strcmp(sm.patchName, "Oo Pad"), "patch name"); sm.setParam(P_BREATH, 3); CHECK(!strcmp(sm.patchName, "Custom"), "edit -> Custom");
    for (int p = 0; p < N_PATCHES; p++) { sm.loadPatch(p); CHECK(!strcmp(sm.patchName, PATCH_NAMES[p]), "patch %d name", p); }
    sm.setParam(P_VOWEL, 127); CHECK(fabsf(sm.ep.vowelPos - 4.0f) < 1e-6f, "vowel knob 127 = u (4.0)");
    sm.setParam(P_VOICE, 127); CHECK(fabsf(sm.ep.voicePos - 3.0f) < 1e-6f, "voice knob 127 = soprano (3.0)");
    sm.setParam(P_SIZE, 64); CHECK(fabsf(sm.ep.sizeScale - 1.0f) < 1e-6f, "size 64 = no shift");
    sm.setParam(P_SIZE, 127); CHECK(fabsf(sm.ep.sizeScale - powf(2.0f, 6.0f * 63.0f / 63.5f / 12.0f)) < 2e-3f, "size 127 = about +6 semitones (%f)", sm.ep.sizeScale);
    sm.setParam(P_BW, 0); CHECK(fabsf(sm.ep.bwScale - 0.5f) < 1e-6f, "bandwidth 0 = half"); sm.setParam(P_BW, 127); CHECK(sm.ep.bwScale > 1.97f && sm.ep.bwScale < 2.0f, "bandwidth 127 = about double");
    sm.setParam(P_ATTACK, 100); CHECK(fabsf(1.0f / (sm.ep.atkRate * SAMPLE_RATE) - attackSeconds(100)) < 1e-4f, "attack rate matches attackSeconds");
    sm.setParam(P_DETUNE, 0); CHECK(!sm.ep.unison, "no detune -> no 2nd saw"); sm.setParam(P_DETUNE, 127); CHECK(sm.ep.unison && sm.ep.detuneRatio > 1.009f && sm.ep.detuneRatio < 1.0105f, "18 cents %f", sm.ep.detuneRatio);
    sm.setParam(P_TALK_RATE, 127); CHECK(fabsf((float)sm.ep.talkInc / 4294967296.0f * (SAMPLE_RATE / CONTROL_DIV) - 12.0f) < 0.05f, "talk rate 127 = 12 Hz");
    printf("  ok\n");
}

static void test_basic() {
    SECTION("one note: attack, hold, release, voice returned to the pool");
    fresh(); sm.setParam(P_ATTACK, 100); sm.setParam(P_RELEASE, 60); sm.setParam(P_ENS_MIX, 0);
    sm.noteOn(60, 100);
    CHECK(sm.activeCount() == 1 && invariants("on"), "one voice");
    Stats early = run(secs(0.05)); run(secs(0.15)); Stats later = run(secs(0.2)); run(secs(2.0)); Stats hold = run(secs(0.2));
    printf("  rms 0-50 ms %.0f | 0.2-0.4 s %.0f | held %.0f\n", early.rms(), later.rms(), hold.rms());
    CHECK(early.rms() < 0.15 * hold.rms(), "slow attack: first 50 ms is quiet");
    CHECK(later.rms() < 0.8 * hold.rms(), "still rising at 0.3 s with a 0.6 s attack... then full");
    int v = -1; for (int i = 0; i < CHOIR_POOL; i++) if (sm._voices[i].live) v = i;
    CHECK(sm._voices[v].st == ChoirVoice::HOLD && sm._voices[v].level == 1.0f, "holds at full level (no decay)");
    sm.noteOff(60); CHECK(invariants("off"), "off");
    run(secs(releaseSeconds(60) + 0.3));
    CHECK(sm.activeCount() == 0, "voice handed back after the release (live=%u)", sm.activeCount());
    CHECK(run(500).peak == 0, "silence after release");
}

static void test_cap() {
    SECTION("polyphony cap: the new note wins, oldest are stolen");
    fresh(); g_delay_us_hook = delayHook;
    const int N = MAX_ACTIVE_VOICES + 8;
    for (int n = 30; n < 30 + N; n++) {
        sm.noteOn(n, 100); CHECK(sm._map[n] != ChoirManager::NONE, "note %d must start at once", n); CHECK(invariants("burst"), "inv"); run(100);
    }
    run(secs(0.1));
    CHECK(sm.activeCount() == MAX_ACTIVE_VOICES, "settles to the cap (%u)", sm.activeCount());
    for (int n = 30; n < 30 + 8; n++) CHECK(sm._map[n] == ChoirManager::NONE, "oldest %d stolen", n);
    for (int n = 38; n < 30 + N; n++) CHECK(sm._map[n] != ChoirManager::NONE, "newest %d held", n);
    g_delay_us_hook = nullptr; printf("  ok: %d notes pressed, the newest %d kept\n", N, MAX_ACTIVE_VOICES);
}

static void test_prefers_released() {
    SECTION("stealing prefers key-up voices (tails) and keeps held keys");
    fresh(); sm.setParam(P_RELEASE, 110);
    for (int n = 40; n < 40 + MAX_ACTIVE_VOICES; n++) { sm.noteOn(n, 100); run(40); }
    run(secs(0.2));
    for (int n = 40; n < 48; n++) sm.noteOff(n);
    run(secs(0.01));
    CHECK(sm.countedVoices() == MAX_ACTIVE_VOICES, "held + tails = cap");
    for (int n = 90; n < 98; n++) { sm.noteOn(n, 100); run(20); CHECK(invariants("steal"), "inv"); }
    for (int n = 48; n < 40 + MAX_ACTIVE_VOICES; n++) CHECK(sm._map[n] != ChoirManager::NONE, "held key %d survives", n);
    for (int n = 90; n < 98; n++) CHECK(sm._map[n] != ChoirManager::NONE, "new key %d plays", n);
    printf("  ok\n");
}

static void test_pool_exhaustion() {
    SECTION("burst larger than the spare slots: waits for a fading voice, never drops the note");
    fresh(); g_delay_us_hook = delayHook;
    for (int n = 40; n < 40 + MAX_ACTIVE_VOICES; n++) { sm.noteOn(n, 100); run(40); }
    run(secs(0.1));
    const int spare = CHOIR_POOL - MAX_ACTIVE_VOICES; uint64_t t0 = g_mock_us;
    for (int n = 100; n < 100 + spare + 1; n++) { sm.noteOn(n, 100); CHECK(sm._map[n] != ChoirManager::NONE, "burst note %d dropped", n); CHECK(invariants("burst"), "inv"); }
    printf("  %d simultaneous steals with %d spare slots: core 0 waited %.2f ms\n", spare + 1, spare, (g_mock_us - t0) / 1000.0);
    CHECK(g_mock_us - t0 < 12000, "wait stays bounded");
    run(secs(0.1)); g_delay_us_hook = nullptr;
}

static void test_pedal() {
    SECTION("sustain pedal");
    fresh(); sm.setParam(P_RELEASE, 40);
    sm.setPedal(true); sm.noteOn(60, 100); sm.noteOn(64, 100); run(secs(0.3));
    sm.noteOff(60); sm.noteOff(64);
    CHECK(sm._map[60] == ChoirManager::NONE && heldCount() == 0 && sustCount() == 2, "keys up, both voices sustained (held %d, sust %d)", heldCount(), sustCount());
    run(secs(2.0)); CHECK(sm.activeCount() == 2 && invariants("pedal"), "still sounding 2 s after key-up while the pedal is down");
    Stats s = run(2000); CHECK(s.rms() > 100, "and audible");
    sm.setPedal(false); CHECK(sustCount() == 0, "pedal up clears the sustain flags");
    run(secs(releaseSeconds(40) + 0.3)); CHECK(sm.activeCount() == 0, "voices released after the pedal goes up (live=%u)", sm.activeCount());

    fresh(); sm.setParam(P_RELEASE, 40);
    sm.noteOn(60, 100); sm.setPedal(true); sm.noteOff(60); run(secs(1.0));                   // pedal pressed AFTER the key
    CHECK(sm.activeCount() == 1, "pedal pressed after the key still catches the release"); sm.setPedal(false); run(secs(2.0)); CHECK(sm.activeCount() == 0, "released");

    fresh(); sm.setParam(P_RELEASE, 40);
    sm.noteOn(60, 100); sm.noteOff(60); run(secs(releaseSeconds(40) + 0.3)); sm.setPedal(true); sm.setPedal(false);   // already gone: nothing to hold
    CHECK(sm.activeCount() == 0 && invariants("late pedal"), "a pedal press after the release does nothing");

    fresh(); sm.setParam(P_RELEASE, 40); sm.setPedal(true);
    sm.noteOn(60, 100); sm.noteOff(60); sm.noteOn(60, 100); run(secs(0.3));                  // same key twice under the pedal
    CHECK(sm.activeCount() == 2 && heldCount() == 1 && sustCount() == 1 && invariants("retrigger"), "retrigger under the pedal: 1 held + 1 sustained");
    sm.noteOff(60); sm.setPedal(false); run(secs(releaseSeconds(40) + 0.3)); CHECK(sm.activeCount() == 0, "all released");
    printf("  ok\n");

    SECTION("stealing with the pedal: sustained (key-up) voices go before held keys");
    fresh(); g_delay_us_hook = delayHook; sm.setPedal(true);
    const int H = MAX_ACTIVE_VOICES / 2;
    for (int n = 40; n < 40 + H; n++) { sm.noteOn(n, 100); run(30); }
    for (int n = 40; n < 40 + H; n++) sm.noteOff(n);                                          // H sustained
    for (int n = 80; n < 80 + H; n++) { sm.noteOn(n, 100); run(30); }                          // H held keys: at the cap
    run(secs(0.2)); CHECK(sm.countedVoices() == MAX_ACTIVE_VOICES && sustCount() == H && heldCount() == H, "%d sustained + %d held = cap", H, H);
    for (int n = 100; n < 100 + H / 2; n++) { sm.noteOn(n, 100); run(20); CHECK(invariants("steal"), "inv"); }
    for (int n = 80; n < 80 + H; n++) CHECK(sm._map[n] != ChoirManager::NONE, "held key %d survives", n);
    CHECK(sustCount() == H - H / 2, "%d of the %d sustained voices were stolen (%d left)", H / 2, H, sustCount());
    sm.allNotesOff(); run(secs(0.1)); CHECK(sustCount() == 0 && heldCount() == 0, "allNotesOff releases sustained voices too");
    sm.setPedal(false); run(secs(7)); CHECK(sm.activeCount() == 0, "everything ends (live=%u)", sm.activeCount());
    g_delay_us_hook = nullptr; printf("  ok\n");
}

static void test_same_note() {
    SECTION("same note repeatedly / duplicates / stale note-offs");
    fresh(); g_delay_us_hook = delayHook; sm.setParam(P_RELEASE, 30); std::mt19937 rng(1);
    for (int i = 0; i < 3000; i++) {
        sm.noteOn(60, 100); CHECK(sm._map[60] != ChoirManager::NONE, "on"); run(rng() % 400);
        sm.noteOff(60);     CHECK(sm._map[60] == ChoirManager::NONE, "off"); run(rng() % 400);
        if (!invariants("repeat")) break;
    }
    run(secs(3)); CHECK(sm.activeCount() == 0, "no stuck voices after 3000 retriggers (live=%u)", sm.activeCount());
    sm.noteOn(64, 100); sm.noteOn(64, 100); run(secs(0.05)); CHECK(heldCount() == 1, "duplicate note-on keeps one held voice");
    sm.noteOff(64); run(secs(3)); CHECK(sm.activeCount() == 0, "released");
    fresh(); for (int n = 0; n < MAX_ACTIVE_VOICES + 1; n++) { sm.noteOn(n, 100); run(40); }
    run(secs(0.1)); const int before = heldCount(); sm.noteOff(0); CHECK(before == heldCount(), "stale note-off for a stolen note changes nothing");
    g_delay_us_hook = nullptr; printf("  ok\n");
}

static void test_modulation() {
    SECTION("pitch bend and vibrato");
    fresh(); sm.setParam(P_VIB_DEPTH, 0);
    sm.pitchBend(8191); run(CONTROL_DIV * 2); CHECK(fabsf(sm.modRatio() - powf(2.0f, (8191.0f * 2.0f / 8192.0f) / 12.0f)) < 2e-6f, "bend +2 st %.7f", sm.modRatio());
    sm.pitchBend(-8192); run(CONTROL_DIV * 2); CHECK(fabsf(sm.modRatio() - powf(2.0f, -2.0f / 12.0f)) < 2e-6f, "bend -2 st");
    sm.pitchBend(0); sm.setParam(P_VIB_DEPTH, 127); sm.setParam(P_VIB_RATE, 90);
    float mn = 9, mx = 0; for (int i = 0; i < secs(1.0); i++) { int16_t l, r; sm.tick(l, r); mn = fminf(mn, sm.modRatio()); mx = fmaxf(mx, sm.modRatio()); }
    const float e = powf(2.0f, VIB_MAX_SEMITONES / 12.0f);
    printf("  vibrato ratio %.5f .. %.5f (expect %.5f .. %.5f)\n", mn, mx, 1.0f / e, e);
    CHECK(mx > 0.995f * e && mn < 1.005f / e && mx < 1.001f * e, "vibrato swings +-%.2f semitones", VIB_MAX_SEMITONES);
    // a note's pitch really follows the bend: read the voice's phase increment (Hz = inc * fs / 2^32)
    fresh(); sm.setParam(P_DETUNE, 0); sm.setParam(P_VIB_DEPTH, 0); sm.noteOn(69, 100); run(secs(0.05));
    int v = -1; for (int i = 0; i < CHOIR_POOL; i++) if (sm._voices[i].live) v = i;
    auto hz = [&]() { run(CONTROL_DIV * 4); return (double)sm._voices[v].inc * SAMPLE_RATE / 4294967296.0; };
    const double f0 = hz(); sm.pitchBend(8191); const double f1 = hz();
    const double want = powf(2.0f, 2.0f * 8191 / 8192 / 12.0f);
    printf("  note 69: %.2f Hz (expect 440) -> bent up: %.2f Hz (ratio %.4f, expect %.4f)\n", f0, f1, f1 / f0, want);
    CHECK(fabs(f0 - 440.0) < 0.2, "A4 is 440 Hz (%.3f)", f0);
    CHECK(fabs(f1 / f0 - want) < 0.001, "pitch follows the bend");
    sm.pitchBend(0); sm.noteOff(69); run(secs(3));
}


static void test_vowels() {
    SECTION("vowel engine: formants follow the table, the morph is continuous, TALK picks random vowels");
    // 1. the five formant filters sit where FORMANT_TAB says (knob end points, every voice type)
    fresh(); sm.setParam(P_SIZE, 64);
    for (int vt = 0; vt < 4; vt++) for (int w = 0; w < 5; w++) {
        sm.loadPatch(0); sm.setParam(P_VOICE, (uint8_t)llroundf(vt * 127.0f / 3.0f)); sm.setParam(P_VOWEL, (uint8_t)llroundf(w * 127.0f / 4.0f)); sm.setParam(P_TALK, 0); sm.setParam(P_SIZE, 64);
        sm._vpInit = false; run(CONTROL_DIV * 3);
        const float tp = voicePos(sm.pv[P_VOICE]), vp = vowelPos(sm.pv[P_VOWEL]);
        for (int k = 0; k < N_FORMANTS; k++) {
            const int j = (int)tp > 2 ? 2 : (int)tp, i = (int)vp > 3 ? 3 : (int)vp; const float ft = tp - j, fv = vp - i;
            const float h0 = FORMANT_TAB[j][i][k].hz + fv * (FORMANT_TAB[j][i + 1][k].hz - FORMANT_TAB[j][i][k].hz);
            const float h1 = FORMANT_TAB[j + 1][i][k].hz + fv * (FORMANT_TAB[j + 1][i + 1][k].hz - FORMANT_TAB[j + 1][i][k].hz);
            const float want = h0 + ft * (h1 - h0);
            CHECK(fabsf(sm.fHz[k] - want) < 0.5f, "voice %d vowel %d F%d: %.1f Hz, table %.1f Hz", vt, w, k + 1, sm.fHz[k], want);
        }
    }
    // 2. SIZE scales every formant
    fresh(); sm.setParam(P_VOWEL, 0); sm.setParam(P_VOICE, 127); sm.setParam(P_TALK, 0); sm.setParam(P_SIZE, 64); sm._vpInit = false; run(64); const float a1 = sm.fHz[1];
    sm.setParam(P_SIZE, 127); run(64); CHECK(fabsf(sm.fHz[1] / a1 - sm.ep.sizeScale) < 1e-3f, "size scales F2 by %.3f (%.3f)", sm.ep.sizeScale, sm.fHz[1] / a1);
    // 3. the vowel glides: sweeping the knob never moves F2 by more than the glide allows in one control step
    fresh(); sm.setParam(P_TALK, 0); sm.setParam(P_VOICE, 80); sm.setParam(P_TALK_GLIDE, 60); sm.setParam(P_VOWEL, 0); sm._vpInit = false; run(64);
    sm.setParam(P_VOWEL, 127); float prev = sm.fHz[1], worst = 0, f2a = prev; 
    for (int i = 0; i < secs(1.5); i++) { int16_t l, r; sm.tick(l, r); if (i % CONTROL_DIV == 1) { worst = fmaxf(worst, fabsf(sm.fHz[1] - prev)); prev = sm.fHz[1]; } }
    printf("  F2 glides %.0f -> %.0f Hz, largest step %.1f Hz per control block\n", f2a, prev, worst);
    CHECK(fabsf(prev - FORMANT_TAB[1][4][1].hz * (1 - (sm.ep.voicePos - 1)) - FORMANT_TAB[2][4][1].hz * (sm.ep.voicePos - 1)) < 5.0f, "the glide arrives at the new vowel");
    CHECK(worst < 60.0f, "no jump in F2 while gliding (%.1f Hz)", worst);
    // 4. TALK: random vowel sequence, all five vowels appear, never the same twice in a row, rate as set
    fresh(); sm.setParam(P_TALK, 127); sm.setParam(P_TALK_RATE, 100); sm.setParam(P_TALK_GLIDE, 0); sm._vpInit = false;
    std::set<int> seen; int last = -1, repeats = 0, changes = 0; const float hzT = talkHz(100);
    for (int i = 0; i < secs(20.0); i++) { int16_t l, r; sm.tick(l, r); if (i % CONTROL_DIV == 0) { const int v = (int)lroundf(sm._vTarget); if (v != last) { if (last >= 0) changes++; if (v == last) repeats++; seen.insert(v); last = v; } } }
    printf("  TALK at %.2f Hz: %d vowel changes in 20 s (%.2f /s), vowels used %zu\n", hzT, changes, changes / 20.0, seen.size());
    CHECK(seen.size() == 5, "all five vowels are used");
    CHECK(fabs(changes / 20.0 - hzT) < 0.12 * hzT, "vowel change rate follows the TALK RATE knob (%.2f /s vs %.2f Hz)", changes / 20.0, hzT);
    fresh(); sm.setParam(P_TALK, 0); sm.setParam(P_VOWEL, 50); sm._vpInit = false; run(secs(2.0));
    CHECK(fabsf(sm.vowelNow() - vowelPos(50)) < 1e-4f, "TALK 0: the vowel stays on the knob");
    // 5. a note switched to a different patch jumps to that patch's vowel, it does not glide from the old one
    fresh(); sm.loadPatch(0); sm.setParam(P_TALK_GLIDE, 127); run(64); sm.loadPatch(1); run(CONTROL_DIV * 2);
    CHECK(fabsf(sm.vowelNow() - vowelPos(PATCHES[1][P_VOWEL])) < 1e-4f, "loading a patch sets its vowel at once (%f)", sm.vowelNow());
    printf("  ok\n");
}

static void test_source() {
    SECTION("source: breath noise, voiced level, sub octave, velocity");
    auto rmsOf = [&](int n) { return run(n).rms(); };
    fresh(); sm.setParam(P_ENS_MIX, 0); sm.setParam(P_ATTACK, 0); sm.setParam(P_BUZZ, 0); sm.setParam(P_BREATH, 0); sm.noteOn(60, 100); run(secs(0.2));
    CHECK(rmsOf(secs(0.3)) == 0.0, "buzz 0 + breath 0 = silence");
    sm.setParam(P_BREATH, 127); run(secs(0.1)); const double wh = rmsOf(secs(0.5)); CHECK(wh > 100, "breath alone is audible (rms %.0f)", wh);
    sm.noteOff(60); run(secs(7)); CHECK(sm.activeCount() == 0, "whisper note ends");
    CHECK(run(2000).peak == 0, "breath noise stops with the voice (it is scaled by the envelope)");
    fresh(); sm.setParam(P_ENS_MIX, 0); sm.setParam(P_ATTACK, 0); sm.setParam(P_DETUNE, 0); sm.setParam(P_BREATH, 0); sm.setParam(P_BUZZ, 127); sm.noteOn(52, 100); run(secs(0.3)); const double full = rmsOf(secs(0.5));
    sm.setParam(P_BUZZ, 64); run(secs(0.1)); const double half = rmsOf(secs(0.5)); printf("  voiced level 127 -> 64: rms %.0f -> %.0f\n", full, half);
    CHECK(fabs(half / full - 64.0 / 127.0) < 0.06, "voiced level is linear (%.3f)", half / full);
    // velocity: soft is quieter, never silent
    fresh(); sm.setParam(P_ENS_MIX, 0); sm.setParam(P_ATTACK, 0); sm.setParam(P_BREATH, 0); sm.noteOn(60, 127); run(secs(0.3)); const double vh = rmsOf(secs(0.3));
    fresh(); sm.setParam(P_ENS_MIX, 0); sm.setParam(P_ATTACK, 0); sm.setParam(P_BREATH, 0); sm.noteOn(60, 1); run(secs(0.3)); const double vl = rmsOf(secs(0.3));
    printf("  velocity 127 vs 1: %.0f vs %.0f (%.1f dB)\n", vh, vl, 20 * log10(vl / vh)); CHECK(vl > 0.3 * vh && vl < 0.7 * vh, "velocity scales the level between about -10 and -3 dB");
    // sub octave: the voice's third phase runs at half the note frequency
    fresh(); sm.setParam(P_SUB, 127); sm.noteOn(69, 100); run(secs(0.05)); int v = -1; for (int i = 0; i < CHOIR_POOL; i++) if (sm._voices[i].live) v = i; run(CONTROL_DIV * 4);
    CHECK(fabs((double)sm._voices[v].inc3 * 2.0 / (double)sm._voices[v].inc - 1.0) < 1e-6, "sub saw runs one octave down");
    printf("  ok\n");
}

static void test_extremes() {
    SECTION("extremes: every parameter swept while 24 notes play (UBSan float-cast + ASan watch)");
    fresh(); g_delay_us_hook = delayHook;
    for (int n : {0, 12, 24, 60, 96, 120, 127}) sm.noteOn(n, 127);
    sm.pitchBend(8191); sm.setPedal(true);
    for (int round = 0; round < 3; round++)
        for (int p = 0; p < N_PARAMS; p++) for (int v : {0, 1, 64, 126, 127}) { sm.setParam(p, v); Stats s = run(700); CHECK(s.peak <= 32768, "p=%d v=%d peak %f", p, v, s.peak); }
    std::mt19937 rng(7);
    for (int i = 0; i < 60; i++) { sm.noteOn(rng() % 128, 127); run(secs(0.02)); }
    Stats s = run(secs(1)); printf("  stress: peak %.0f rms %.0f\n", s.peak, s.rms());
    sm.setPedal(false); sm.panic(); run(secs(0.2)); CHECK(sm.activeCount() == 0, "panic silences within 200 ms (live=%u)", sm.activeCount());
    g_delay_us_hook = nullptr;
}

static void test_torture() {
    SECTION("random torture (single thread): 250k events incl. pedal, panic, patches, bend, CC floods");
    fresh(); g_delay_us_hook = delayHook; std::mt19937 rng(12345); std::set<int> down; long steals = 0, maxLive = 0;
    for (int ev = 0; ev < 250000; ev++) {
        const int r = rng() % 1000;
        if (r < 300)      { int n = 24 + rng() % 90; const int cb = sm.countedVoices(); sm.noteOn(n, 1 + rng() % 127); down.insert(n); if (cb >= MAX_ACTIVE_VOICES) steals++; CHECK(sm._map[n] != ChoirManager::NONE, "note %d not started", n); }
        else if (r < 580) { if (!down.empty()) { auto it = down.begin(); std::advance(it, rng() % down.size()); sm.noteOff(*it); down.erase(it); } }
        else if (r < 640) { sm.noteOff(rng() % 128); }
        else if (r < 800) { sm.setParam(rng() % N_PARAMS, rng() % 128); }
        else if (r < 860) { sm.handleCC(rng() % 128, rng() % 128); }
        else if (r < 910) { sm.pitchBend((int16_t)((int)(rng() % 16384) - 8192)); }
        else if (r < 920) { sm.loadPatch(rng() % N_PATCHES); }
        else if (r < 950) { sm.setPedal(rng() & 1); }
        else if (r < 954) { sm.panic(); down.clear(); }
        else if (r < 962) { sm.allNotesOff(); down.clear(); }
        if (!invariants("torture")) { printf("  stopped at event %d\n", ev); fails++; break; }
        const long live = sm.activeCount(); if (live > maxLive) maxLive = live;
        run((rng() % 8 == 0) ? rng() % 6000 : rng() % 700);
    }
    sm.setPedal(false); sm.allNotesOff(); down.clear(); run(secs(10));
    CHECK(sm.activeCount() == 0, "all voices returned (live=%u)", sm.activeCount()); CHECK(invariants("end"), "final invariants");
    printf("  250000 events, %ld steals, max live voices %ld (pool %d)\n", steals, maxLive, CHOIR_POOL);
    g_delay_us_hook = nullptr;
}

static std::atomic<bool> g_audio_run{false}; static std::atomic<long> g_audio_samples{0};
static void audioThread(bool paced) {
    while (g_audio_run) { for (int i = 0; i < 64; i++) { int16_t l, r; sm.tick(l, r); } g_audio_samples += 64; if (paced) std::this_thread::sleep_for(std::chrono::microseconds(1450)); }
}
static void test_threads(bool paced, double seconds) {
    SECTION(paced ? "two threads, real-time paced audio" : "two threads, audio flat out (worst-case race windows)");
    fresh(); g_mock_real = true; g_delay_us_hook = nullptr; g_audio_run = true; g_audio_samples = 0;
    std::thread audio(audioThread, paced); std::mt19937 rng(paced ? 99 : 4242); std::set<int> down; long events = 0; bool inv_ok = true;
    const auto t_end = std::chrono::steady_clock::now() + std::chrono::milliseconds((int)(seconds * 1000));
    while (std::chrono::steady_clock::now() < t_end) {
        const int r = rng() % 100;
        if (r < 35)       { int n = 30 + rng() % 80; sm.noteOn(n, 100); down.insert(n); }
        else if (r < 70)  { if (!down.empty()) { auto it = down.begin(); std::advance(it, rng() % down.size()); sm.noteOff(*it); down.erase(it); } }
        else if (r < 82)  { sm.setParam(rng() % N_PARAMS, rng() % 128); }
        else if (r < 88)  { sm.pitchBend((int16_t)((int)(rng() % 16384) - 8192)); }
        else if (r < 90)  { sm.loadPatch(rng() % N_PATCHES); }
        else if (r < 95)  { sm.setPedal(rng() & 1); }
        else if (r < 96)  { sm.panic(); down.clear(); }
        else if (r < 98)  { sm.allNotesOff(); down.clear(); }
        events++;
        for (int n = 0; n < 128; n++) { uint8_t v = sm._map[n]; if (v != ChoirManager::NONE && (v >= CHOIR_POOL || sm._note[v] != n || !sm._held[v])) inv_ok = false; }
        if (paced) std::this_thread::sleep_for(std::chrono::microseconds(rng() % 3000));
    }
    sm.setPedal(false); sm.allNotesOff(); down.clear();
    const auto t0 = std::chrono::steady_clock::now(); bool idle = false;
    while (std::chrono::steady_clock::now() - t0 < std::chrono::seconds(15)) { if (sm.activeCount() == 0) { idle = true; break; } std::this_thread::sleep_for(std::chrono::milliseconds(20)); }
    g_audio_run = false; audio.join(); g_mock_real = false;
    printf("  %ld control events, %ld audio samples (%.1fx real time)\n", events, g_audio_samples.load(), g_audio_samples.load() / (seconds * 44100.0));
    CHECK(inv_ok, "map invariants violated under concurrency"); CHECK(idle, "voices stuck after the race test (live=%u)", sm.activeCount());
}

// Regression: softSat must never exceed +-1 (the output stage converts to int16; > 1 would wrap into a loud click).
// An earlier clamp at |x| = 4 let the curve overshoot to 1.0058 for 3 < |x| < 4.
static void test_softsat_bound() {
    // Near |x| = 3 the curve is cubic-flat, so float rounding gives ~1e-7 wiggles: allow 1e-6. The old bug overshot by 5.8e-3.
    float worst = 0.0f, prev = -2.0f, worst_drop = 0.0f; bool conv_ok = true;
    for (int i = -200000; i <= 200000; i++) {
        const float x = i * 5e-5f, y = softSat(x);
        if (fabsf(y) > worst) worst = fabsf(y);
        if (prev - y > worst_drop) worst_drop = prev - y;
        if (fabsf(y) * 32767.0f >= 32768.0f) conv_ok = false;            // the int16 conversion would leave its range
        prev = y;
    }
    CHECK(worst <= 1.000001f, "softSat overshoots: max |y| = %.7f", worst);
    CHECK(worst_drop <= 1e-6f, "softSat is not monotonic: largest drop %.2e", worst_drop);
    CHECK(conv_ok, "int16 conversion of softSat() output can leave its range");
    CHECK(softSat(0.0f) == 0.0f && softSat(1e6f) == 1.0f && softSat(-1e6f) == -1.0f, "softSat limits");
    CHECK((int16_t)(softSat(3.5f) * 32767.0f) == 32767, "softSat(3.5) converts to full scale without wrapping");
}

int main(int argc, char** argv) {
    const bool quick = (argc > 1 && !strcmp(argv[1], "quick"));
    Wavetable::init();
    if (argc > 1 && !strcmp(argv[1], "threads")) { test_threads(false, 3.0); printf("done\n"); return fails ? 1 : 0; }
    test_softsat_bound(); test_params(); test_vowels(); test_source(); test_basic(); test_cap(); test_prefers_released(); test_pool_exhaustion(); test_pedal(); test_same_note(); test_modulation(); test_extremes();
    if (!quick) test_torture();
    test_threads(false, quick ? 1.0 : 3.0); test_threads(true, quick ? 1.0 : 4.0);
    printf("\nENGINE TESTS: %s (%d failures)\n", fails ? "FAIL" : "PASS", fails);
    return fails ? 1 : 0;
}
