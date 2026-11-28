// ============================================================
//  lcd.cpp  —  single-page knob panel, Waveshare Pico-LCD-1.14 (ST7789, 240x135)
//
//  Same renderer as the analog synth: every widget remembers what it last drew and is only redrawn
//  when its own value changed; only that rectangle goes to the panel, as one bulk SPI transfer;
//  at most ONE rectangle is sent per ui_flush() call so loop() keeps polling USB/MIDI.
//
//  Layout (240 x 135):                       row 0  VOWEL VOICE SIZE BW | ATK REL VIB VIB-RATE
//    y   0..17   top bar                     row 1  BUZZ BREATH TILT SUB | ens: DEPTH RATE MIX SHIMMER
//    y  19..131  3 rows x 8 columns          row 2  TALK RATE GLIDE DETUNE | VOL | status block
//
//  Joystick LEFT/RIGHT select a knob, UP/DOWN change it (hold = repeat),
//  PRESS = next patch, A = panic (silence everything).
//  B = next screen (knob panel <-> furbies), hold B for 0.7 s = sustain on/off (latching pedal).
//
//  Screen 2 (furbies): eight furbies, asleep until a voice starts. Every new voice wakes one (the sound picks its colours,
//  belly pattern and ear shape; a low sound makes a big furby, FORM makes all of them bigger or smaller), the mouth follows the
//  voice's loudness, and when the voice ends it falls asleep again. A bent pitch wheel (BNDR) makes them shake and swap colours.
// ============================================================
#include <Arduino.h>
#include <SPI.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "config.h"
#include "lcd.h"
#include "furby_manager.h"

extern volatile uint8_t g_cpu_load_pct;     // measured by core 1 (main.cpp)

// ---- Pins (hard-wired on the Pico-LCD-1.14) ----------------
#define LCD_SCK   10
#define LCD_MOSI  11
#define LCD_CS     9
#define LCD_DC     8
#define LCD_RST   12
#define LCD_BL    13
#define BTN_UP     2
#define BTN_DOWN  18
#define BTN_LEFT  16
#define BTN_RIGHT 20
#define BTN_PRESS  3
#define BTN_A     15
#define BTN_B     17

#define LCD_W   240
#define LCD_H   135

// ---- Layout -------------------------------------------------
#define TOP_H     18
#define GRID_Y0   19
#define ROW_H     38
#define CELL_W    29
#define CELL_H    37
#define KNOB_R    12
static inline int cellX(int col) { return col * CELL_W + (col >= 4 ? 8 : 0); }   // col 7 ends at x=239
static inline int cellY(int row) { return GRID_Y0 + row * ROW_H; }
#define SEP_X     120
#define STAT_COL    6          // status block starts at the column-6 cell of row 2 (column 5 holds the BNDR knob)

// ---- Colours (RGB565) -----------------------------------------
#define C_BG       0x20C2
#define C_TOPBG    0x3101
#define C_KBKG     0x3123
#define C_KRIM     0x6B6B
#define C_SEP      0x5224
#define C_GRAY     0x9CD3
#define C_WHITE    0xF7B6
#define C_CYAN     0xE6C6
#define C_GREEN    0x9FE0
#define C_GREENDIM 0x4C00
#define C_ORANGE   0xFC60
#define C_RED      0xE0A0
#define C_AMBER    0xFD40
#define RGB565(r, g, b) ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))
#define C_FBG     RGB565(18, 20, 40)       // the night of the retirement home
// Order must match enum ParamGroup in furby_params.h
static const uint16_t GROUP_COL[7] = { 0xFD34 /*select: coral*/,  0xFFB8 /*voice: cream*/,   0x9FE0 /*envelope: lime*/,    0xFC60 /*source: orange*/,
                                       0xF3B2 /*vibrato: rose*/, 0xE6C6 /*ensemble: gold*/,  0xFE98 /*volume: peach*/ };

// ---- Framebuffer (native RGB565) + bulk-transfer staging ----------------
static uint16_t FB[LCD_W * LCD_H];
#define TXB_SIZE 4096
static uint8_t  TXB[TXB_SIZE];

static inline void fb_px(int x, int y, uint16_t c) {
    if ((unsigned)x < (unsigned)LCD_W && (unsigned)y < (unsigned)LCD_H) FB[y * LCD_W + x] = c;
}
static void fb_rect(int x, int y, int w, int h, uint16_t c) {
    for (int r = y; r < y + h && r < LCD_H; r++) {
        if (r < 0) continue;
        for (int col = x; col < x + w && col < LCD_W; col++)
            if (col >= 0) FB[r * LCD_W + col] = c;
    }
}
static void fb_disc(int cx, int cy, int r, uint16_t c) {
    for (int dy = -r; dy <= r; dy++)
        for (int dx = -r; dx <= r; dx++)
            if (dx * dx + dy * dy <= r * r) fb_px(cx + dx, cy + dy, c);
}
static void fb_circle(int cx, int cy, int r, uint16_t c) {
    int x = r, y = 0, d = 1 - r;
    while (x >= y) {
        fb_px(cx+x, cy+y, c); fb_px(cx-x, cy+y, c); fb_px(cx+x, cy-y, c); fb_px(cx-x, cy-y, c);
        fb_px(cx+y, cy+x, c); fb_px(cx-y, cy+x, c); fb_px(cx+y, cy-x, c); fb_px(cx-y, cy-x, c);
        if (d <= 0) { d += 2 * y + 3; y++; } else { d += 2 * (y - x) + 5; x--; y++; }
    }
}

