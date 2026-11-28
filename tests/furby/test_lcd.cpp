// LCD tests for the furby: emulate the ST7789 behind SPI1 and check what the panel would actually show.
#include <Arduino.h>
#include <SPI.h>
#include <vector>
#include <cstdint>
#include "furby_manager.h"
volatile uint8_t g_cpu_load_pct = 0;
FurbyManager machine;
#include "lcd.cpp"            // include the real implementation to reach FB / _sel / _pending

static int fails = 0;
#define CHECK(cond, ...) do { if (!(cond)) { fails++; printf("  FAIL (line %d): %s   ", __LINE__, #cond); printf(__VA_ARGS__); printf("\n"); } } while (0)

// ---------------- ST7789 emulator ------------------------------------------------
static uint16_t scr[LCD_W * LCD_H];
static int  dcv = 1, csv = 1, cmdc = -1, pn = 0;
static uint8_t pb[4];
static int  cx0, cx1, ry0, ry1, wx, wy, half = 0; static uint8_t hib = 0;
static long pixelsWritten = 0, outOfWindow = 0;
static void pinHook(int p, int v) { if (p == LCD_DC) dcv = v; if (p == LCD_CS) csv = v; }
static void spiHook(const uint8_t* d, size_t n) {
    if (csv) return;
    for (size_t i = 0; i < n; i++) {
        const uint8_t b = d[i];
        if (!dcv) { cmdc = b; pn = 0; if (b == 0x2C) { wx = cx0; wy = ry0; half = 0; } continue; }
        if (cmdc == 0x2A || cmdc == 0x2B) {
            pb[pn++] = b;
            if (pn == 4) {
                int a = ((pb[0] << 8) | pb[1]), c = ((pb[2] << 8) | pb[3]);
                if (cmdc == 0x2A) { cx0 = a - 40; cx1 = c - 40; } else { ry0 = a - 53; ry1 = c - 53; }
                pn = 0;
            }
        } else if (cmdc == 0x2C) {
            if (!half) { hib = b; half = 1; }
            else {
                half = 0;
                if (wx >= 0 && wx < LCD_W && wy >= 0 && wy < LCD_H && wx <= cx1 && wy <= ry1) { scr[wy * LCD_W + wx] = (uint16_t)((hib << 8) | b); pixelsWritten++; }
                else outOfWindow++;
                if (++wx > cx1) { wx = cx0; wy++; }
            }
        }
    }
}
static void emuInit() { g_pin_hook = pinHook; SPI1.hook = spiHook; memset(scr, 0, sizeof scr); }




static int diffPixels() { int d = 0; for (int i = 0; i < LCD_W * LCD_H; i++) if (scr[i] != FB[i]) d++; return d; }
static void idle(uint32_t ms) { g_mock_us += (uint64_t)ms * 1000; }
static int settle() {
    int calls = 0;
    for (int k = 0; k < 400; k++) { idle(25); ui_flush(machine); calls++; if (!_pending && k > 0) { idle(25); ui_flush(machine); if (!_pending) break; } }
    return calls;
}
static void press(int pin, bool down) { g_pin[pin] = down ? 0 : 1; }
static void releaseAll() { for (int p : {BTN_UP, BTN_DOWN, BTN_LEFT, BTN_RIGHT, BTN_PRESS, BTN_A, BTN_B}) g_pin[p] = 1; }
static void tap(int pin) { press(pin, true); idle(10); ui_handle_buttons(machine); press(pin, false); idle(10); ui_handle_buttons(machine); }

