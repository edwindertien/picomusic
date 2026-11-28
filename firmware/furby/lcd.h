#pragma once
// ============================================================
//  lcd.h  —  public interface of the LCD panel + joystick/buttons
//  Implementation: lcd.cpp
//
//  The panel polls the synth state itself and redraws only what changed, so
//  callers do not have to mark anything dirty when a CC arrives.
// ============================================================
#include <stdint.h>

class FurbyManager;                       // forward declaration

void lcd_begin();                         // init SPI1, panel and buttons
void ui_flush(const FurbyManager& machine); // call every loop(): cheap when idle, time-sliced when not
void ui_handle_buttons(FurbyManager& machine);
void ui_midi_activity();                  // flash the MIDI dot
void ui_set_screen(uint8_t screen);       // 0 = knob panel, 1 = furbies (button B cycles)
uint8_t ui_screen();
void ui_mark_all_dirty();                 // force a full redraw
