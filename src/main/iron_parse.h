#pragma once
#include <stdbool.h>
#include <stddef.h>

typedef struct {
    bool  have_temp, have_filt, have_set, have_active;
    float temp, raw, filt; // thermocouple / raw / filtered
    bool  have_idle;
    float setpoint, active, idle, delta;
    int   watts;           // "pid output delivered W", or "pid output desired W" if the iron does not report it
    char  unit;            // 'C' or 'F', as the iron replied
    char  tip[8];          // "tip installed?"
    char  sw[8];           // "switch on?"
    char  state[16];       // "state"
} heater_info_t;

// Strips ESC sequences in place (logic of cleanText from ifixit-iron-offline.html)
void iron_clean(char *s);
// Parses the "heater details" reply. Returns the number of fields found.
int  iron_parse_heater(const char *txt, heater_info_t *out);
// Parses the "usbpd vbus" reply: "Port1:  5215mV @  243mA"
bool iron_parse_vbus(const char *txt, int *mv, int *ma);
