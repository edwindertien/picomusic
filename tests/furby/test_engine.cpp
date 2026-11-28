// Engine tests for the furby (REAL source files, mocked hardware headers).
#include <Arduino.h>
#include <vector>
#include <set>
#include <random>
#include <thread>
#include <atomic>
#define private public            // test-only: inspect core-0 bookkeeping
#include "furby_manager.h"
#undef private

static FurbyManager sm;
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
static void fresh() { sm.init(); sm.setPedal(false); sm.setParam(P_GATE, 127); }   // gated: a key-up releases (the shared tests rely on it)

static bool invariants(const char* when) {
    sm.service();                                           // as loop() does: forget sounds that ended by themselves
    bool ok = true; int counted = 0, live = 0;
    for (int i = 0; i < FURBY_POOL; i++) {
        if (sm._voices[i].live) { live++; if (!sm._dying[i]) counted++; }
        if (sm._voices[i].live && sm._held[i]) {
            if (sm._dying[i] || sm._sust[i])                       { printf("  [%s] V%d held and dying/sustained\n", when, i); ok = false; }
            if (sm._note[i] >= 128 || sm._map[sm._note[i]] != i)   { printf("  [%s] V%d held note %u not mapped to it\n", when, i, sm._note[i]); ok = false; }
        }
        if (sm._sust[i] && (!sm._voices[i].live || sm._held[i] || sm._dying[i])) { printf("  [%s] V%d sustained but not live / held / dying\n", when, i); ok = false; }
    }
    for (int n = 0; n < 128; n++) {
        const uint8_t v = sm._map[n]; if (v == FurbyManager::NONE) continue;
        if (v >= FURBY_POOL || !sm._voices[v].live || !sm._held[v] || sm._note[v] != n) { printf("  [%s] map[%d]=%u invalid\n", when, n, v); ok = false; }
    }
    if (counted > MAX_ACTIVE_VOICES) { printf("  [%s] counted %d > cap\n", when, counted); ok = false; }
    if (live > FURBY_POOL)         { printf("  [%s] live %d > pool\n", when, live); ok = false; }
    return ok;
}
static int heldCount() { int n = 0; for (int i = 0; i < FURBY_POOL; i++) n += (sm._voices[i].live && sm._held[i]); return n; }
static int sustCount() { int n = 0; for (int i = 0; i < FURBY_POOL; i++) n += (sm._voices[i].live && sm._sust[i]); return n; }

