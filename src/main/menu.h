#pragma once
// Settings menu: selecting, editing, confirming. Independent of ESP-IDF, so it can be tested on a PC.
// The menu writes nothing itself: it raises requests (iron_req, save_cfg, forget) and main.c carries them out.
#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MENU_IDLE_MS 15000              // without input the menu closes and the edit is dropped
#define MENU_VIEW_MS 60000              // the same for the Wi-Fi and Info screens
#define MV_NONE INT_MIN                 // value unknown: the iron is not connected or did not reply

typedef enum {
    MI_IDLE_TEMP, MI_IDLE_AFTER, MI_SLEEP_AFTER, MI_OFFSET,     // stored in the iron
    MI_UNITS, MI_STEP, MI_BRIGHT,                               // stored in the station
    MI_WIFI, MI_INFO, MI_COUNT
} menu_item_t;
#define MI_IRON_N (MI_OFFSET + 1)
#define MI_VALUES (MI_BRIGHT + 1)

typedef enum { MS_CLOSED, MS_LIST, MS_EDIT, MS_SAVING, MS_RESULT, MS_WIFI, MS_FORGET, MS_INFO } menu_state_t;

typedef struct {
    menu_state_t state;
    int  sel, top;                      // selected item and first visible item
    int  val[MI_VALUES];                // degrees as displayed, seconds (0 = off), 1 = °F, brightness index
    int  edit;                          // being edited now
    bool yes;                           // answer to the question "forget the network?"
    bool ok;                            // result of saving
    bool has_net;                       // a home network is saved, so there is something to forget
    int64_t t_act, t_state;
    // requests
    bool refresh;                       // read the iron's settings again
    int  iron_req, iron_val;            // item to write to the iron, -1 if none
    bool save_cfg, forget;
} menu_t;

void menu_init(menu_t *m, int step, int bright, bool f);
void menu_turn(menu_t *m, int dir, int64_t now);
void menu_click(menu_t *m, int64_t now);
void menu_hold(menu_t *m, int64_t now);                 // open, or inside the menu go back without saving
void menu_tick(menu_t *m, int64_t now);
void menu_result(menu_t *m, bool ok, int64_t now);      // the iron answered the request
void menu_iron_lost(menu_t *m, int64_t now);
int  menu_bright(const menu_t *m);                      // brightness including the preview
const char *menu_name(int item);
bool menu_f(const menu_t *m);                           // show in °F
void menu_text(int item, int val, bool f, char *out, size_t cap);
int  menu_percent(int item, int val, bool f);           // position of the value in its range, 0-100
