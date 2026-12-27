#pragma once
#include "iron_parse.h"
#include "menu.h"
#include "net.h"
#include "setpoint.h"
#include "u8g2.h"

#define REJECT_MS 2500                  // how long to show REJECTED

enum { PAGE_MAIN, PAGE_NET, PAGES };

typedef enum { LINK_BOOT, LINK_PC, LINK_WAIT, LINK_OTHER, LINK_OPEN_FAIL, LINK_NO_REPLY, LINK_OK } link_t;

typedef struct {
    link_t link;
    uint16_t vid, pid;
    const char *open_err;
    heater_info_t h;
    bool have_vbus; int mv, ma;
    char units;
} iron_view_t;

typedef struct {
    const iron_view_t *iron;
    const setpoint_t *sp;
    const net_view_t *net;
    const menu_t *menu;
    const char *version;
    int page;
    int update;                         // web_progress()
    int trial;                          // trial_left()
    int64_t now;
} ui_t;

float ui_temp(const heater_info_t *h);  // which temperature to show in large digits
const char *ui_message(const iron_view_t *v, char *line, size_t cap);   // NULL = the iron is connected
void ui_draw(u8g2_t *u, const ui_t *d);
