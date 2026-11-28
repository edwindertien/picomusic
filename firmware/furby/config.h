#pragma once
// ============================================================
//  config.h  —  Pico Furby (LPC slice player), Pico 2 (RP2350)
//  PURE #defines only. No #includes, no code, no classes.
// ============================================================

// ---- Feature flags -----------------------------------------
#define ENABLE_LCD        1
#define ENABLE_SERIAL     1
#ifndef ENABLE_USB_HOST          // the *_nohost / pico_tone envs pass -DENABLE_USB_HOST=0
#define ENABLE_USB_HOST   1
#endif
#define MIDI_HOST_DP_PIN  6      // D+ = GP6, D- = GP7

// ---- Polyphony ---------------------------------------------
// A Furby voice plays one ROM unit (a stored sound, 12-pole LPC frames) through its own lattice filter: ~12 multiply-
// accumulates per lattice step, one lattice step per four audio samples. The ensemble, EQ and limiter are shared.
// MAX_ACTIVE_VOICES: sounds that may play at once. 12 is a conservative default until the CPU square has been checked.
// FURBY_POOL       : physical slots; the spare ones let a stolen voice fade out while the new sound already starts.
#define MAX_ACTIVE_VOICES  12
#define FURBY_POOL         16
#define STEAL_RELEASE_MS    6

// ---- Keys -> ROM units -------------------------------------------
// Key FIRST_NOTE (C2) plays unit 0 of the selected bank, FIRST_NOTE+1 unit 1, ... BANK_KEYS keys per bank (C2..C7).
#ifndef FIRST_NOTE               // the host tests build with FIRST_NOTE=0, BANK_KEYS=128 so that every MIDI note plays
#define FIRST_NOTE         36
#endif
#ifndef BANK_KEYS
#define BANK_KEYS          61
#endif

// ---- MIDI --------------------------------------------------
#define MIDI_CHANNEL        0    // 0 = OMNI
#define AKAI_REMAP          1    // 1: CC1..CC8 = the 8 knobs of an AKAI MPK mini (see furby_params.h)
#define MIDI_PROGCHANGE_PATCHES 1   // program change loads a patch

// ---- Audio shield: Waveshare Pico-Audio, two different boards -------------------
// The two boards carry different DACs and different pinouts, and software cannot tell
// them apart. The wrong setting is not "a bit off", it is SILENT. Check the PCB.
//
//   1 = "Rev2.1" (printed on the board)             CS4344 DAC   DIN GP22, BCK GP26, LRCK GP27
//       The board all development so far used. Default.
//   0 = "Initial Version" (no revision marking)     PCM5101A DAC DIN GP26, BCK GP27, LRCK GP28
//
// Switch without editing this file:  build_flags = ... -DAUDIO_BOARD_REV2_1=0
//
// The setting selects the pins AND the PIO program (see audio_driver.h):
//   1  audio_pio.pio      BCK = 64 x fs, each data bit held for two BCK periods. The Rev2.1 accepts
//                         this; it is the organ's proven program.
//   0  audio_pio_i2s.pio  standard I2S, BCK = 32 x fs, one data bit per BCK. The PCM5101A clocks DIN
//                         in on EVERY rising BCK edge (TI SLAS859C) and needs this. The Rev2.1
//                         program sounds badly distorted on it. It generates its own system clock
//                         from BCK (no MCLK needed).
#ifndef AUDIO_BOARD_REV2_1
#define AUDIO_BOARD_REV2_1  1
#endif
#if AUDIO_BOARD_REV2_1
  #define AUDIO_BOARD_NAME        "Rev2.1 (CS4344)"
  #define AUDIO_DATA_PIN          22   // DIN
  #define AUDIO_CLOCK_PIN_BASE    26   // BCK = GP26, LRCK = GP27 (automatic)
#else
  #define AUDIO_BOARD_NAME        "Initial Version (PCM5101A)"
  #define AUDIO_DATA_PIN          26   // DIN
  #define AUDIO_CLOCK_PIN_BASE    27   // BCK = GP27, LRCK = GP28 (automatic)
#endif

// ---- Audio -------------------------------------------------
#define SAMPLE_RATE    44100
#define BUFFER_FRAMES  256

// ---- Control rate ------------------------------------------
// Envelopes, pitch (vibrato / bend), the ROM frame position and the lattice coefficients update once per CONTROL_DIV
// samples; amplitudes and pitch are interpolated in between.
#define CONTROL_DIV    16

// ---- Sine table (LFOs, ensemble) — 4096 points --------------
#define WAVETABLE_BITS 12
#define WAVETABLE_SIZE (1 << WAVETABLE_BITS)
#define PHASE_SHIFT    (32 - WAVETABLE_BITS)

// ---- Voicing ------------------------------------------------
#define OUT_GAIN          1.00f    // overall level (full-scale = 1.0) at volume 127; ROM units are normalised to 0.2 rms
#define VIB_MAX_SEMITONES 1.00f    // vibrato depth at depth = 127
#define END_FADE_MS       8.0f     // a unit that plays to its last frame fades out over this time
#define NOISE_JITTER_MAX  0.04f    // pitch jitter at JITT = 127 (fraction of the period)

// ---- Ensemble (3-tap chorus; one slow + one fast LFO, taps 120 degrees apart) --------------
#define ENS_BUF               2048
#define ENS_D0_MS             5.0f    // centre delay
#define ENS_SLOW_DEPTH_MS     2.4f    // slow LFO sweep (+-) at depth 127
#define ENS_FAST_DEPTH_MS     0.45f   // fast LFO sweep (+-) at depth 127, shimmer 127
#define ENS_FAST_HZ           6.2f

// ---- Misc --------------------------------------------------
#define LED_PIN  25

// Hot-path functions are force-inlined so they end up INSIDE loop1(), which lives in SRAM.
#define HOT      __attribute__((always_inline)) inline

// ---- MIDI CC map -------------------------------------------
#define CC_MASTER_VOL       7
#define CC_EXPRESSION      11    // alias of the master volume
#define CC_BANK            20
#define CC_PITCH           21
#define CC_FLAT            22
#define CC_MONO            23
#define CC_FORMANT         24
#define CC_SPEED           25
#define CC_BREATH          26
#define CC_BRIGHT          27
#define CC_JITTER          28
#define CC_GATE            29
#define CC_BENDER          15    // circuit bender: how far the pitch wheel bends and how much it glitches
#define CC_MODE            14    // key mode: 0..42 sounds, 43..84 syllables, 85..127 quote choir
#define CC_BUZZ            30
#define CC_ENS_RATE        31
#define CC_SUSTAIN_PEDAL   64    // damper pedal (>= 64 = down)
#define CC_ENS_SHIMMER     65
#define CC_RELEASE         72
#define CC_ATTACK          73
#define CC_VIB_RATE        76
#define CC_VIB_DEPTH       77
#define CC_ENS_MIX         93    // GM "chorus send"
#define CC_ENS_DEPTH       94    // GM "celeste / detune depth"
#define CC_ALL_SOUND_OFF  120
#define CC_ALL_NOTES_OFF  123

// ---- AKAI MPK mini knobs K1..K8 (factory program: CC1..CC8) -
#define AKAI_K1   1   // -> bank
#define AKAI_K2   2   // -> pitch
#define AKAI_K3   3   // -> flatten (towards a monotone)
#define AKAI_K4   4   // -> formant shift
#define AKAI_K5   5   // -> speed
#define AKAI_K6   6   // -> breath
#define AKAI_K7   7   // -> volume
#define AKAI_K8   8   // -> circuit bender (the ensemble mix is on CC93)