int main() {
    Wavetable::init(); releaseAll(); emuInit();
    machine.init();

    printf("== first paint ==\n");
    lcd_begin();
    SPI1.calls = SPI1.bytes = 0; pixelsWritten = 0;
    ui_flush(machine);
    printf("  first paint: %llu SPI calls, %llu bytes, %ld pixels\n", (unsigned long long)SPI1.calls, (unsigned long long)SPI1.bytes, pixelsWritten);
    CHECK(diffPixels() == 0, "panel differs from framebuffer after first paint (%d px)", diffPixels());
    CHECK(outOfWindow == 0, "pixels sent outside the address window: %ld", outOfWindow);

    printf("\n== one knob changes ==\n");
    machine.setParam(P_BREATH, 90); settle();                  // first edit also renames the patch -> top bar redraw
    SPI1.calls = SPI1.bytes = 0; machine.setParam(P_BREATH, 100); int calls = settle();
    printf("  BREATH knob: %llu SPI calls, %llu bytes over %d loop passes (old design: ~64,800 SPI calls)\n", (unsigned long long)SPI1.calls, (unsigned long long)SPI1.bytes, calls);
    CHECK(SPI1.bytes < 6000 && SPI1.calls < 40, "single knob should be a small bulk transfer");
    CHECK(diffPixels() == 0, "panel == framebuffer after knob change");

    printf("\n== idle: no traffic ==\n");
    SPI1.calls = SPI1.bytes = 0; for (int i = 0; i < 200; i++) { idle(1); ui_flush(machine); }
    CHECK(SPI1.bytes == 0, "idle panel must not transmit (%llu bytes)", (unsigned long long)SPI1.bytes);

    printf("\n== worst single flush call ==\n");
    { uint64_t worst = 0; machine.loadPatch(2); ui_mark_all_dirty();
      for (int k = 0; k < 400; k++) { idle(25); SPI1.bytes = 0; ui_flush(machine); if (SPI1.bytes > worst) worst = SPI1.bytes; }
      printf("  largest rectangle per ui_flush() call: %llu bytes = %.2f ms at 7.5 MB/s\n", (unsigned long long)worst, worst / 7500.0);
      CHECK(worst <= 8700, "no call may send more than the top bar / status block"); }
    CHECK(diffPixels() == 0, "panel == framebuffer after patch change");

    printf("\n== random state changes: panel must always equal framebuffer ==\n");
    srand(5); int bad = 0;
    for (int it = 0; it < 400; it++) {
        const int r = rand() % 6;
        if (r == 0) machine.setParam(rand() % N_PARAMS, rand() % 128);
        else if (r == 1) machine.pitchBend((int16_t)(rand() % 16384 - 8192));
        else if (r == 2) machine.setPedal(!machine.sustainActive());
        else if (r == 3) machine.noteOn(30 + rand() % 60, 100);
        else if (r == 4) machine.noteOff(30 + rand() % 60);
        else ui_midi_activity();
        if (rand() % 3 == 0) _sel = rand() % N_KNOBS;
        for (int k = 0; k < (rand() % 5); k++) { idle(rand() % 40); ui_flush(machine); }
        if (rand() % 4 == 0) { settle(); if (diffPixels()) { bad++; printf("   mismatch %d px at iteration %d\n", diffPixels(), it); } }
        for (int i = 0; i < 300; i++) { int16_t l, rr; machine.tick(l, rr); }
    }
    CHECK(bad == 0, "%d inconsistencies between panel and framebuffer", bad);
    machine.setPedal(false); machine.panic(); for (int i = 0; i < 6000; i++) { int16_t l, rr; machine.tick(l, rr); }

    printf("\n== MIDI dot / CPU square ==\n");
    machine.loadPatch(0); settle(); ui_midi_activity(); idle(30); ui_flush(machine); settle();
    const uint16_t onPix = scr[5 * LCD_W + 231]; idle(300); settle(); const uint16_t offPix = scr[5 * LCD_W + 231];
    CHECK(onPix == C_GREEN && offPix == C_GREENDIM, "MIDI dot must dim by itself (0x%04X -> 0x%04X)", onPix, offPix);
    for (int cpu : {10, 60, 90}) { g_cpu_load_pct = cpu; idle(30); ui_flush(machine); settle(); }
    CHECK(scr[7 * LCD_W + 220] == C_RED, "90%% -> red"); g_cpu_load_pct = 60; settle(); CHECK(scr[7 * LCD_W + 220] == C_ORANGE, "60%% -> orange"); g_cpu_load_pct = 5; settle(); CHECK(scr[7 * LCD_W + 220] == C_GREEN, "5%% -> green");

    printf("\n== value text ==\n");
    { char b[16]; machine.setParam(P_ATTACK, 0); valueText(machine, P_ATTACK, b, sizeof b); CHECK(!strcmp(b, "2ms"), "attack 0 -> %s", b);
      machine.setParam(P_RELEASE, 127); valueText(machine, P_RELEASE, b, sizeof b); CHECK(!strcmp(b, "6.0s"), "release 127 -> %s", b);
      machine.setParam(P_ENS_RATE, 0); valueText(machine, P_ENS_RATE, b, sizeof b); CHECK(!strcmp(b, "0.15Hz"), "ens rate 0 -> %s", b);
      machine.setParam(P_BRIGHT, 77); valueText(machine, P_BRIGHT, b, sizeof b); CHECK(!strcmp(b, "77"), "plain value -> %s", b);
      machine.setParam(P_PITCH, 64); valueText(machine, P_PITCH, b, sizeof b); CHECK(!strcmp(b, "+0.0st"), "pitch 64 -> %s", b);
      machine.setParam(P_PITCH, 127); valueText(machine, P_PITCH, b, sizeof b); CHECK(!strcmp(b, "+24.0st"), "pitch 127 -> %s", b);
      machine.setParam(P_FORM, 0); valueText(machine, P_FORM, b, sizeof b); CHECK(!strcmp(b, "-12.2st"), "formant 0 -> %s", b);
      machine.setParam(P_MONO, 0); valueText(machine, P_MONO, b, sizeof b); CHECK(!strcmp(b, "80Hz"), "mono 0 -> %s", b);
      machine.setParam(P_SPEED, 64); valueText(machine, P_SPEED, b, sizeof b); CHECK(!strcmp(b, "1.00x"), "speed 64 -> %s", b);
      machine.setParam(P_GATE, 0); valueText(machine, P_GATE, b, sizeof b); CHECK(!strcmp(b, "one-shot"), "gate 0 -> %s", b);
      machine.setParam(P_GATE, 127); valueText(machine, P_GATE, b, sizeof b); CHECK(!strcmp(b, "gated"), "gate 127 -> %s", b);
      machine.setParam(P_FLAT, 127); valueText(machine, P_FLAT, b, sizeof b); CHECK(!strcmp(b, "100%"), "flat 127 -> %s", b);
      machine.setParam(P_BANK, 0); valueText(machine, P_BANK, b, sizeof b); CHECK(!strcmp(b, "1/1"), "bank 0 -> %s (test ROM has one bank)", b);
      printf("  ok\n"); }

    printf("\n== status block: voice pips and the unit name / sustain colour ==\n");
    machine.loadPatch(0); machine.panic(); for (int i = 0; i < 6000; i++) { int16_t l, rr; machine.tick(l, rr); } settle();
    const int px0 = cellX(STAT_COL) + 3 + 1, py0 = cellY(2) + 3 + 2;
    CHECK(scr[py0 * LCD_W + px0] == C_KBKG, "pip 0 dark with no notes");
    for (int n = 40; n < 40 + 8; n++) { machine.noteOn(n, 100); for (int i = 0; i < 40; i++) { int16_t l, rr; machine.tick(l, rr); } }
    settle(); CHECK(scr[py0 * LCD_W + px0] == C_GREEN, "pip 0 green with notes");
    CHECK(scr[py0 * LCD_W + px0 + 4 * 7] == C_GREEN, "pip 7 lit with 8 notes");
    CHECK(scr[py0 * LCD_W + px0 + 4 * 8] == C_KBKG, "pip 8 still dark");
    for (int n = 60; n < 60 + 12; n++) { machine.noteOn(n, 100); for (int i = 0; i < 400; i++) { int16_t l, rr; machine.tick(l, rr); } }
    settle(); CHECK(machine.countedVoices() == MAX_ACTIVE_VOICES && scr[py0 * LCD_W + px0] == C_RED, "at the cap the pips turn red");
    const int sx = cellX(STAT_COL) + 3, sy = cellY(2) + 26; bool lit = false; for (int dy = 0; dy < 7; dy++) for (int dx = 0; dx < 42; dx++) if (scr[(sy + dy) * LCD_W + sx + dx] == C_AMBER) lit = true;
    CHECK(!lit, "unit name not amber without pedal"); machine.setPedal(true); settle();
    lit = false; for (int dy = 0; dy < 7; dy++) for (int dx = 0; dx < 42; dx++) if (scr[(sy + dy) * LCD_W + sx + dx] == C_AMBER) lit = true; CHECK(lit, "unit name amber with the pedal");
    machine.setPedal(false); machine.panic(); for (int i = 0; i < 6000; i++) { int16_t l, rr; machine.tick(l, rr); }

    printf("\n== joystick / buttons ==\n");
    machine.loadPatch(0); _sel = P_ATTACK; releaseAll(); idle(50); ui_handle_buttons(machine);
    tap(BTN_RIGHT); CHECK(_sel == P_RELEASE, "RIGHT selects the next knob (%d)", _sel);
    _sel = 0; tap(BTN_LEFT); CHECK(_sel == N_KNOBS - 1, "LEFT wraps (%d)", _sel); tap(BTN_RIGHT); CHECK(_sel == 0, "RIGHT wraps");
    _sel = P_BREATH; machine.setParam(P_BREATH, 12); const int c0 = machine.pv[P_BREATH]; tap(BTN_UP); CHECK(machine.pv[P_BREATH] == c0 + 2, "UP +2 (%d -> %d)", c0, machine.pv[P_BREATH]);
    tap(BTN_DOWN); tap(BTN_DOWN); CHECK(machine.pv[P_BREATH] == c0 - 2, "DOWN -2 x2");
    machine.setParam(P_BREATH, 0); press(BTN_UP, true); int v0 = 0, steps = 0;
    for (int ms = 0; ms < 2500; ms += 5) { idle(5); ui_handle_buttons(machine); if (machine.pv[P_BREATH] != v0) { v0 = machine.pv[P_BREATH]; steps++; } if (v0 == 127) break; }
    press(BTN_UP, false); idle(10); ui_handle_buttons(machine);
    printf("  holding UP: tone 0 -> %d in %d steps\n", machine.pv[P_BREATH], steps); CHECK(machine.pv[P_BREATH] == 127, "hold-to-repeat reaches max");
    machine.loadPatch(0); tap(BTN_PRESS); CHECK(!strcmp(machine.patchName, "Robot"), "PRESS -> next patch (%s)", machine.patchName);
    for (int i = 0; i < N_PATCHES - 1; i++) { tap(BTN_PRESS); } CHECK(!strcmp(machine.patchName, "Furby"), "patches wrap after %d", N_PATCHES);
    machine.setPedal(false);
    auto holdB = [&]() { press(BTN_B, true); idle(10); ui_handle_buttons(machine); idle(750); ui_handle_buttons(machine); press(BTN_B, false); idle(10); ui_handle_buttons(machine); };
    holdB(); CHECK(machine.sustainActive() && ui_screen() == 0, "holding B latches the sustain on (and does not change screen)"); holdB(); CHECK(!machine.sustainActive(), "holding B again: off");
    tap(BTN_B); CHECK(ui_screen() == 1, "a short B press switches to the furby screen"); tap(BTN_B); CHECK(ui_screen() == 0 && !machine.sustainActive(), "and back, sustain untouched"); settle();
    machine.noteOn(60, 100); for (int i = 0; i < 6000; i++) { int16_t l, rr; machine.tick(l, rr); } CHECK(machine.activeCount() == 1, "note playing");
    tap(BTN_A); for (int i = 0; i < 8000; i++) { int16_t l, rr; machine.tick(l, rr); } CHECK(machine.activeCount() == 0, "A = panic silences everything");
    machine.setParam(P_BREATH, 50); _sel = P_BREATH; idle(20); ui_handle_buttons(machine);
    press(BTN_UP, true); idle(1); ui_handle_buttons(machine); press(BTN_UP, false); idle(1); ui_handle_buttons(machine); press(BTN_UP, true); idle(3); ui_handle_buttons(machine); press(BTN_UP, false); idle(10); ui_handle_buttons(machine);
    CHECK(machine.pv[P_BREATH] <= 52, "3 ms contact bounce moved breath 50 -> %d (one step = 52)", machine.pv[P_BREATH]);


    printf("\n== furby screen ==\n");
    machine.loadPatch(0); machine.panic(); for (int i = 0; i < 6000; i++) { int16_t l, rr; machine.tick(l, rr); }
    ui_set_screen(1); settle();
    CHECK(ui_screen() == 1 && diffPixels() == 0, "furby screen painted, panel matches the framebuffer (%d px differ)", diffPixels());
    { int asleep = 0; for (int i = 0; i < FUR_N; i++) if (_fur[i].wake == 0.0f && _fur[i].owner < 0) asleep++;
      CHECK(asleep == FUR_N, "all %d furbies asleep with no voices", FUR_N); }
    auto run = [&](int blocks) { for (int b = 0; b < blocks; b++) { for (int i = 0; i < 1500; i++) { int16_t l, rr; machine.tick(l, rr); } machine.service(); idle(34); ui_flush(machine); } };
    auto awake = [&]() { int n = 0; for (int i = 0; i < FUR_N; i++) if (_fur[i].wake > 0.5f) n++; return n; };
    uint32_t sleepSum[FUR_N]; auto tileSum = [&](int i) { uint32_t h = 0; for (int y = 0; y < FUR_H; y++) for (int x = 0; x < FUR_W; x++) h = h * 31u + scr[((i / 4) * FUR_H + y) * LCD_W + (i % 4) * FUR_W + x]; return h; };
    for (int i = 0; i < FUR_N; i++) sleepSum[i] = tileSum(i);
    machine.setParam(P_GATE, 127); machine.setParam(P_ATTACK, 0); machine.noteOn(60, 110); run(40);
    CHECK(awake() == 1, "one voice wakes exactly one furby (%d)", awake());
    int w = -1; for (int i = 0; i < FUR_N; i++) if (_fur[i].wake > 0.5f) w = i;
    CHECK(w >= 0 && _fur[w].owner >= 0 && _fur[w].mouth >= 0.0f, "the awake furby is owned by the voice");
    settle(); CHECK(w >= 0 && tileSum(w) != sleepSum[w], "its tile looks different from when it slept");
    machine.noteOn(64, 110); machine.noteOn(67, 110); run(40);
    CHECK(awake() == 3, "three voices wake three different furbies (%d)", awake());
    { bool dup = false; for (int i = 0; i < FUR_N; i++) for (int j = i + 1; j < FUR_N; j++) if (_fur[i].owner >= 0 && _fur[i].owner == _fur[j].owner) dup = true; CHECK(!dup, "no voice owns two furbies"); }
    float mouthMax = 0; for (int k = 0; k < 20; k++) { run(1); for (int i = 0; i < FUR_N; i++) if (_fur[i].mouth > mouthMax) mouthMax = _fur[i].mouth; }
    CHECK(mouthMax > 0.05f, "mouths follow the voices (max %.2f)", mouthMax);
    machine.noteOff(60); machine.noteOff(64); machine.noteOff(67); run(200);
    CHECK(awake() == 0, "when the voices are gone the furbies fall asleep again (%d awake)", awake());
    { int noOwner = 0; for (int i = 0; i < FUR_N; i++) if (_fur[i].owner < 0) noOwner++; CHECK(noOwner == FUR_N, "no furby keeps an owner"); }
    // more voices than furbies: the pool is 12, there are 8 furbies; nobody crashes, every furby gets used
    for (int n = 0; n < 12; n++) machine.noteOn(40 + 3 * n, 100);
    run(50); CHECK(awake() == FUR_N, "12 voices on 8 furbies: all awake (%d)", awake());
    machine.panic(); run(200);
    // the wheel glitching makes the awake furbies redraw every frame
    machine.setParam(P_BEND, 127); machine.pitchBend(8191); machine.noteOn(60, 100); run(30);
    _pending = 0; SPI1.calls = 0; run(5); CHECK(SPI1.calls > 4, "a bent wheel keeps the furbies shaking (%d SPI calls in 5 frames)", (int)SPI1.calls);
    machine.pitchBend(0); machine.panic(); run(200);
    { int worstRect = 0; for (int i = 0; i < FUR_N; i++) { int x, y, ww, hh; widgetRect(i, x, y, ww, hh); if (ww * hh * 2 > worstRect) worstRect = ww * hh * 2; }
      printf("  largest furby tile: %d bytes = %.2f ms at 7.5 MB/s\n", worstRect, worstRect / 7500.0); }
    ui_set_screen(0); settle(); CHECK(diffPixels() == 0 && scr[3 * LCD_W + 3] == C_TOPBG, "back on the knob panel");

    printf("\nLCD TESTS: %s (%d failures)\n", fails ? "FAIL" : "PASS", fails);
    return fails ? 1 : 0;
}