// ---- 5x7 font (identical to the organ's lcd.cpp) -------------------------
static const uint8_t FONT[][5] = {
    {0x00,0x00,0x00,0x00,0x00},{0x00,0x00,0x5F,0x00,0x00},{0x00,0x07,0x00,0x07,0x00},
    {0x14,0x7F,0x14,0x7F,0x14},{0x24,0x2A,0x7F,0x2A,0x12},{0x23,0x13,0x08,0x64,0x62},
    {0x36,0x49,0x55,0x22,0x50},{0x00,0x05,0x03,0x00,0x00},{0x00,0x1C,0x22,0x41,0x00},
    {0x00,0x41,0x22,0x1C,0x00},{0x14,0x08,0x3E,0x08,0x14},{0x08,0x08,0x3E,0x08,0x08},
    {0x00,0x50,0x30,0x00,0x00},{0x08,0x08,0x08,0x08,0x08},{0x00,0x60,0x60,0x00,0x00},
    {0x20,0x10,0x08,0x04,0x02},{0x3E,0x51,0x49,0x45,0x3E},{0x00,0x42,0x7F,0x40,0x00},
    {0x42,0x61,0x51,0x49,0x46},{0x21,0x41,0x45,0x4B,0x31},{0x18,0x14,0x12,0x7F,0x10},
    {0x27,0x45,0x45,0x45,0x39},{0x3C,0x4A,0x49,0x49,0x30},{0x01,0x71,0x09,0x05,0x03},
    {0x36,0x49,0x49,0x49,0x36},{0x06,0x49,0x49,0x29,0x1E},{0x00,0x36,0x36,0x00,0x00},
    {0x00,0x56,0x36,0x00,0x00},{0x08,0x14,0x22,0x41,0x00},{0x14,0x14,0x14,0x14,0x14},
    {0x00,0x41,0x22,0x14,0x08},{0x02,0x01,0x51,0x09,0x06},{0x32,0x49,0x79,0x41,0x3E},
    {0x7E,0x11,0x11,0x11,0x7E},{0x7F,0x49,0x49,0x49,0x36},{0x3E,0x41,0x41,0x41,0x22},
    {0x7F,0x41,0x41,0x22,0x1C},{0x7F,0x49,0x49,0x49,0x41},{0x7F,0x09,0x09,0x09,0x01},
    {0x3E,0x41,0x49,0x49,0x7A},{0x7F,0x08,0x08,0x08,0x7F},{0x00,0x41,0x7F,0x41,0x00},
    {0x20,0x40,0x41,0x3F,0x01},{0x7F,0x08,0x14,0x22,0x41},{0x7F,0x40,0x40,0x40,0x40},
    {0x7F,0x02,0x0C,0x02,0x7F},{0x7F,0x04,0x08,0x10,0x7F},{0x3E,0x41,0x41,0x41,0x3E},
    {0x7F,0x09,0x09,0x09,0x06},{0x3E,0x41,0x51,0x21,0x5E},{0x7F,0x09,0x19,0x29,0x46},
    {0x46,0x49,0x49,0x49,0x31},{0x01,0x01,0x7F,0x01,0x01},{0x3F,0x40,0x40,0x40,0x3F},
    {0x1F,0x20,0x40,0x20,0x1F},{0x3F,0x40,0x38,0x40,0x3F},{0x63,0x14,0x08,0x14,0x63},
    {0x07,0x08,0x70,0x08,0x07},{0x61,0x51,0x49,0x45,0x43},{0x00,0x7F,0x41,0x41,0x00},
    {0x02,0x04,0x08,0x10,0x20},{0x00,0x41,0x41,0x7F,0x00},{0x04,0x02,0x01,0x02,0x04},
    {0x40,0x40,0x40,0x40,0x40},{0x00,0x01,0x02,0x04,0x00},{0x20,0x54,0x54,0x54,0x78},
    {0x7F,0x48,0x44,0x44,0x38},{0x38,0x44,0x44,0x44,0x20},{0x38,0x44,0x44,0x48,0x7F},
    {0x38,0x54,0x54,0x54,0x18},{0x08,0x7E,0x09,0x01,0x02},{0x0C,0x52,0x52,0x52,0x3E},
    {0x7F,0x08,0x04,0x04,0x78},{0x00,0x44,0x7D,0x40,0x00},{0x20,0x40,0x44,0x3D,0x00},
    {0x7F,0x10,0x28,0x44,0x00},{0x00,0x41,0x7F,0x40,0x00},{0x7C,0x04,0x18,0x04,0x78},
    {0x7C,0x08,0x04,0x04,0x78},{0x38,0x44,0x44,0x44,0x38},{0x7C,0x14,0x14,0x14,0x08},
    {0x08,0x14,0x14,0x18,0x7C},{0x7C,0x08,0x04,0x04,0x08},{0x48,0x54,0x54,0x54,0x20},
    {0x04,0x3F,0x44,0x40,0x20},{0x3C,0x40,0x40,0x40,0x3C},{0x1C,0x20,0x40,0x20,0x1C},
    {0x3C,0x40,0x30,0x40,0x3C},{0x44,0x28,0x10,0x28,0x44},{0x0C,0x50,0x50,0x50,0x3C},
    {0x44,0x64,0x54,0x4C,0x44},{0x00,0x08,0x36,0x41,0x00},{0x00,0x00,0x7F,0x00,0x00},
    {0x00,0x41,0x36,0x08,0x00},{0x10,0x08,0x08,0x10,0x08},
};

static void fb_char(int x, int y, char c, uint16_t fg, uint16_t bg) {
    if (c < 32 || c > 126) c = '?';
    const uint8_t* g = FONT[c - 32];
    for (int col = 0; col < 5; col++)
        for (int row = 0; row < 7; row++)
            fb_px(x + col, y + row, ((g[col] >> row) & 1) ? fg : bg);
}
static void fb_str(int x, int y, const char* s, uint16_t fg, uint16_t bg) {
    for (; *s; s++, x += 6) fb_char(x, y, *s, fg, bg);
}
static int fb_strw(const char* s) { int n = 0; while (*s++) n++; return n * 6; }