static void test_params() {
    SECTION("parameter table, ROM and key mapping");
    for (int p = 0; p < N_PATCHES; p++) {
        CHECK(PATCHES[p][P_VOL] >= 80 && PATCHES[p][P_VOL] <= 127, "patch %d: VOL misaligned (%d)", p, PATCHES[p][P_VOL]);
        for (int i = 0; i < N_PARAMS; i++) CHECK(PATCHES[p][i] <= 127, "patch %d param %d > 127", p, i);
    }
    for (int i = 0; i < N_PARAMS; i++) for (int j = i + 1; j < N_PARAMS; j++) {
        CHECK(PARAM_INFO[i].cc != PARAM_INFO[j].cc, "params %s and %s share CC %d", PARAM_INFO[i].cmd, PARAM_INFO[j].cmd, PARAM_INFO[i].cc);
        CHECK(strcmp(PARAM_INFO[i].cmd, PARAM_INFO[j].cmd) != 0, "duplicate serial name %s", PARAM_INFO[i].cmd);
    }
    std::set<int> cells;
    for (int i = 0; i < N_KNOBS; i++) {
        CHECK(PARAM_INFO[i].col < 8 && PARAM_INFO[i].row < 3, "knob %s has no cell", PARAM_INFO[i].cmd);
        CHECK(cells.insert(PARAM_INFO[i].row * 8 + PARAM_INFO[i].col).second, "knob %s shares a grid cell", PARAM_INFO[i].cmd);
        CHECK(!(PARAM_INFO[i].row == 2 && PARAM_INFO[i].col >= 6), "knob %s sits where the status block is", PARAM_INFO[i].cmd);
        CHECK(strlen(PARAM_INFO[i].label) <= 4, "label %s too long for a cell", PARAM_INFO[i].label);
        CHECK(PARAM_INFO[i].group <= G_OUT, "knob %s has an unknown group", PARAM_INFO[i].cmd);
    }
    CHECK(paramForCC(1) == P_BANK && paramForCC(2) == P_PITCH && paramForCC(3) == P_FLAT && paramForCC(4) == P_FORM, "AKAI K1-K4");
    CHECK(paramForCC(5) == P_SPEED && paramForCC(6) == P_BREATH && paramForCC(7) == P_VOL && paramForCC(8) == P_BEND && paramForCC(CC_ENS_MIX) == P_ENS_MIX, "AKAI K5-K8 (K8 = bender; the ensemble mix keeps its own CC)");
    for (int i = 0; i < N_PARAMS; i++) CHECK(paramForCC(PARAM_INFO[i].cc) == i, "CC %d does not map back to %s", PARAM_INFO[i].cc, PARAM_INFO[i].cmd);
    // the ROM (the test ROM here; the shipped one is checked by test_dsp.py)
    CHECK(FURBY_N_UNITS > 0 && FURBY_ORDER == 12 && FURBY_FRAME_BYTES == 15, "ROM header");
    for (int u = 0; u < FURBY_N_UNITS; u++) {
        CHECK(FURBY_UNITS[u].frames >= 2, "unit %d has %u frames", u, FURBY_UNITS[u].frames);
        CHECK(FURBY_UNITS[u].first + (uint32_t)FURBY_UNITS[u].frames * FURBY_FRAME_BYTES <= FURBY_ROM_BYTES, "unit %d runs past the end of the ROM", u);
        CHECK(strlen(FURBY_UNITS[u].name) <= 15, "unit %d name too long", u);
    }
    static_assert(FIRST_NOTE >= 0 && FIRST_NOTE + BANK_KEYS <= 128, "key range must fit the MIDI range");
    fresh();
    CHECK(sm.handleCC(11, 50) && sm.pv[P_VOL] == 50,            "CC11 expression -> volume");
    CHECK(sm.handleCC(93, 77) && sm.pv[P_ENS_MIX] == 77,         "CC93 chorus send -> ensemble mix");
    CHECK(sm.handleCC(94, 66) && sm.pv[P_ENS_DEPTH] == 66,       "CC94 celeste depth -> ensemble depth");
    CHECK(sm.handleCC(64, 127) && sm.sustainActive(),            "CC64 down -> sustain");
    CHECK(sm.handleCC(64, 0)   && !sm.sustainActive(),           "CC64 up");
    CHECK(!sm.handleCC(100, 5),                                  "unused CC reported unused");
    sm.loadPatch(1); CHECK(!strcmp(sm.patchName, "Robot"), "patch name"); sm.setParam(P_BREATH, 3); CHECK(!strcmp(sm.patchName, "Custom"), "edit -> Custom");
    for (int p = 0; p < N_PATCHES; p++) { sm.loadPatch(p); CHECK(!strcmp(sm.patchName, PATCH_NAMES[p]), "patch %d name", p); }
    // engine values
    sm.setParam(P_PITCH, 64); CHECK(sm.ep.pitchOct == 0.0f, "pitch 64 = as recorded");
    sm.setParam(P_PITCH, 127); CHECK(fabsf(sm.ep.pitchOct * 12.0f - 24.0f) < 0.01f, "pitch 127 = +24 st (%f)", sm.ep.pitchOct * 12.0f);
    sm.setParam(P_PITCH, 0); CHECK(fabsf(sm.ep.pitchOct * 12.0f + 24.0f * 64.0f / 63.0f) < 0.01f, "pitch 0 = about -24 st");
    sm.setParam(P_FORM, 64); CHECK(fabsf(sm.ep.stepPerSample - 0.25f) < 1e-6f && fabsf(sm.ep.latRate - 11025.0f) < 1e-3f, "formant 64 = lattice at 11025 Hz (%f)", sm.ep.stepPerSample);
    sm.setParam(P_FORM, 127); CHECK(fabsf(sm.ep.latRate / 11025.0f - powf(2.0f, 12.0f * 63.0f / 63.0f / 12.0f)) < 1e-3f, "formant 127 = +12 st (ratio %f)", sm.ep.latRate / 11025.0f);
    CHECK(fabsf(sm.ep.invBlockSteps * CONTROL_DIV * sm.ep.stepPerSample - 1.0f) < 1e-5f, "ramp length matches the lattice steps per block");
    sm.setParam(P_SPEED, 64); CHECK(fabsf(sm.ep.speed - 1.0f) < 1e-6f, "speed 64 = 1x"); sm.setParam(P_SPEED, 0); CHECK(fabsf(sm.ep.speed - 0.5f) < 1e-6f, "speed 0 = 0.5x");
    sm.setParam(P_GATE, 63); CHECK(!sm.ep.gate, "gate 63 = one-shot"); sm.setParam(P_GATE, 64); CHECK(sm.ep.gate, "gate 64 = gated");
    sm.setParam(P_MONO, 0); CHECK(fabsf(sm.ep.monoOct - log2f(80.0f / 50.0f)) < 1e-5f, "mono 0 = 80 Hz"); 
    sm.setParam(P_ATTACK, 100); CHECK(fabsf(1.0f / (sm.ep.atkRate * SAMPLE_RATE) - attackSeconds(100)) < 1e-4f, "attack rate matches attackSeconds");
    // key mapping (the host tests build with FIRST_NOTE=0, BANK_KEYS=128: every key plays its own unit)
    sm.setParam(P_MODE, 0);
    CHECK(sm.unitForNote(0) == 0 && sm.unitForNote(127) == 127, "key n plays unit n in the test layout");
    CHECK(bankIndex(0) == 0 && bankIndex(127) == FURBY_BANKS - 1, "bank knob end points");
    printf("  ok\n");
}

