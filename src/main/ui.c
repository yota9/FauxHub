#include "ui.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define EDIT_MS 1500                    // how long to keep the setpoint screen after a click
#define FAR_C   20                      // farther from the setpoint than this, show it instead of the voltage
#define NEAR_C  8                       // closer than this, show the voltage again. The gap keeps the line from flickering while soldering

float ui_temp(const heater_info_t *h) { return h->have_filt ? h->filt : h->temp; }

static void big(u8g2_t *u, int val, bool f)
{
    char b[8];
    snprintf(b, sizeof b, "%d", val);
    u8g2_SetFont(u, u8g2_font_logisoso24_tn);
    int w = u8g2_GetStrWidth(u, b);
    u8g2_DrawStr(u, 52 - w, 28, b);
    u8g2_DrawCircle(u, 56, 6, 2, U8G2_DRAW_ALL);
    if (f) { u8g2_SetFont(u, u8g2_font_5x8_tr); u8g2_DrawStr(u, 55, 19, "F"); }
}

static void msg(u8g2_t *u, const char *title, const char *l2)
{
    u8g2_SetFont(u, u8g2_font_7x13B_tr);
    u8g2_DrawStr(u, 0, 13, title);
    u8g2_SetFont(u, u8g2_font_5x8_tr);
    u8g2_DrawStr(u, 0, 27, l2);
}

static void bar(u8g2_t *u, int x, int y, int w, int h, int val, int max)
{
    if (val < 0) val = 0;
    if (val > max) val = max;
    u8g2_DrawFrame(u, x, y, w, h);
    u8g2_DrawBox(u, x, y, val * w / max, h);
}

// What occupies the screen and the web page when no temperature can be shown. NULL = the iron is working
const char *ui_message(const iron_view_t *v, char *line, size_t cap)
{
    switch (v->link) {
    case LINK_BOOT:      snprintf(line, cap, "%s", ""); return "STARTING";
    case LINK_PC:        snprintf(line, cap, "Ready to flash"); return "PC MODE";
    case LINK_WAIT:      snprintf(line, cap, "Plug in the iron"); return "NO IRON";
    case LINK_OTHER:     snprintf(line, cap, "Not an iron: %04X:%04X", v->vid, v->pid); return "WRONG DEVICE";
    case LINK_OPEN_FAIL: snprintf(line, cap, "%.25s", v->open_err ? v->open_err : "?"); return "OPEN FAILED";
    case LINK_NO_REPLY:  snprintf(line, cap, "Iron does not answer"); return "NO REPLY";
    case LINK_OK:        break;
    }
    line[0] = 0;
    return NULL;
}

static void page_main(u8g2_t *u, const iron_view_t *v, const setpoint_t *sp, int64_t now)
{
    char b[24];
    bool edit = sp->known && now - sp->t_turn < EDIT_MS;
    bool reject = now - sp->t_reject < REJECT_MS;

    if (edit) {
        big(u, sp->target, sp->f);
        u8g2_SetFont(u, u8g2_font_7x13B_tr);
        u8g2_DrawStr(u, 68, 13, "SET");
        u8g2_SetFont(u, u8g2_font_5x8_tr);
        u8g2_DrawStr(u, 98, 12, sp->pending ? "..." : "OK");
        bar(u, 68, 20, 60, 8, sp->target - sp_min(sp->f), sp_max(sp->f) - sp_min(sp->f));
        return;
    }
    if (!strncmp(v->h.tip, "No", 2)) { msg(u, "NO TIP", "Insert a tip"); return; }

    static bool far = true;
    int t = deg_show(ui_temp(&v->h), sp->f), off = abs(t - sp->target) * 5 / (sp->f ? 9 : 5);
    if (off > FAR_C) far = true;
    else if (off <= NEAR_C) far = false;

    big(u, t, sp->f);
    u8g2_SetFont(u, u8g2_font_7x13B_tr);
    if (reject) u8g2_DrawStr(u, 68, 11, "REJECTED");
    else if (far) {
        snprintf(b, sizeof b, "SET %d", sp->target);
        u8g2_DrawStr(u, 68, 11, b);
    } else {
        // The power reported by the iron. Not computed from the current, which reads 0 mA on a real iron even at full heat
        snprintf(b, sizeof b, "%dW", v->h.watts);
        u8g2_DrawStr(u, 68, 11, b);
        if (v->have_vbus) {
            int dv = (v->mv + 50) / 100;                   // tenths of a volt
            snprintf(b, sizeof b, "%d.%dV", dv / 10, dv % 10);
            u8g2_SetFont(u, u8g2_font_6x10_tr);
            u8g2_DrawStr(u, 128 - u8g2_GetStrWidth(u, b), 11, b);
        }
    }
    u8g2_SetFont(u, u8g2_font_6x10_tr);
    snprintf(b, sizeof b, "%.10s", v->h.state);                // the state in the iron's own words
    u8g2_DrawStr(u, 68, 22, b);
    bar(u, 68, 26, 60, 6, v->h.watts, 100);
}

static void page_net(u8g2_t *u, const net_view_t *n, int trial)
{
    char b[48];
    u8g2_SetFont(u, u8g2_font_5x8_tr);
    if (n->state == NET_OFF) { msg(u, "NO WI-FI", "Wi-Fi did not start"); return; }
    if (n->state == NET_JOIN) {
        snprintf(b, sizeof b, "%.25s", n->ssid);
        msg(u, "CONNECTING", b);
        return;
    }
    if (trial >= 0) snprintf(b, sizeof b, "Confirm update! %d s", trial);
    else snprintf(b, sizeof b, "Wi-Fi %.19s", n->state == NET_AP ? NET_AP_SSID : n->ssid);
    u8g2_DrawStr(u, 0, 7, b);
    snprintf(b, sizeof b, "http://%s", n->ip);
    u8g2_DrawStr(u, 0, 16, b);
    u8g2_DrawStr(u, 0, 29, n->state == NET_AP ? "Password" : "Code");
    u8g2_SetFont(u, u8g2_font_7x13B_tr);
    u8g2_DrawStr(u, 48, 31, n->code);
}