// ---- Knob arc tables (computed once; no sinf/cosf while drawing) ---------
#define ARC_N 109                          // 270 deg in 2.5 deg steps, bottom-left -> bottom-right
static int8_t ARC_DX[ARC_N], ARC_DY[ARC_N];   // radius KNOB_R-2
static int8_t DOT_DX[ARC_N], DOT_DY[ARC_N];   // radius KNOB_R-5
static void initArcTables() {
    for (int k = 0; k < ARC_N; k++) {
        const float th = (-135.0f + 2.5f * (float)k) * (float)M_PI / 180.0f;   // 0 = straight up
        ARC_DX[k] = (int8_t)lroundf((KNOB_R - 2) * sinf(th));
        ARC_DY[k] = (int8_t)(-lroundf((KNOB_R - 2) * cosf(th)));
        DOT_DX[k] = (int8_t)lroundf((KNOB_R - 5) * sinf(th));
        DOT_DY[k] = (int8_t)(-lroundf((KNOB_R - 5) * cosf(th)));
    }
}

// ---- UI state -----------------------------------------------------------
#define W_TOP    (N_KNOBS)                 // widget ids: 0..N_KNOBS-1 = knobs
#define W_STAT   (N_KNOBS + 1)
#define W_COUNT  (N_KNOBS + 2)

static int      _sel        = P_BANK;    // selected knob
static uint8_t  _screen     = 0;         // 0 knob panel, 1 furbies (button B)
static uint32_t _pending    = 0;           // widgets drawn into FB but not yet sent to the panel
static uint32_t _midi_until = 0;
static bool     _force      = true;        // redraw everything on the next scan
static bool     _first      = true;        // nothing on the panel yet
static uint32_t _lastScan   = 0;
static uint16_t _knobKey[N_KNOBS];
static uint32_t _topKey, _statKey;

// ---- Value text -----------------------------------------------------------
static void valueText(const FurbyManager& s, int id, char* out, size_t n) {
    const int v = s.pv[id];
    if (id == P_MONO && s.mode() == M_CHOIR) { snprintf(out, n, "%.11s", s.unitName(s.quoteUnit())); return; }   // choir mode: this knob picks the quote
    switch (PARAM_INFO[id].fmt) {
        case F_SECONDS: {
            const float t = (id == P_ATTACK) ? attackSeconds(v) : releaseSeconds(v);
            if (t < 0.995f) snprintf(out, n, "%dms", (int)(t * 1000.0f + 0.5f)); else snprintf(out, n, "%.1fs", t);
            break;
        }
        case F_HZ: {
            const float hz = (id == P_VIB_RATE) ? vibHz(v) : (id == P_MONO) ? monoHz(v) : ensHz(v);
            if (hz >= 1000.0f) snprintf(out, n, "%.1fkHz", hz / 1000.0f);
            else if (id == P_MONO) snprintf(out, n, "%.0fHz", hz);
            else snprintf(out, n, "%.2fHz", hz);
            break;
        }
        case F_SEMI:  snprintf(out, n, "%+.1fst", (id == P_PITCH) ? pitchSemitones(v) : formSemitones(v)); break;
        case F_BANK:  snprintf(out, n, "%d/%d", s.pageNow() + 1, s.pageCount());                        break;
        case F_MODE:  snprintf(out, n, "%s", modeName(modeOf(v)));                                       break;
        case F_SPEED: snprintf(out, n, "%.2fx", speedFactor(v));                                         break;
        case F_GATE:  snprintf(out, n, "%s", gated(v) ? "gated" : "one-shot");                           break;
        case F_PCT:   snprintf(out, n, "%d%%", (int)(v * 100 / 127));                                    break;
        default:      snprintf(out, n, "%d", v);                                                         break;
    }
}

// ---- Widget renderers (draw into FB only) ---------------------------------
static void drawKnob(const FurbyManager& s, int id, bool sel) {
    const ParamInfo& pi = PARAM_INFO[id];
    const int x0 = cellX(pi.col), y0 = cellY(pi.row);
    const int cx = x0 + CELL_W / 2, cy = y0 + 22;
    const uint16_t gc = GROUP_COL[pi.group];

    fb_rect(x0, y0, CELL_W, CELL_H, C_BG);
    const char* lab = (id == P_MONO && s.mode() == M_CHOIR) ? "QUOT" : pi.label;
    fb_str(cx - fb_strw(lab) / 2, y0 + 1, lab, sel ? C_WHITE : gc, C_BG);

    fb_disc(cx, cy, KNOB_R - 1, C_KBKG);
    const int n = (s.pv[id] * (ARC_N - 1)) / 127;           // lit arc steps
    for (int k = 0; k < ARC_N; k++) {
        const uint16_t c = (k <= n) ? gc : C_KRIM;
        fb_px(cx + ARC_DX[k],     cy + ARC_DY[k], c);
        fb_px(cx + ARC_DX[k] + 1, cy + ARC_DY[k], c);
    }
    fb_disc(cx + DOT_DX[n], cy + DOT_DY[n], 2, C_WHITE);
    fb_circle(cx, cy, KNOB_R, sel ? C_WHITE : C_KRIM);
    if (sel) fb_circle(cx, cy, KNOB_R - 1, C_WHITE);
}

static void drawTop(const FurbyManager& s) {
    fb_rect(0, 0, LCD_W, TOP_H, C_TOPBG);
    fb_rect(0, 15, LCD_W, 1, 0xF7B6); fb_rect(0, 16, LCD_W, 1, 0xC2A3); fb_rect(0, 17, LCD_W, 1, 0x2081);      // a cream rail over a warm brown edge
    fb_str(6, 5, s.patchName, C_WHITE, C_TOPBG);

    char val[12], buf[32];
    valueText(s, _sel, val, sizeof val);
    snprintf(buf, sizeof buf, "%s %s", (_sel == P_MONO && s.mode() == M_CHOIR) ? "Quote" : PARAM_INFO[_sel].name, val);
    fb_str(64, 5, buf, GROUP_COL[PARAM_INFO[_sel].group], C_TOPBG);

    const uint8_t cpu = g_cpu_load_pct;                      // CPU square: green <50, orange <80, red
    fb_rect(218, 5, 7, 7, cpu >= 80 ? C_RED : cpu >= 50 ? C_ORANGE : C_GREEN);

    const uint16_t mc = (millis() < _midi_until) ? C_GREEN : C_GREENDIM;   // MIDI dot
    fb_rect(228, 5, 8, 8, mc);
    fb_px(228, 5, C_TOPBG);  fb_px(235, 5, C_TOPBG);
    fb_px(228, 12, C_TOPBG); fb_px(235, 12, C_TOPBG);
}

