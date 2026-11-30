#pragma once
// ============================================================
//  sdrums_rom.h  —  the sample ROM: every kit the firmware knows
//
//  kits = your own kits (sdrums_rom_user.h, written by tools/sdrums/build_rom.py or fetch_kits.py, ignored by git) FIRST, then the demo
//  kits that ship with the repository (sdrums_rom_demo.h, synthesised, no third-party samples). With no user ROM the first kit is "Demo".
// ============================================================
#include "sdrums_rom_types.h"
#include "sdrums_rom_demo.h"
#if defined(__has_include)
#  if __has_include("sdrums_rom_user.h")
#    include "sdrums_rom_user.h"
#    define SD_HAVE_USER_ROM 1
#  endif
#endif
#ifndef SD_HAVE_USER_ROM
#  define SD_HAVE_USER_ROM 0
#  define USER_N_KITS 0
#endif
#define SD_N_KITS (USER_N_KITS + DEMO_N_KITS)
static_assert(SD_N_KITS >= 1 && SD_N_KITS <= 32, "between 1 and 32 kits");

static inline const Kit& kitAt(int i) {
#if SD_HAVE_USER_ROM
    if (i < USER_N_KITS) return USER_KITS[i];
    return DEMO_KITS[i - USER_N_KITS];
#else
    return DEMO_KITS[i];
#endif
}
