#pragma once
// ============================================================
//  lcd.h  —  public interface of the LCD panel + joystick/buttons. Implementation: lcd.cpp
//  The panel polls the machine state itself and redraws only what changed.
// ============================================================
#include <stdint.h>

class Ms20Manager;                        // forward declaration

void lcd_begin();                         // init SPI1, panel and buttons
void ui_flush(const Ms20Manager& machine);// call every loop(): cheap when idle, time-sliced when not
void ui_handle_buttons(Ms20Manager& machine);
void ui_midi_activity();                  // flash the MIDI dot
void ui_mark_all_dirty();                 // force a full redraw

// implemented in ms20_storage.h: write / read the sound + pattern file. Return true on success.
bool storage_save(Ms20Manager& machine);
bool storage_load(Ms20Manager& machine);