static_assert(MAX_ACTIVE_VOICES <= 12, "the status block has one row of 12 voice pips");
static void drawStatus(const FurbyManager& s) {
    const int x0 = cellX(STAT_COL), y0 = cellY(2);
    fb_rect(x0, y0, LCD_W - x0, CELL_H, C_BG);

    const int n = s.countedVoices();                         // voice pips, one row of 12
    for (int i = 0; i < MAX_ACTIVE_VOICES; i++)
        fb_rect(x0 + 3 + i * 4, y0 + 3, 3, 5, i < n ? (n >= MAX_ACTIVE_VOICES ? C_RED : C_GREEN) : C_KBKG);

    fb_str(x0 + 3, y0 + 14, "PB", C_GRAY, C_BG);             // pitch wheel, centre = 0 (full scale whatever the BNDR range is)
    const int bx = x0 + 18, bw = 36, by = y0 + 15, mid = bx + bw / 2;
    fb_rect(bx, by, bw, 5, C_KBKG);
    const int px = (int)(s.wheel() * (float)(bw / 2));
    if (px > 0) fb_rect(mid, by, px, 5, C_CYAN);
    else if (px < 0) fb_rect(mid + px, by, -px, 5, C_CYAN);
    fb_rect(mid, by - 1, 1, 7, C_WHITE);

    char nm[16];                                             // the sound the last key played (amber while the pedal is down)
    s.soundLabel(nm, sizeof nm);
    fb_str(x0 + 3, y0 + 26, nm, s.sustainActive() ? C_AMBER : C_CYAN, C_BG);
}

static void drawBackground() {
    if (_screen == 1) { fb_rect(0, 0, LCD_W, LCD_H, C_FBG); return; }
    fb_rect(0, 0, LCD_W, LCD_H, C_BG);
    for (int y = GRID_Y0; y < LCD_H; y++) fb_px(SEP_X, y, C_SEP);
    for (int r = 0; r < 2; r++) fb_rect(0, cellY(r) + CELL_H, LCD_W, 1, C_SEP);
}

// ---- Panel access (ST7789) -------------------------------------------------
static SPISettings _spi(62500000, MSBFIRST, SPI_MODE0);

static void _cmd(uint8_t c) {
    digitalWrite(LCD_DC, LOW); digitalWrite(LCD_CS, LOW);
    SPI1.transfer(c);
    digitalWrite(LCD_CS, HIGH);
}
static void _dat(uint8_t d) {
    digitalWrite(LCD_DC, HIGH); digitalWrite(LCD_CS, LOW);
    SPI1.transfer(d);
    digitalWrite(LCD_CS, HIGH);
}
static void _win(int x0, int y0, int x1, int y1) {
    x0 += 40; x1 += 40; y0 += 53; y1 += 53;                  // RAM offset of this 240x135 panel
    const uint8_t cx[4] = { (uint8_t)(x0 >> 8), (uint8_t)x0, (uint8_t)(x1 >> 8), (uint8_t)x1 };
    const uint8_t cy[4] = { (uint8_t)(y0 >> 8), (uint8_t)y0, (uint8_t)(y1 >> 8), (uint8_t)y1 };
    _cmd(0x2A);
    digitalWrite(LCD_DC, HIGH); digitalWrite(LCD_CS, LOW); SPI1.transfer(cx, nullptr, 4); digitalWrite(LCD_CS, HIGH);
    _cmd(0x2B);
    digitalWrite(LCD_DC, HIGH); digitalWrite(LCD_CS, LOW); SPI1.transfer(cy, nullptr, 4); digitalWrite(LCD_CS, HIGH);
    _cmd(0x2C);
}

// Send a rectangle of the framebuffer to the panel as bulk transfers.
// Caller holds the SPI transaction.
static void pushRect(int x, int y, int w, int h) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > LCD_W) w = LCD_W - x;
    if (y + h > LCD_H) h = LCD_H - y;
    if (w <= 0 || h <= 0) return;

    _win(x, y, x + w - 1, y + h - 1);
    digitalWrite(LCD_DC, HIGH); digitalWrite(LCD_CS, LOW);
    const int rowsPerChunk = TXB_SIZE / (w * 2);
    for (int row = 0; row < h; ) {
        const int n = (h - row < rowsPerChunk) ? (h - row) : rowsPerChunk;
        uint8_t* d = TXB;
        for (int r = 0; r < n; r++) {
            const uint16_t* src = &FB[(y + row + r) * LCD_W + x];
            for (int c = 0; c < w; c++) { const uint16_t px = src[c]; *d++ = (uint8_t)(px >> 8); *d++ = (uint8_t)px; }
        }
        SPI1.transfer(TXB, nullptr, (size_t)(d - TXB));
        row += n;
    }
    digitalWrite(LCD_CS, HIGH);
}

#define FUR_N     8
#define FUR_W     60
#define FUR_H     63
#define W_FSTRIP  FUR_N                    // furby screen: widgets 0..7 = furbies, 8 = the status strip
#define FSTRIP_Y  (FUR_H * 2)