static void page_update(u8g2_t *u, int pct)
{
    char b[16];
    if (pct > 100) { msg(u, "RESTARTING", "New firmware saved"); return; }
    snprintf(b, sizeof b, "UPDATE %d%%", pct);
    msg(u, b, "");
    bar(u, 0, 20, 128, 10, pct, 100);
}

// ---------- menu ----------
static void page_list(u8g2_t *u, const menu_t *m)
{
    char b[16];
    u8g2_SetFont(u, u8g2_font_6x10_tr);
    u8g2_SetFontMode(u, 1);
    for (int r = 0; r < 3 && m->top + r < MI_COUNT; r++) {
        int i = m->top + r, y = r * 11;
        if (i == m->sel) u8g2_DrawBox(u, 0, y, 125, 10);
        u8g2_SetDrawColor(u, i == m->sel ? 0 : 1);
        u8g2_DrawStr(u, 2, y + 8, menu_name(i));
        menu_text(i, i < MI_VALUES ? m->val[i] : 0, menu_f(m), b, sizeof b);
        u8g2_DrawStr(u, 123 - u8g2_GetStrWidth(u, b), y + 8, b);
        u8g2_SetDrawColor(u, 1);
    }
    u8g2_SetFontMode(u, 0);
    u8g2_DrawBox(u, 127, m->sel * (32 - 4) / (MI_COUNT - 1), 1, 4);    // where we are in the list
}

static void page_edit(u8g2_t *u, const menu_t *m)
{
    char b[16];
    u8g2_SetFont(u, u8g2_font_6x10_tr);
    u8g2_DrawStr(u, 0, 8, menu_name(m->sel));
    const char *hint = m->edit == m->val[m->sel] ? "" : "press=save";
    u8g2_SetFont(u, u8g2_font_5x8_tr);
    u8g2_DrawStr(u, 128 - u8g2_GetStrWidth(u, hint), 8, hint);
    menu_text(m->sel, m->edit, menu_f(m), b, sizeof b);
    u8g2_SetFont(u, u8g2_font_logisoso16_tr);
    u8g2_DrawStr(u, 0, 27, b);
    bar(u, 68, 19, 60, 8, menu_percent(m->sel, m->edit, menu_f(m)), 100);
}

static void page_info(u8g2_t *u, const ui_t *d)
{
    char b[40];
    const heater_info_t *h = &d->iron->h;
    u8g2_SetFont(u, u8g2_font_5x8_tr);
    snprintf(b, sizeof b, "TC %.0f RAW %.0f FIL %.0f", h->temp, h->raw, h->filt);
    u8g2_DrawStr(u, 0, 7, b);
    snprintf(b, sizeof b, "act %.0f stp %.0f idl %.0f", h->active, h->setpoint, h->idle);
    u8g2_DrawStr(u, 0, 15, b);
    snprintf(b, sizeof b, "%.10s sw:%.3s %dW", h->state, h->sw, h->watts);
    u8g2_DrawStr(u, 0, 23, b);
    snprintf(b, sizeof b, "%dmV %dmA v%.7s", d->iron->mv, d->iron->ma, d->version);
    u8g2_DrawStr(u, 0, 31, b);
}

static void page_menu(u8g2_t *u, const ui_t *d)
{
    const menu_t *m = d->menu;
    char b[40];
    switch (m->state) {
    case MS_LIST:   page_list(u, m); break;
    case MS_EDIT:   page_edit(u, m); break;
    case MS_SAVING: msg(u, "SAVING", menu_name(m->sel)); break;
    case MS_RESULT:
        if (m->ok) { msg(u, "SAVED", menu_name(m->sel)); break; }
        if (m->val[m->sel] == MV_NONE) { msg(u, "NOT SAVED", "No answer from the iron"); break; }
        strcpy(b, "Iron keeps ");
        menu_text(m->sel, m->val[m->sel], menu_f(m), b + strlen(b), 12);
        msg(u, "NOT SAVED", b);
        break;
    case MS_WIFI:   page_net(u, d->net, d->trial); break;
    case MS_FORGET:
        msg(u, "Forget network?", d->net->ssid);
        u8g2_SetFont(u, u8g2_font_6x10_tr);
        u8g2_DrawStr(u, 110, 11, m->yes ? "YES" : " NO");
        break;
    case MS_INFO:   page_info(u, d); break;
    default: break;
    }
}

void ui_draw(u8g2_t *u, const ui_t *d)
{
    const iron_view_t *v = d->iron;
    char b[32];
    u8g2_ClearBuffer(u);
    if (d->update >= 0 || d->menu->state != MS_CLOSED || d->page == PAGE_NET) {
        if (d->update >= 0) page_update(u, d->update);
        else if (d->menu->state != MS_CLOSED) page_menu(u, d);
        else page_net(u, d->net, d->trial);
        u8g2_SendBuffer(u);
        return;
    }
    const char *title = ui_message(v, b, sizeof b);
    if (title) msg(u, title, b); else page_main(u, v, d->sp, d->now);
    u8g2_SendBuffer(u);
}