static void test_modes() {
    SECTION("key modes: sounds / syllables / quote choir");
    fresh(); CHECK(sm.mode() == M_SOUNDS, "default mode = sounds");
    sm.loadPatch(6); CHECK(sm.mode() == M_SYLLABLES, "patch Syllable selects syllable mode");
    sm.loadPatch(7); CHECK(sm.mode() == M_CHOIR, "patch FurChoir selects choir mode");
    CHECK(modeOf(42) == M_SOUNDS && modeOf(43) == M_SYLLABLES && modeOf(84) == M_SYLLABLES && modeOf(85) == M_CHOIR, "MODE knob thresholds");

    // syllables: the test ROM cuts unit 0 in two halves, so key 1 = second half of unit 0, key 2 = unit 1, ...
    fresh(); sm.setParam(P_GATE, 0); sm.setParam(P_MODE, 64);
    CHECK(sm.segForNote(0) == 0 && sm.unitForNote(0) == 0, "syllable key 0 -> unit 0, first half");
    CHECK(sm.segForNote(1) == 1 && sm.unitForNote(1) == 0, "syllable key 1 -> unit 0, second half");
    CHECK(sm.segForNote(2) == 2 && sm.unitForNote(2) == 1, "syllable key 2 -> unit 1");
    CHECK(sm.pageCount() == FURBY_SEG_BANKS && FURBY_SEG_BANKS == 2, "syllable pages (%d)", sm.pageCount());
    sm.noteOn(0, 100); run(secs(3.0)); CHECK(sm.activeCount() == 1, "a 4 s syllable still plays after 3 s");
    run(secs(1.2)); sm.service(); CHECK(sm.activeCount() == 0, "...and has ended after 4.2 s (not 8 s, the whole unit)");
    sm.noteOn(1, 100); sm.noteOn(2, 100); CHECK(sm.countedVoices() == 2, "two syllables at once");
    char nm[24]; sm.soundLabel(nm, sizeof nm); CHECK(!strcmp(nm, "T001"), "label of a one-syllable unit (%s)", nm);
    sm.panic(); run(secs(0.2));
    fresh(); sm.setParam(P_GATE, 0); sm.setParam(P_MODE, 64); sm.noteOn(1, 100); sm.soundLabel(nm, sizeof nm); CHECK(!strcmp(nm, "T000.2"), "label of a syllable of a split unit (%s)", nm);
    sm.panic(); run(secs(0.2));

    // sounds mode keeps the whole unit
    fresh(); sm.setParam(P_GATE, 0); sm.noteOn(0, 100); run(secs(5.0)); CHECK(sm.activeCount() == 1, "sounds mode: the whole 8 s unit plays");
    sm.panic(); run(secs(0.2));

    // choir: every key plays the chosen quote
    fresh(); sm.setParam(P_MODE, 127); sm.setParam(P_MONO, 64);
    CHECK(sm.quoteUnit() == quoteInPage(64), "quote unit = page 0 + MONO knob");
    CHECK(sm.unitForNote(5) == sm.quoteUnit() && sm.unitForNote(100) == sm.quoteUnit(), "every key plays the same quote");
    sm.setParam(P_BANK, 127); CHECK(sm.quoteUnit() <= FURBY_N_UNITS - 1, "quote unit stays inside the ROM (%d)", sm.quoteUnit());
    sm.setParam(P_BANK, 0); sm.setParam(P_MONO, 0); sm.noteOn(60, 100); sm.noteOn(64, 100); sm.noteOn(67, 100);
    CHECK(sm.countedVoices() == 3, "a chord of three keys = three voices");
    run(secs(0.3)); sm.noteOff(60); sm.noteOff(64); sm.noteOff(67); run(secs(releaseSeconds(30) + 0.3));
    sm.service(); CHECK(sm.activeCount() == 0, "chord released");
    printf("  ok\n");
}