static void widgetRect(int w, int& x, int& y, int& ww, int& hh) {
    if (_screen == 1) {
        if (w < FUR_N) { x = (w % 4) * FUR_W; y = (w / 4) * FUR_H; ww = FUR_W; hh = FUR_H; }
        else           { x = 0; y = FSTRIP_Y; ww = LCD_W; hh = LCD_H - FSTRIP_Y; }
        return;
    }
    if (w < N_KNOBS)       { x = cellX(PARAM_INFO[w].col); y = cellY(PARAM_INFO[w].row); ww = CELL_W; hh = CELL_H; }
    else if (w == W_TOP)   { x = 0; y = 0; ww = LCD_W; hh = TOP_H; }
    else                   { x = cellX(STAT_COL); y = cellY(2); ww = LCD_W - x; hh = CELL_H; }
}


// ---- Furby screen --------------------------------------------------------------------------------------------------------
struct FurLook { uint16_t fur, belly, iris; };
static const FurLook LOOKS[8] = {          // fur, belly, eyes (loosely the classic 1998 colourways)
    { RGB565(150, 150, 170), RGB565(240, 235, 215), RGB565(60, 140, 255) },    // grey, cream, blue
    { RGB565(250, 140, 190), RGB565(255, 245, 245), RGB565(160, 80, 220) },    // pink, white, violet
    { RGB565(255, 150, 40),  RGB565(255, 225, 150), RGB565(60, 200, 90) },     // orange, butter, green
    { RGB565(60, 170, 220),  RGB565(190, 235, 250), RGB565(255, 180, 30) },    // sky blue, ice, amber
    { RGB565(120, 200, 80),  RGB565(235, 245, 190), RGB565(230, 60, 60) },     // green, lime cream, red
    { RGB565(150, 90, 200),  RGB565(225, 205, 245), RGB565(250, 230, 70) },    // purple, lilac, yellow
    { RGB565(250, 215, 70),  RGB565(255, 250, 225), RGB565(40, 110, 230) },    // yellow, white, blue
    { RGB565(70, 70, 90),    RGB565(215, 215, 225), RGB565(255, 70, 90) },     // charcoal, silver, ruby
};
struct Fur {
    int8_t   owner = -1;                   // voice slot that keeps it awake (-1 = none)
    uint16_t ownerSerial = 0;
    float    wake = 0.0f, mouth = 0.0f, idle = 0.0f, blink = 0.0f, size = 1.0f;
    uint8_t  look = 0, seg = 0;
    int16_t  unit = -1;
    uint32_t key = 0xFFFFFFFFu;
    uint32_t born = 0;
};
static Fur      _fur[FUR_N];
static uint16_t _seen[FURBY_POOL];
static uint32_t _furT = 0;
static uint32_t _furRng = 12345;
static uint8_t  _furRR = 0;
static uint32_t furRand() { _furRng = _furRng * 1664525u + 1013904223u; return _furRng >> 8; }

static int _cx0, _cy0, _cx1, _cy1;         // clip rectangle (the furby's tile)
static inline void cpx(int x, int y, uint16_t c) { if (x >= _cx0 && x < _cx1 && y >= _cy0 && y < _cy1) FB[y * LCD_W + x] = c; }
static void fe(float cx, float cy, float rx, float ry, uint16_t c) {                 // filled ellipse, clipped
    if (rx < 0.5f || ry < 0.5f) return;
    for (int y = (int)floorf(cy - ry); y <= (int)ceilf(cy + ry); y++) {
        if (y < _cy0 || y >= _cy1) continue;
        const float dy = ((float)y + 0.5f - cy) / ry; if (dy * dy > 1.0f) continue;
        const float hw = rx * sqrtf(1.0f - dy * dy);
        int xa = (int)lroundf(cx - hw), xb = (int)lroundf(cx + hw);
        if (xa < _cx0) xa = _cx0;
        if (xb > _cx1 - 1) xb = _cx1 - 1;
        for (int x = xa; x <= xb; x++) FB[y * LCD_W + x] = c;
    }
}
static uint16_t shade(uint16_t c, float k) {                                         // scale an RGB565 colour (k 0..1)
    int r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
    return (uint16_t)(((int)(r * k) << 11) | ((int)(g * k) << 5) | (int)(b * k));
}

