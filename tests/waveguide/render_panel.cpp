// Render the real UI code to raw RGB565 files (docs/waveguide/panel_*.png are made from these) and check that every widget paints.
#include <Arduino.h>
#include <SPI.h>
#include "waveguide_manager.h"
volatile uint8_t g_cpu_load_pct = 0;
WaveguideManager machine;
#include "lcd.cpp"
static void settle() { for (int k = 0; k < 400; k++) { g_mock_us += 25000; ui_flush(machine); } }
static void run(long n) { for (long i = 0; i < n; i++) { int16_t l, r; machine.tick(l, r); } }
static void dump(const char* p) { FILE* f = fopen(p, "wb"); fwrite(FB, 2, LCD_W * LCD_H, f); fclose(f); }
static void tap(int pin) { g_pin[pin] = 0; g_mock_us += 10000; ui_handle_buttons(machine); g_pin[pin] = 1; g_mock_us += 10000; ui_handle_buttons(machine); }
static int lit() { int n = 0; for (int i = 0; i < LCD_W * LCD_H; i++) n += FB[i] != 0; return n; }
int main(int argc, char** argv) {
    const char* dir = argc > 1 ? argv[1] : "/tmp";
    for (int p : {BTN_UP, BTN_DOWN, BTN_LEFT, BTN_RIGHT, BTN_PRESS, BTN_A, BTN_B}) g_pin[p] = 1;
    machine.init(); lcd_begin(); settle();
    char path[256];
    machine.setPatch(0); machine.noteOn(57, 100); machine.noteOn(64, 90); run(3000); g_cpu_load_pct = 14; ui_midi_activity(); _sel = P_POS; settle();
    snprintf(path, sizeof path, "%s/panel_pluck.rgb", dir); dump(path); const int a = lit();
    machine.setPatch(6); machine.noteOn(45, 120); run(30000); _sel = P_ATTACK; settle();
    snprintf(path, sizeof path, "%s/panel_bow.rgb", dir); dump(path); const int b = lit();
    machine.setPatch(5); machine.noteOn(52, 110); run(3000); _sel = P_REV; machine.setParam(P_REV, 40); settle();
    snprintf(path, sizeof path, "%s/panel_fx.rgb", dir); dump(path); const int c = lit();
    tap(BTN_B); settle();                                         // button B: next patch
    printf("lit pixels %d %d %d; patch after B: %d (%s)\n", a, b, c, machine.patchNo + 1, machine.patchName());
    return (a > 3000 && b > 3000 && c > 3000 && machine.patchNo == 6) ? 0 : 1;
}