static void test_bender() {
    SECTION("circuit bender: BNDR knob widens the wheel and makes the voices glitch");
    fresh(); sm.pitchBend(8191);
    CHECK(fabsf(sm.ep.bend - 2.0f) < 0.01f && sm.ep.glitch == 0.0f, "BNDR 0: the wheel bends +-2 st and never glitches (%f, %f)", sm.ep.bend, sm.ep.glitch);
    sm.setParam(P_BEND, 127); CHECK(fabsf(sm.ep.bend - 24.0f) < 0.01f && fabsf(sm.ep.glitch - 1.0f) < 1e-3f, "BNDR 127, wheel up: +24 st, glitch 1 (%f, %f)", sm.ep.bend, sm.ep.glitch);
    sm.pitchBend(-8192); CHECK(fabsf(sm.ep.bend + 24.0f) < 0.01f && fabsf(sm.ep.glitch - 1.0f) < 1e-3f, "wheel down: -24 st, glitch 1");
    sm.pitchBend(0); CHECK(sm.ep.bend == 0.0f && sm.ep.glitch == 0.0f, "wheel centred: no bend, no glitch");
    sm.setParam(P_BEND, 64); sm.pitchBend(4096); CHECK(fabsf(sm.ep.glitch - 0.252f) < 0.01f, "half knob x half wheel = 0.25 (%f)", sm.ep.glitch);
    // a glitching voice stays finite and inside the limiter, and does not hang the pool
    fresh(); sm.setParam(P_GATE, 0); sm.setParam(P_BEND, 127); sm.pitchBend(8191);
    for (int k = 0; k < 6; k++) sm.noteOn(40 + 7 * k, 110);
    Stats st = run(secs(6.0)); CHECK(st.peak < 32000.0 && st.peak > 100.0, "glitching chord: peak %.0f", st.peak);
    sm.panic(); run(secs(0.3)); CHECK(sm.activeCount() == 0, "panic works while glitching");
    printf("  ok\n");
}

static void test_basic() {
    SECTION("one note: attack, hold, release, voice returned to the pool");
    fresh(); sm.setParam(P_ATTACK, 127); sm.setParam(P_RELEASE, 60); sm.setParam(P_ENS_MIX, 0);
    sm.noteOn(60, 100);
    CHECK(sm.activeCount() == 1 && invariants("on"), "one voice");
    Stats early = run(secs(0.05)); run(secs(0.15)); Stats later = run(secs(0.2)); run(secs(2.0)); Stats hold = run(secs(0.2));
    printf("  rms 0-50 ms %.0f | 0.2-0.4 s %.0f | held %.0f\n", early.rms(), later.rms(), hold.rms());
    CHECK(early.rms() < 0.15 * hold.rms(), "slow attack: first 50 ms is quiet");
    CHECK(later.rms() < 0.8 * hold.rms(), "still rising at 0.3 s with a 0.4 s attack... then full");
    int v = -1; for (int i = 0; i < FURBY_POOL; i++) if (sm._voices[i].live) v = i;
    CHECK(sm._voices[v].st == FurbyVoice::HOLD && sm._voices[v].level == 1.0f, "holds at full level (no decay)");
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
        sm.noteOn(n, 100); CHECK(sm._map[n] != FurbyManager::NONE, "note %d must start at once", n); CHECK(invariants("burst"), "inv"); run(100);
    }
    run(secs(0.1));
    CHECK(sm.activeCount() == MAX_ACTIVE_VOICES, "settles to the cap (%u)", sm.activeCount());
    for (int n = 30; n < 30 + 8; n++) CHECK(sm._map[n] == FurbyManager::NONE, "oldest %d stolen", n);
    for (int n = 38; n < 30 + N; n++) CHECK(sm._map[n] != FurbyManager::NONE, "newest %d held", n);
    g_delay_us_hook = nullptr; printf("  ok: %d notes pressed, the newest %d kept\n", N, MAX_ACTIVE_VOICES);
}