static void drawFurby(const Fur& f, int tx, int ty, float glitch, uint32_t now) {
    _cx0 = tx; _cy0 = ty; _cx1 = tx + FUR_W; _cy1 = ty + FUR_H;
    fb_rect(tx, ty, FUR_W, FUR_H, C_FBG);
    FurLook lk = LOOKS[f.look & 7];
    const float dim = 0.55f + 0.45f * f.wake;                                        // asleep = dimmed
    float jx = 0.0f; uint16_t pupilDx = 0;
    if (glitch > 0.05f) {                                                            // bent wheel: shake, swap fur and belly, crossed eyes
        jx = ((float)(int)(furRand() % 9) - 4.0f) * 0.5f * glitch * 2.0f;
        if ((furRand() & 0xFF) < (uint32_t)(glitch * 90.0f)) { uint16_t t = lk.fur; lk.fur = lk.belly; lk.belly = t; }
        if ((furRand() & 0xFF) < (uint32_t)(glitch * 120.0f)) lk.iris = (uint16_t)(furRand());
        pupilDx = (uint16_t)(furRand() % 3);
    }
    const uint16_t fur = shade(lk.fur, dim), belly = shade(lk.belly, dim), orange = shade(RGB565(250, 150, 30), dim);
    const uint16_t pink = shade(RGB565(250, 150, 170), dim), white = shade(RGB565(250, 250, 250), dim), dark = RGB565(40, 15, 25);
    const float s = f.size, cx = (float)tx + 30.0f + jx, by = (float)ty + 31.0f;
    const bool beastEars = (f.look >> 5) & 1;

    fe(cx - 9 * s, ty + 50.0f, 6 * s, 3 * s, orange);                                 // feet
    fe(cx + 9 * s, ty + 50.0f, 6 * s, 3 * s, orange);
    const float earH = (beastEars ? 11.0f : 8.0f) * s + 6.0f * s * f.wake, droop = (1.0f - f.wake) * 5.0f * s;
    for (int sd = -1; sd <= 1; sd += 2) {                                             // ears: perk up when awake
        const float ex = cx + sd * (13.0f * s + droop), ey = by - 15.0f * s + 3.0f * s - earH * 0.5f + droop * 0.8f;
        fe(ex, ey, 5.0f * s, earH * 0.5f, fur);
        fe(ex, ey + 1.0f * s, 2.5f * s, earH * 0.32f, pink);
    }
    fe(cx, by + 1.0f, 22 * s, 17 * s, fur);                                           // body
    fe(cx, by + 7 * s, 14 * s, 10.5f * s, belly);                                     // belly
    const int patt = (f.look >> 3) & 3;
    const uint16_t spot = shade(lk.fur, dim * 0.8f);
    if (patt == 1) { for (int i = -1; i <= 1; i++) fe(cx + i * 6 * s, by + 6 * s + (i == 0 ? 3 * s : 0), 1.3f * s, 1.3f * s, spot); }
    else if (patt == 2) { for (int i = 0; i < 3; i++) fe(cx, by + (4 + i * 3.5f) * s, 8 * s - i * 1.2f * s, 0.7f * s, spot); }
    float open = f.wake > 0.55f ? (f.wake - 0.55f) / 0.45f : 0.0f;                    // eyelids open in the second half of waking
    if (f.blink > 0.0f) open *= 0.0f;
    for (int sd = -1; sd <= 1; sd += 2) {                                             // eyes
        const float ex = cx + sd * 8.5f * s, ey = by - 5.0f * s;
        fe(ex, ey, 5.2f * s, 5.7f * s, white);
        fe(ex + (float)pupilDx * sd * 0.5f, ey + 1.0f * s, 3.0f * s, 3.4f * s, shade(lk.iris, dim));
        fe(ex + (float)pupilDx * sd * 0.5f, ey + 1.0f * s, 1.5f * s, 1.9f * s, RGB565(10, 10, 10));
        const float lidH = 11.6f * s * (1.0f - open);                                  // lid: fur colour over the eye
        if (lidH > 0.5f) { fe(ex, ey - 5.7f * s + lidH * 0.5f, 5.6f * s, lidH * 0.5f + 0.3f, fur); fe(ex, ey - 5.7f * s + lidH, 4.6f * s, 0.9f, shade(lk.fur, dim * 0.55f)); }
    }
    const float mo = f.mouth > 1.0f ? 1.0f : f.mouth;                                  // beak: the lower half drops with the voice
    const float by2 = by + 3.0f * s;
    if (mo > 0.05f) fe(cx, by2 + 3.0f * s + mo * 2.5f * s, 5.5f * s, 1.5f * s + mo * 3.2f * s, dark);
    fe(cx, by2 + 1.0f * s, 6.5f * s, 2.8f * s, orange);                                // upper beak
    fe(cx, by2 + 4.2f * s + mo * 5.0f * s, 5.0f * s, 2.2f * s, shade(RGB565(235, 120, 20), dim));   // lower beak
    if (f.wake < 0.3f) {                                                               // asleep: drifting z
        const int ph = (int)((now / 500) & 3);
        fb_char(tx + 46, ty + 6 + (3 - ph) * 2, 'z', RGB565(140, 150, 200), C_FBG);
        if (ph >= 2) fb_char(tx + 52, ty + 3 + (3 - ph), 'z', RGB565(100, 110, 160), C_FBG);
    }
    char nm[12] = "";                                                                  // what it is saying
    if (f.unit >= 0 && f.wake > 0.5f) {
        if (f.seg > 0) snprintf(nm, sizeof nm, "%.6s.%d", FURBY_UNITS[f.unit].name, f.seg);
        else           snprintf(nm, sizeof nm, "%.9s", FURBY_UNITS[f.unit].name);
        fb_str(tx + (FUR_W - fb_strw(nm)) / 2, ty + 54, nm, C_CYAN, C_FBG);
    }
}

static void drawFStrip(const FurbyManager& s) {
    fb_rect(0, FSTRIP_Y, LCD_W, LCD_H - FSTRIP_Y, C_TOPBG);
    char buf[40], val[12];
    valueText(s, _sel, val, sizeof val);
    snprintf(buf, sizeof buf, "%s  %s %s", s.patchName, (_sel == P_MONO && s.mode() == M_CHOIR) ? "QUOT" : PARAM_INFO[_sel].label, val);
    fb_str(3, FSTRIP_Y + 1, buf, C_WHITE, C_TOPBG);
    const uint8_t cpu = g_cpu_load_pct;
    fb_rect(229, FSTRIP_Y + 1, 6, 6, cpu >= 80 ? C_RED : cpu >= 50 ? C_ORANGE : C_GREEN);
}

