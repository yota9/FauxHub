#pragma once
// When the display is bright, dim or off. Independent of ESP-IDF, so it can be tested on a PC.
#include <stdbool.h>
#include <stdint.h>

#define DIM_MS   30000                  // the screen dims this long after the last activity
#define OFF_MS   300000                 // and turns off after this long, to spare the OLED
#define HOT_C    50                     // but not while the tip is hotter than this
#define WAKE_MS  400                    // knob movements this soon after waking are part of the same gesture

typedef enum { SCR_ON, SCR_DIM, SCR_OFF } screen_level_t;

typedef struct {
    int64_t t_active;                   // last heating, knob use or change of the connection, ms
    int64_t t_wake;                     // when the knob woke the display
    bool    off;
} screen_t;

void screen_init(screen_t *s, int64_t now);
// The knob was used. false: the display was off, so this only wakes it.
bool screen_input(screen_t *s, int64_t now);
// active: something is going on, hot: the tip must not be touched yet
screen_level_t screen_tick(screen_t *s, bool active, bool hot, int64_t now);