static void test_prefers_released() {
    SECTION("stealing prefers key-up voices (tails) and keeps held keys");
    fresh(); g_delay_us_hook = delayHook; sm.setParam(P_RELEASE, 110);
    for (int n = 40; n < 40 + MAX_ACTIVE_VOICES; n++) { sm.noteOn(n, 100); run(40); }
    run(secs(0.2));
    for (int n = 40; n < 48; n++) sm.noteOff(n);
    run(secs(0.01));
    CHECK(sm.countedVoices() == MAX_ACTIVE_VOICES, "held + tails = cap");
    for (int n = 90; n < 98; n++) { sm.noteOn(n, 100); run(20); CHECK(invariants("steal"), "inv"); }
    for (int n = 48; n < 40 + MAX_ACTIVE_VOICES; n++) CHECK(sm._map[n] != FurbyManager::NONE, "held key %d survives", n);
    for (int n = 90; n < 98; n++) CHECK(sm._map[n] != FurbyManager::NONE, "new key %d plays", n);
    g_delay_us_hook = nullptr; printf("  ok\n");
}

static void test_pool_exhaustion() {
    SECTION("burst larger than the spare slots: waits for a fading voice, never drops the note");
    fresh(); g_delay_us_hook = delayHook;
    for (int n = 40; n < 40 + MAX_ACTIVE_VOICES; n++) { sm.noteOn(n, 100); run(40); }
    run(secs(0.1));
    const int spare = FURBY_POOL - MAX_ACTIVE_VOICES; uint64_t t0 = g_mock_us;
    for (int n = 100; n < 100 + spare + 1; n++) { sm.noteOn(n, 100); CHECK(sm._map[n] != FurbyManager::NONE, "burst note %d dropped", n); CHECK(invariants("burst"), "inv"); }
    printf("  %d simultaneous steals with %d spare slots: core 0 waited %.2f ms\n", spare + 1, spare, (g_mock_us - t0) / 1000.0);
    CHECK(g_mock_us - t0 < 12000, "wait stays bounded");
    run(secs(0.1)); g_delay_us_hook = nullptr;
}

static void test_pedal() {
    SECTION("sustain pedal");
    fresh(); sm.setParam(P_RELEASE, 40);
    sm.setPedal(true); sm.noteOn(60, 100); sm.noteOn(64, 100); run(secs(0.3));
    sm.noteOff(60); sm.noteOff(64);
    CHECK(sm._map[60] == FurbyManager::NONE && heldCount() == 0 && sustCount() == 2, "keys up, both voices sustained (held %d, sust %d)", heldCount(), sustCount());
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
    for (int n = 80; n < 80 + H; n++) CHECK(sm._map[n] != FurbyManager::NONE, "held key %d survives", n);
    CHECK(sustCount() == H - H / 2, "%d of the %d sustained voices were stolen (%d left)", H / 2, H, sustCount());
    sm.allNotesOff(); run(secs(0.1)); CHECK(sustCount() == 0 && heldCount() == 0, "allNotesOff releases sustained voices too");
    sm.setPedal(false); run(secs(7)); CHECK(sm.activeCount() == 0, "everything ends (live=%u)", sm.activeCount());
    g_delay_us_hook = nullptr; printf("  ok\n");
}

static void test_same_note() {
    SECTION("same note repeatedly / duplicates / stale note-offs");
    fresh(); g_delay_us_hook = delayHook; sm.setParam(P_RELEASE, 30); std::mt19937 rng(1);
    for (int i = 0; i < 3000; i++) {
        sm.noteOn(60, 100); CHECK(sm._map[60] != FurbyManager::NONE, "on"); run(rng() % 400);
        sm.noteOff(60);     CHECK(sm._map[60] == FurbyManager::NONE, "off"); run(rng() % 400);
        if (!invariants("repeat")) break;
    }
    run(secs(3)); CHECK(sm.activeCount() == 0, "no stuck voices after 3000 retriggers (live=%u)", sm.activeCount());
    sm.noteOn(64, 100); sm.noteOn(64, 100); run(secs(0.05)); CHECK(heldCount() == 1, "duplicate note-on keeps one held voice");
    sm.noteOff(64); run(secs(3)); CHECK(sm.activeCount() == 0, "released");
    fresh(); for (int n = 0; n < MAX_ACTIVE_VOICES + 1; n++) { sm.noteOn(n, 100); run(40); }
    run(secs(0.1)); const int before = heldCount(); sm.noteOff(0); CHECK(before == heldCount(), "stale note-off for a stolen note changes nothing");
    g_delay_us_hook = nullptr; printf("  ok\n");
}

