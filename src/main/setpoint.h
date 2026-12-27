#pragma once
// Setpoint: collecting knob turns, delayed sending, checking the iron's reply.
// Counts in the degrees that the station shows. The file is independent of ESP-IDF and can be tested on a PC.
#include <stdbool.h>
#include <stdint.h>

#define SP_SEND_MS 600                  // pause after the last click
#define SP_TRIES   3

typedef struct {
    bool    f;                          // shown in °F
    char    iron;                       // degrees in which the iron expects commands: 'C' or 'F'
    bool    known;                      // the value has been read from the iron
    int     target;                     // what is shown
    int     actual;                     // what is really stored in the iron
    bool    pending;                    // something is not sent or not confirmed yet
    int     tries;
    int64_t t_turn;                     // time of the last click, ms
    int64_t t_reject;                   // when the iron rejected the value
} setpoint_t;

void sp_reset(setpoint_t *s);                                  // the iron was disconnected
void sp_units(setpoint_t *s, bool f);                          // the units on the screen changed
int  sp_min(bool f);                                           // iFixit: 200-420 °C
int  sp_max(bool f);
bool sp_turn(setpoint_t *s, int steps, int size, int64_t now); // size: degrees per click. false: nothing to turn yet
bool sp_due(const setpoint_t *s, int64_t now);                 // time to send?
void sp_sent(setpoint_t *s);                                   // the command has been sent
void sp_report(setpoint_t *s, int sent, float active_c, int64_t now); // sent: the value just sent, 0 if this is an ordinary poll

// The iron always reports temperature in °C but expects commands in its own units
int  deg_show(float c, bool f);                                // °C from the reply -> degrees on the screen
int  deg_iron(int v, bool f, char iron);                       // degrees on the screen -> value for the command
int  diff_show(int v, bool f, char iron);                      // the same for a temperature difference (offset)
int  diff_iron(int v, bool f, char iron);