static uint32_t _fstripKey;
static void scanFurbies(const FurbyManager& s) {
    static bool furInit = false;
    if (!furInit) { furInit = true; for (int i = 0; i < FUR_N; i++) { _fur[i].look = (uint8_t)(i * 37 + 5); _fur[i].size = 0.95f + 0.05f * (float)(i % 3); } }   // the sleepers differ too
    const uint32_t now = millis();
    float dt = (now - _furT) * 0.001f; if (_furT == 0 || dt > 0.2f) dt = 0.05f; _furT = now;
    for (int sl = 0; sl < FURBY_POOL; sl++) {                                        // a new voice wakes a furby
        if (!s.slotLive(sl) || s.slotSerial[sl] == _seen[sl]) { if (!s.slotLive(sl)) _seen[sl] = s.slotSerial[sl]; continue; }
        _seen[sl] = s.slotSerial[sl];
        int pick = -1;
        for (int k = 0; k < FUR_N && pick < 0; k++) { const int i = (_furRR + k) % FUR_N; if (_fur[i].owner < 0 && _fur[i].wake < 0.05f) pick = i; }   // a sleeper first
        for (int k = 0; k < FUR_N && pick < 0; k++) { const int i = (_furRR + k) % FUR_N; if (_fur[i].owner < 0) pick = i; }                     // then one that is only dozing off
        if (pick < 0) { uint32_t oldest = 0xFFFFFFFFu; for (int i = 0; i < FUR_N; i++) if (_fur[i].born < oldest) { oldest = _fur[i].born; pick = i; } }   // else the one awake longest
        _furRR = (uint8_t)((pick + 1) % FUR_N);
        Fur& f = _fur[pick];
        f.owner = (int8_t)sl; f.ownerSerial = s.slotSerial[sl]; f.look = s.slotLook[sl]; f.unit = s.slotUnit[sl]; f.seg = (uint8_t)(s.slotSeg[sl] + 1);
        float sz = 1.15f - 0.12f * (s.slotMean[sl] - 2.0f);
        if (sz < 0.8f) sz = 0.8f;
        if (sz > 1.25f) sz = 1.25f;
        f.size = sz; f.born = now; f.idle = 0.0f;
        if (f.wake < 0.2f) f.wake = 0.2f;
    }
    float formK = 1.0f / sqrtf(s.ep.stepPerSample * 4.0f);                           // FORM: higher formants = smaller creature
    if (formK < 0.7f) formK = 0.7f;
    if (formK > 1.4f) formK = 1.4f;
    const float gl = s.ep.glitch;
    for (int i = 0; i < FUR_N; i++) {
        Fur& f = _fur[i];
        float tgt = 0.0f;
        if (f.owner >= 0) {
            if (s.slotLive(f.owner) && s.slotSerial[f.owner] == f.ownerSerial) tgt = s.slotLevel(f.owner) * 1.6f;
            else { f.owner = -1; f.idle = 1.4f; f.mouth = 0.0f; tgt = 0.0f; }
            if (f.owner >= 0) { f.wake += dt * 3.0f; if (f.wake > 1.0f) f.wake = 1.0f; }
        }
        if (f.owner < 0) {
            if (f.idle > 0.0f) f.idle -= dt;
            else if (f.wake > 0.0f) { f.wake -= dt * 1.0f; if (f.wake < 0.0f) f.wake = 0.0f; if (f.wake == 0.0f) f.unit = -1; }
        }
        if (tgt > 1.0f) tgt = 1.0f;
        f.mouth += (tgt - f.mouth) * 0.6f;
        if (f.blink > 0.0f) f.blink -= dt; else if (f.wake > 0.9f && (furRand() % 70) == 0) f.blink = 0.12f;
        Fur v = f; v.size = f.size * formK;
        const uint32_t key = ((uint32_t)(f.wake * 7.0f + 0.5f)) | ((uint32_t)(f.mouth * 9.0f + 0.5f) << 3) | ((uint32_t)(f.blink > 0.0f) << 7) |
                             ((uint32_t)f.look << 8) | ((uint32_t)(v.size * 16.0f) << 16) | ((uint32_t)(f.wake < 0.3f ? (now / 500) & 3 : 0) << 24) | ((uint32_t)((f.unit + 1) & 0xFF) << 26);
        if (_force || key != f.key || (gl > 0.05f && f.wake > 0.3f)) {
            f.key = key; drawFurby(v, (i % 4) * FUR_W, (i / 4) * FUR_H, f.wake > 0.3f ? gl : 0.0f, now); _pending |= 1u << i;
        }
    }
    const uint32_t sk = ((uint32_t)_sel) | ((uint32_t)s.pv[_sel] << 5) | ((uint32_t)(g_cpu_load_pct >= 80 ? 2 : g_cpu_load_pct >= 50 ? 1 : 0) << 12) |
                        ((uint32_t)(uint8_t)s.patchName[0] << 16) | ((uint32_t)s.mode() << 24) | ((uint32_t)(s.mode() == M_CHOIR ? s.pv[P_MONO] : 0) << 26);
    if (_force || sk != _fstripKey) { _fstripKey = sk; drawFStrip(s); _pending |= 1u << W_FSTRIP; }
    _force = false;
}

// ---- Change detection: redraw a widget only when what it shows changed --------
static void scan(const FurbyManager& s) {
    if (_screen == 1) { scanFurbies(s); return; }
    for (int i = 0; i < N_KNOBS; i++) {
        const uint16_t key = (uint16_t)(s.pv[i] | (i == _sel ? 0x100 : 0) | (s.mode() << 9));
        if (_force || key != _knobKey[i]) { _knobKey[i] = key; drawKnob(s, i, i == _sel); _pending |= 1u << i; }
    }

    const uint8_t cpu = g_cpu_load_pct;
    const uint32_t topKey = (uint32_t)_sel | ((uint32_t)s.pv[_sel] << 5) |
                            ((uint32_t)(cpu >= 80 ? 2 : cpu >= 50 ? 1 : 0) << 12) |
                            ((uint32_t)(millis() < _midi_until) << 14) |
                            ((uint32_t)(uint8_t)s.patchName[0] << 16) | ((uint32_t)s.mode() << 24) | ((uint32_t)(s.mode() == M_CHOIR ? s.pv[P_MONO] : 0) << 26);
    if (_force || topKey != _topKey) { _topKey = topKey; drawTop(s); _pending |= 1u << W_TOP; }

    int pbq = (int)((s.wheel() + 1.0f) * 16.0f + 0.5f);      // 0..32
    if (pbq < 0)  pbq = 0;
    if (pbq > 32) pbq = 32;
    const uint32_t statKey = (uint32_t)s.countedVoices() | ((uint32_t)pbq << 5) | ((uint32_t)s.sustainActive() << 11) | ((uint32_t)(s.lastUnit + 1) << 12) | ((uint32_t)(s.lastSeg + 1) << 20);
    if (_force || statKey != _statKey) { _statKey = statKey; drawStatus(s); _pending |= 1u << W_STAT; }

    _force = false;
}