// ---- measuring the output -------------------------------------------------------------------------------
static std::vector<float> renderMono(int n) { std::vector<float> o(n); for (int i = 0; i < n; i++) { int16_t l, r; sm.tick(l, r); o[i] = l; } return o; }
// fundamental by autocorrelation (parabolic peak), searching lo..hi Hz
static double f0Of(const std::vector<float>& x, double lo, double hi) {
    const int n = (int)x.size(), a = (int)(SAMPLE_RATE / hi), b = (int)(SAMPLE_RATE / lo); double best = -1; int bl = a;
    std::vector<double> r(b + 2, 0.0);
    for (int l = a - 1; l <= b + 1; l++) { double s = 0; for (int i = 0; i + l < n; i++) s += (double)x[i] * x[i + l]; r[l] = s; }
    for (int l = a; l <= b; l++) if (r[l] > best) { best = r[l]; bl = l; }
    const double y0 = r[bl - 1], y1 = r[bl], y2 = r[bl + 1], d = (y0 - 2 * y1 + y2);
    return SAMPLE_RATE / (bl + (d != 0 ? 0.5 * (y0 - y2) / d : 0.0));
}
static void quiet() { sm.setParam(P_ENS_MIX, 0); sm.setParam(P_JITTER, 0); sm.setParam(P_VIB_DEPTH, 0); sm.setParam(P_ATTACK, 0); sm.setParam(P_BREATH, 0); sm.setParam(P_BUZZ, 127); }

static void test_modulation() {
    SECTION("pitch: PITCH knob, FLAT/MONO, pitch bend and vibrato move the fundamental");
    fresh(); quiet(); sm.setParam(P_FLAT, 0); sm.noteOn(10, 127); run(secs(0.3));
    const double f0 = f0Of(renderMono(secs(0.25)), 120, 400);
    printf("  stored pitch 200 Hz -> measured %.2f Hz\n", f0); CHECK(fabs(f0 / 200.0 - 1.0) < 0.012, "as recorded: 200 Hz (%.2f)", f0);
    sm.setParam(P_PITCH, 64 + 32); run(secs(0.1)); const double fu = f0Of(renderMono(secs(0.25)), 120, 800);   // +12.19 st
    printf("  PITCH +%.2f st: %.2f Hz (expect %.2f)\n", pitchSemitones(96), fu, 200.0 * pow(2.0, pitchSemitones(96) / 12.0));
    CHECK(fabs(fu / (200.0 * pow(2.0, pitchSemitones(96) / 12.0)) - 1.0) < 0.012, "PITCH follows in semitones");
    sm.setParam(P_PITCH, 64); sm.setParam(P_FLAT, 127); sm.setParam(P_MONO, 90); run(secs(0.1));
    const double fm = f0Of(renderMono(secs(0.25)), 120, 400);
    printf("  FLAT 127, MONO %.1f Hz: %.2f Hz\n", monoHz(90), fm); CHECK(fabs(fm / monoHz(90) - 1.0) < 0.012, "flattened to the monotone pitch");
    sm.setParam(P_FLAT, 64); run(secs(0.1)); const double fh = f0Of(renderMono(secs(0.25)), 120, 400);
    const double expect = 50.0 * pow(2.0, (1 - 64 / 127.0) * log2(200.0 / 50.0) + (64 / 127.0) * log2(monoHz(90) / 50.0));
    printf("  FLAT 64: %.2f Hz (expect %.2f, halfway in octaves)\n", fh, expect); CHECK(fabs(fh / expect - 1.0) < 0.012, "FLAT blends in the log domain");
    sm.setParam(P_FLAT, 0); sm.pitchBend(8191); run(secs(0.1)); const double fb = f0Of(renderMono(secs(0.25)), 120, 400);
    printf("  bend +2 st: %.2f Hz (expect %.2f)\n", fb, 200 * pow(2.0, 2.0 * 8191 / 8192 / 12)); CHECK(fabs(fb / (200 * pow(2.0, 2.0 * 8191 / 8192 / 12)) - 1.0) < 0.012, "pitch follows the bend");
    sm.pitchBend(-8192); run(secs(0.1)); const double fd = f0Of(renderMono(secs(0.25)), 120, 400); CHECK(fabs(fd / (200 * pow(2.0, -2.0 / 12)) - 1.0) < 0.012, "bend -2 st (%.2f)", fd);
    sm.pitchBend(0); sm.setParam(P_VIB_DEPTH, 127); sm.setParam(P_VIB_RATE, 90); run(CONTROL_DIV * 2);
    float mn = 9, mx = -9; for (int i = 0; i < secs(1.0); i++) { int16_t l, r; sm.tick(l, r); mn = fminf(mn, sm.modSemis()); mx = fmaxf(mx, sm.modSemis()); }
    printf("  vibrato swings %.3f .. %.3f st (expect +-%.2f)\n", mn, mx, VIB_MAX_SEMITONES);
    CHECK(mx > 0.99f * VIB_MAX_SEMITONES && mn < -0.99f * VIB_MAX_SEMITONES && mx < 1.001f * VIB_MAX_SEMITONES, "vibrato swings +-%.2f semitones", VIB_MAX_SEMITONES);
    sm.panic(); run(secs(0.2));
}

static void test_playback() {
    SECTION("playback: one-shot / gated, end of sound, speed, formant shift, retrigger");
    // 1. one-shot: key-up changes nothing, the sound plays to its end (0.2 s unit) and the slot is returned
    fresh(); sm.setParam(P_GATE, 0); sm.setParam(P_ATTACK, 0); sm.setParam(P_ENS_MIX, 0);
    sm.noteOn(125, 100); run(secs(0.05)); CHECK(sm.activeCount() == 1, "unit starts");
    run(secs(0.12)); CHECK(sm.activeCount() == 1, "still playing at 0.17 s");
    run(secs(0.15)); CHECK(sm.activeCount() == 0, "the 0.2 s sound ended by itself (live=%u)", sm.activeCount());
    sm.service(); CHECK(invariants("ended with key down") && sm._map[125] == FurbyManager::NONE, "key still down, but the bookkeeping let go of the voice");
    CHECK(run(secs(0.1)).peak == 0, "silent after the end");
    // one-shot ignores key-up on a long unit
    sm.noteOn(10, 100); run(secs(0.2)); sm.noteOff(10); run(secs(1.0)); CHECK(sm.activeCount() == 1, "one-shot: key-up does not stop the sound");
    sm.panic(); run(secs(0.1));
    // 2. gated: key-up releases with REL
    fresh(); sm.setParam(P_RELEASE, 30); sm.noteOn(10, 100); run(secs(0.3)); sm.noteOff(10); run(secs(releaseSeconds(30) + 0.2));
    CHECK(sm.activeCount() == 0, "gated: key-up releases the sound");
    // 3. speed: the same 0.2 s unit takes half the time at 2x
    auto lifetime = [&](int speedKnob) {
        fresh(); sm.setParam(P_GATE, 0); sm.setParam(P_ATTACK, 0); sm.setParam(P_SPEED, speedKnob); sm.noteOn(125, 100);
        int n = 0; while (sm.activeCount() > 0 && n < secs(2)) { run(100); n += 100; } return n / (double)SAMPLE_RATE; };
    const double t1 = lifetime(64), t2 = lifetime(127), th = lifetime(0);
    printf("  0.2 s unit plays for %.3f s at 1x, %.3f s at ~2x, %.3f s at 0.5x\n", t1, t2, th);
    CHECK(t1 > 0.19 && t1 < 0.25, "1x: about 0.2 s (+ the 8 ms end fade) (%.3f)", t1);
    CHECK(fabs(t2 / t1 - 1.0 / speedFactor(127)) < 0.12, "speed 127 plays in 1/%.2f of the time (%.3f)", speedFactor(127), t2 / t1);
    CHECK(th > 1.8 * t1, "speed 0 takes about twice as long (%.3f)", th);
    // 4. SPEED does not change the pitch (the frame position runs, the excitation does not care)
    fresh(); quiet(); sm.setParam(P_SPEED, 127); sm.noteOn(10, 127); run(secs(0.3)); const double fs = f0Of(renderMono(secs(0.25)), 120, 400);
    CHECK(fabs(fs / 200.0 - 1.0) < 0.012, "speed 2x leaves the pitch alone (%.2f Hz)", fs);
    // 5. retrigger starts the sound from its beginning (new voice, old one fades fast)
    fresh(); sm.setParam(P_GATE, 0); sm.noteOn(125, 100); run(secs(0.15)); sm.noteOn(125, 100); run(secs(0.12)); CHECK(sm.activeCount() >= 1, "retrigger restarts the 0.2 s sound");
    run(secs(0.3)); CHECK(sm.activeCount() == 0 && invariants("retrig"), "and it still ends");
    // 6. unit end fade is click-free: the largest sample step in the last 20 ms is not larger than in the middle
    fresh(); sm.setParam(P_GATE, 0); sm.setParam(P_ATTACK, 0); sm.setParam(P_ENS_MIX, 0); sm.noteOn(125, 127);
    auto o = renderMono(secs(0.4)); double midStep = 0, endStep = 0; int last = 0; for (int i = 0; i < (int)o.size(); i++) if (fabsf(o[i]) > 0.5f) last = i;
    for (int i = secs(0.05); i < secs(0.15); i++) midStep = fmax(midStep, fabs(o[i + 1] - o[i]));
    for (int i = last - secs(0.01); i < last; i++) endStep = fmax(endStep, fabs(o[i + 1] - o[i]));
    printf("  largest sample step: middle %.0f, last 10 ms %.0f\n", midStep, endStep); CHECK(endStep <= midStep * 1.05, "no click at the end of a sound");
    printf("  ok\n");
}