// ---- Public API ---------------------------------------------------------------
void ui_mark_all_dirty() { _force = true; }
uint8_t ui_screen() { return _screen; }
void ui_set_screen(uint8_t sc) {
    sc = sc ? 1 : 0;
    if (sc == _screen) return;
    _screen = sc; _first = true; _force = true; _pending = 0;      // repaint the whole panel on the next ui_flush()
    for (int i = 0; i < N_KNOBS; i++) _knobKey[i] = 0xFFFF;
    _topKey = _statKey = 0xFFFFFFFFu;
}
void ui_midi_activity()  { _midi_until = millis() + 120; }

void ui_flush(const FurbyManager& s) {
    if (_first) {                                            // first call: paint everything once
        _first = false;
        drawBackground();
        _force = true; scan(s);
        SPI1.beginTransaction(_spi);
        pushRect(0, 0, LCD_W, LCD_H);
        SPI1.endTransaction();
        _pending = 0;
        _lastScan = millis();
        return;
    }

    const uint32_t now = millis();
    if (now - _lastScan >= 20) { _lastScan = now; scan(s); }

    if (_pending) {                                          // send ONE rectangle, then return to loop()
        const int w = __builtin_ctz(_pending);
        _pending &= ~(1u << w);
        int x, y, ww, hh;
        widgetRect(w, x, y, ww, hh);
        SPI1.beginTransaction(_spi);
        pushRect(x, y, ww, hh);
        SPI1.endTransaction();
    }
}

// ---- Joystick / buttons ---------------------------------------------------------
static const int BPINS[7] = { BTN_UP, BTN_DOWN, BTN_LEFT, BTN_RIGHT, BTN_PRESS, BTN_A, BTN_B };
enum { B_UP, B_DOWN, B_LEFT, B_RIGHT, B_PRESS, B_A, B_B };
static bool     _bc[7], _bp[7];
static uint32_t _bdown[7], _brep[7], _bms = 0;

// true on the press edge, then (for repeat buttons) every 70 ms after 350 ms
static bool fire(int i, bool repeat, uint32_t now) {
    if (_bc[i] && !_bp[i]) { _bdown[i] = _brep[i] = now; return true; }
    if (repeat && _bc[i] && _bp[i] && now - _bdown[i] > 350 && now - _brep[i] >= 70) { _brep[i] = now; return true; }
    return false;
}

void ui_handle_buttons(FurbyManager& s) {
    const uint32_t now = millis();
    if (now - _bms < 5) return;                              // 5 ms sampling = cheap debounce
    _bms = now;
    for (int i = 0; i < 7; i++) { _bp[i] = _bc[i]; _bc[i] = !digitalRead(BPINS[i]); }

    if (fire(B_LEFT,  true, now)) _sel = (_sel + N_KNOBS - 1) % N_KNOBS;
    if (fire(B_RIGHT, true, now)) _sel = (_sel + 1) % N_KNOBS;

    const bool up = fire(B_UP, true, now), down = fire(B_DOWN, true, now);
    if (up || down) {
        const int held = (int)(now - _bdown[up ? B_UP : B_DOWN]);
        const int step = (held > 700) ? 8 : 2;               // slow, then fast when held
        int v = s.pv[_sel] + (up ? +step : -step);
        if (v < 0)   v = 0;
        if (v > 127) v = 127;
        s.setParam((uint8_t)_sel, (uint8_t)v);
    }

    if (fire(B_PRESS, false, now)) s.loadPatch((uint8_t)((s.patchIndex() + 1) % N_PATCHES));
    if (fire(B_A,     false, now)) s.panic();
    // B: short press = next screen; held 0.7 s = latching sustain
    static bool bLong = false;
    if (_bc[B_B] && !_bp[B_B]) { _bdown[B_B] = now; bLong = false; }
    if (_bc[B_B] && !bLong && now - _bdown[B_B] >= 700) { bLong = true; s.setPedal(!s.sustainActive()); }
    if (!_bc[B_B] && _bp[B_B] && !bLong) ui_set_screen(_screen ? 0 : 1);
}

// ---- Init -------------------------------------------------------------------------
void lcd_begin() {
    pinMode(LCD_CS, OUTPUT);  digitalWrite(LCD_CS, HIGH);
    pinMode(LCD_DC, OUTPUT);  digitalWrite(LCD_DC, HIGH);
    pinMode(LCD_RST, OUTPUT); digitalWrite(LCD_RST, HIGH);
    pinMode(LCD_BL, OUTPUT);  digitalWrite(LCD_BL, HIGH);
    for (int p : BPINS) pinMode(p, INPUT_PULLUP);
    initArcTables();

    SPI1.setTX(LCD_MOSI); SPI1.setSCK(LCD_SCK); SPI1.begin();
    SPI1.beginTransaction(_spi);

    digitalWrite(LCD_RST, LOW); delay(10); digitalWrite(LCD_RST, HIGH); delay(120);

    _cmd(0x01); delay(150);
    _cmd(0x11); delay(500);
    _cmd(0x3A); _dat(0x05);
    _cmd(0x36); _dat(0x70);
    _cmd(0xB2); _dat(0x0C); _dat(0x0C); _dat(0x00); _dat(0x33); _dat(0x33);
    _cmd(0xB7); _dat(0x35);
    _cmd(0xBB); _dat(0x19);
    _cmd(0xC0); _dat(0x2C);
    _cmd(0xC2); _dat(0x01);
    _cmd(0xC3); _dat(0x12);
    _cmd(0xC4); _dat(0x20);
    _cmd(0xC6); _dat(0x0F);
    _cmd(0xD0); _dat(0xA4); _dat(0xA1);
    _cmd(0x21); delay(10);
    _cmd(0x13); delay(10);
    _cmd(0x29); delay(20);

    memset(FB, 0, sizeof(FB));                               // clear the panel (one bulk push)
    pushRect(0, 0, LCD_W, LCD_H);
    SPI1.endTransaction();

    _first = true; _force = true; _pending = 0;
}