static void test_source() {
    SECTION("excitation: buzz, breath, velocity, level headroom");
    auto rmsOf = [&](int n) { return run(n).rms(); };
    fresh(); quiet(); sm.setParam(P_BUZZ, 127); sm.noteOn(10, 127); run(secs(0.3)); const double full = rmsOf(secs(0.4));
    sm.setParam(P_BUZZ, 0); run(secs(0.1)); const double nobuzz = rmsOf(secs(0.4));
    sm.setParam(P_BREATH, 127); run(secs(0.1)); const double wh = rmsOf(secs(0.4));
    printf("  rms: buzz+voiced %.0f | buzz 0 %.0f | buzz 0 + breath 127 %.0f\n", full, nobuzz, wh);
    CHECK(full > 500, "audible (%.0f)", full); CHECK(nobuzz < 0.3 * full, "buzz 0 removes the pulse train (%.0f vs %.0f)", nobuzz, full);
    CHECK(wh > 3.0 * nobuzz, "breath adds noise through the same filter (%.0f vs %.0f)", wh, nobuzz);
    // velocity: soft is quieter, never silent
    fresh(); quiet(); sm.noteOn(10, 127); run(secs(0.3)); const double vh = rmsOf(secs(0.3));
    fresh(); quiet(); sm.noteOn(10, 1);   run(secs(0.3)); const double vl = rmsOf(secs(0.3));
    printf("  velocity 127 vs 1: %.0f vs %.0f (%.1f dB)\n", vh, vl, 20 * log10(vl / vh)); CHECK(vl > 0.3 * vh && vl < 0.7 * vh, "velocity scales the level between about -10 and -3 dB");
    // level: a ROM unit is normalised to 0.2 rms; one voice at full volume lands around OUT_GAIN * 0.2 of full scale
    const double want = 0.2 * OUT_GAIN * 32767.0; printf("  one voice at vol 127: rms %.0f (ROM level %.0f)\n", vh, want);
    CHECK(vh > 0.4 * want && vh < 1.3 * want, "single-voice level follows the ROM level and OUT_GAIN");
    // headroom: MAX_ACTIVE_VOICES at once stay below the soft limiter's knee mostly
    fresh(); quiet(); for (int n = 0; n < MAX_ACTIVE_VOICES; n++) sm.noteOn(10 + n, 127); run(secs(0.3)); Stats ch = run(secs(0.5));
    printf("  %d voices: peak %.0f rms %.0f (full scale 32767)\n", MAX_ACTIVE_VOICES, ch.peak, ch.rms()); CHECK(ch.peak <= 32767.0, "limiter holds");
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
        if (r < 300)      { int n = 24 + rng() % 90; const int cb = sm.countedVoices(); const bool hasSound = sm.unitForNote(n) >= 0; sm.noteOn(n, 1 + rng() % 127); down.insert(n); if (cb >= MAX_ACTIVE_VOICES) steals++; CHECK(!hasSound || sm._map[n] != FurbyManager::NONE, "note %d not started", n); }   // (a syllable page can be shorter than 128 keys)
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
    sm.setPedal(false); sm.pitchBend(0); sm.setParam(P_SPEED, 127); sm.allNotesOff(); down.clear(); run(secs(10));   // (wheel centred and speed 2x: one-shot 8 s sounds at 0.5x speed would still be playing)
    CHECK(sm.activeCount() == 0, "all voices returned (live=%u)", sm.activeCount()); CHECK(invariants("end"), "final invariants");
    printf("  250000 events, %ld steals, max live voices %ld (pool %d)\n", steals, maxLive, FURBY_POOL);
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
        for (int n = 0; n < 128; n++) { uint8_t v = sm._map[n]; if (v != FurbyManager::NONE && (v >= FURBY_POOL || sm._note[v] != n || !sm._held[v])) inv_ok = false; }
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
    test_softsat_bound(); test_params(); test_playback(); test_modes(); test_bender(); test_source(); test_basic(); test_cap(); test_prefers_released(); test_pool_exhaustion(); test_pedal(); test_same_note(); test_modulation(); test_extremes();
    if (!quick) test_torture();
    test_threads(false, quick ? 1.0 : 3.0); test_threads(true, quick ? 1.0 : 4.0);
    printf("\nENGINE TESTS: %s (%d failures)\n", fails ? "FAIL" : "PASS", fails);
    return fails ? 1 : 0;
}
